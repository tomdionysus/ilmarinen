//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/fetch_command.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <set>
#include <utility>

#include "ilmarinen/git/commit.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/response.h"
#include "ilmarinen/repo/pack_sender.h"
#include "ilmarinen/repo/progress.h"
#include "ilmarinen/repo/reach_select.h"
#include "ilmarinen/repo/ready_check.h"

namespace ilmarinen::repo {

struct FetchCommand::State {
  enum class Phase : uint8_t { ready, select, walk, pack, done };

  State(git::ObjectFormat with_format, const Locator& with_locator, std::vector<git::IndexedPack> with_packs, FetchCommandLimits with_limits)
      : format(with_format),
        locator(&with_locator),
        packs(with_packs),
        limits(with_limits),
        layouts(with_format, with_packs),
        reader(with_format, with_locator, layouts, with_limits.reader) {}

  git::ObjectFormat format;
  const Locator* locator;
  std::vector<git::IndexedPack> packs;
  FetchCommandLimits limits;
  PackLayouts layouts;
  ObjectReader reader;
  ResponseSink sink;
  protocol::FetchArguments arguments;
  std::vector<protocol::WantedRef> wanted_refs;
  std::vector<git::ObjectId> common;
  std::vector<git::ObjectId> tag_refs;
  Phase phase = Phase::walk;
  bool started = false;
  std::unique_ptr<Walk> walk;
  // The reachability index, and what it selected when it could answer.
  std::shared_ptr<const ReachView> reach;
  std::unique_ptr<ReachSelect> select;
  std::optional<ReachSelection> selection;
  std::unique_ptr<PackSender> sender;
  std::unique_ptr<Progress> progress;

  // What starting the walk needs, kept until the ready check passes.
  std::vector<git::ObjectId> wants;
  Deepen deepen;

  // git's ok_to_give_up, over the haves the repository holds.
  std::unique_ptr<ReadyCheck> ready;
  bool checked = false;

  // The ready check's reads through the reader; whether it has its answer.
  bool ready_step() {
    for (;;) {
      for (const auto& id : ready->requests()) reader.want(id, false);
      auto read = reader.take();
      if (!read.empty()) {
        for (auto& [id, looked] : read) ready->supply(id, std::move(looked));
        continue;
      }
      if (!ready->idle()) return false;
      if (!checked) {
        for (const auto& id : common) ready->got(id);
        ready->check();
        checked = true;
        continue;
      }
      const auto answer = ready->answer();
      if (!answer) return false;
      if (*answer) {
        start_walk();
      } else {
        sink(protocol::encode_fetch_negotiation(protocol::Acknowledgments{common, false}));
        phase = Phase::done;
      }
      return true;
    }
  }

  bool shallow_section() const { return arguments.deepen || arguments.deepen_since || !arguments.deepen_not.empty() || !arguments.shallows.empty(); }

  // The sections before "packfile", then "packfile". Without shallow-info
  // it goes as the walk starts, as git's upload-pack sends it before
  // pack-objects walks, so the walk's progress has its side-band.
  void send_head() {
    std::optional<protocol::Acknowledgments> acknowledgments;
    if (!arguments.done) acknowledgments = protocol::Acknowledgments{common, true};
    std::optional<protocol::ShallowInfo> shallow;
    if (shallow_section()) shallow = protocol::ShallowInfo{walk->shallow(), walk->unshallow()};
    sink(protocol::encode_fetch_pack_head(acknowledgments, shallow, wanted_refs));
    started = true;
  }

  void start_walk() {
    if (reach) {
      select = std::make_unique<ReachSelect>(reach, wants, arguments.haves, arguments.filter, deepen, limits.walk);
      if (select->answers()) {
        phase = Phase::select;
        send_head();
        return;
      }
      select.reset();
    }
    walk = std::make_unique<Walk>(format, wants, arguments.haves, arguments.filter, limits.walk, deepen);
    phase = Phase::walk;
    if (!shallow_section()) send_head();
  }

  void pump() {
    for (;;) {
      if (phase == Phase::ready) {
        if (!ready_step()) return;
        continue;
      }
      if (phase == Phase::select) {
        for (const auto& id : select->requests()) reader.want(id, false);
        auto read = reader.take();
        if (!read.empty()) {
          for (auto& [id, looked] : read) select->supply(id, std::move(looked));
          continue;
        }
        if (!select->finished()) return;
        selection = select->take();
        start_pack();
        continue;
      }
      if (phase == Phase::walk) {
        for (const auto& id : walk->requests()) reader.want(id, false);
        auto read = reader.take();
        if (!read.empty()) {
          for (auto& [id, looked] : read) walk->supply(id, std::move(looked));
          if (started) progress->enumerating(walk->listed().size());
          continue;
        }
        if (!walk->finished()) return;
        start_pack();
        continue;
      }
      if (phase == Phase::pack && sender->finished()) phase = Phase::done;
      return;
    }
  }

  // The sections the request calls for, "packfile", then the pack.
  void start_pack() {
    if (!started) send_head();
    std::vector<Listed> listed = selection ? std::move(selection->listed) : walk->listed();
    progress->enumerated(listed.size());
    PackSenderOptions options;
    options.pack = limits.pack;
    options.pack.ofs_delta = arguments.ofs_delta;
    options.thin = arguments.thin_pack;
    options.client_has = client_has();
    options.include_tag = arguments.include_tag;
    options.tag_refs = tag_refs;
    options.max_chain = limits.reader.max_delta_depth;
    options.progress = progress.get();
    phase = Phase::pack;
    sender = std::make_unique<PackSender>(format, std::move(listed), reader, *locator, packs, sink, std::move(options));
  }

  std::function<bool(const git::ObjectId&)> client_has() const {
    if (selection) return [held = &*selection](const git::ObjectId& id) { return held->client_has(id); };
    return [walked = walk.get()](const git::ObjectId& id) { return walked->client_has(id); };
  }
};

FetchCommand::FetchCommand(git::ObjectFormat format, protocol::FetchArguments arguments, const RefResolver& refs, const std::vector<git::ObjectId>& tags,
                           const Locator& locator, std::vector<git::IndexedPack> packs, ResponseSink sink, FetchCommandLimits limits,
                           std::shared_ptr<const ReachView> reach)
    : _state(std::make_unique<State>(format, locator, std::move(packs), limits)) {
  State& s = *_state;
  s.reach = std::move(reach);
  s.sink = std::move(sink);
  s.arguments = std::move(arguments);
  s.tag_refs = tags;
  s.progress = std::make_unique<Progress>(s.sink, !s.arguments.no_progress);
  s.wants = s.arguments.wants;
  for (const auto& name : s.arguments.want_refs) {
    const auto id = refs(name);
    if (!id) throw protocol::ProtocolError("unknown ref " + name);
    s.wanted_refs.push_back({*id, name});
    s.wants.push_back(*id);
  }
  s.deepen.shallows = s.arguments.shallows;
  s.deepen.depth = s.arguments.deepen;
  s.deepen.relative = s.arguments.deepen_relative;
  s.deepen.since = s.arguments.deepen_since;
  for (const auto& name : s.arguments.deepen_not) {
    const auto id = refs(name);
    if (!id) throw protocol::ProtocolError("deepen-not is not a ref: " + name);
    s.deepen.not_tips.push_back(*id);
  }
  // What the client has that the repository holds: what is acknowledged.
  for (const auto& have : s.arguments.haves)
    if (locator.find(have) && std::find(s.common.begin(), s.common.end(), have) == s.common.end()) s.common.push_back(have);
  if (s.arguments.done) {
    s.start_walk();
  } else if (s.arguments.wait_for_done || s.common.empty()) {
    s.sink(protocol::encode_fetch_negotiation(protocol::Acknowledgments{s.common, false}));
    s.phase = State::Phase::done;
    return;
  } else {
    // Ready only as git's ok_to_give_up would be: the have commits read first.
    s.phase = State::Phase::ready;
    s.ready = std::make_unique<ReadyCheck>(format, locator, s.wants, s.limits.walk.max_objects);
    s.ready->read(s.common);
  }
  s.pump();
}

FetchCommand::~FetchCommand() = default;

std::vector<Range> FetchCommand::requests() {
  State& s = *_state;
  if (s.phase == State::Phase::ready || s.phase == State::Phase::select || s.phase == State::Phase::walk) return s.reader.requests();
  if (s.phase == State::Phase::pack) return s.sender->requests();
  return {};
}

void FetchCommand::supply(const Range& range, std::span<const uint8_t> bytes) {
  State& s = *_state;
  if (s.phase == State::Phase::ready || s.phase == State::Phase::select || s.phase == State::Phase::walk) {
    s.reader.supply(range, bytes);
  } else if (s.phase == State::Phase::pack) {
    s.sender->supply(range, bytes);
  } else {
    throw std::logic_error("fetch command: a range once answered");
  }
  s.pump();
}

bool FetchCommand::finished() const noexcept { return _state->phase == State::Phase::done; }

bool FetchCommand::pack_started() const noexcept { return _state->started; }

}  // namespace ilmarinen::repo
