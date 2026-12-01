//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/fetch_command.h"

#include <algorithm>
#include <utility>

#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/response.h"

namespace ilmarinen::repo {

struct FetchCommand::State {
  enum class Phase : uint8_t { walk, pack, done };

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
  Phase phase = Phase::walk;
  bool started = false;
  std::unique_ptr<Walk> walk;
  std::unique_ptr<FetchPack> pack;
  std::vector<uint8_t> buffer;

  // The pack's bytes on side-band 1, in full packets as they fill.
  void emit(std::span<const uint8_t> bytes) {
    buffer.insert(buffer.end(), bytes.begin(), bytes.end());
    while (buffer.size() >= protocol::max_sideband_payload) {
      sink(protocol::encode_sideband(protocol::Band::data, std::span<const uint8_t>(buffer).first(protocol::max_sideband_payload)));
      buffer.erase(buffer.begin(), buffer.begin() + static_cast<ptrdiff_t>(protocol::max_sideband_payload));
    }
  }

  void pump() {
    for (;;) {
      if (phase == Phase::walk) {
        for (const auto& id : walk->requests()) reader.want(id, false);
        auto read = reader.take();
        if (!read.empty()) {
          for (auto& [id, looked] : read) walk->supply(id, std::move(looked));
          continue;
        }
        if (!walk->finished()) return;
        start_pack();
        continue;
      }
      if (phase == Phase::pack) {
        if (!pack->finished()) return;
        if (!buffer.empty()) sink(protocol::encode_sideband(protocol::Band::data, buffer));
        buffer.clear();
        sink(protocol::encode_flush());
        phase = Phase::done;
      }
      return;
    }
  }

  void start_pack() {
    std::optional<protocol::Acknowledgments> acknowledgments;
    if (!arguments.done) acknowledgments = protocol::Acknowledgments{common, true};
    std::optional<protocol::ShallowInfo> shallow;
    if (arguments.deepen || arguments.deepen_since || !arguments.deepen_not.empty() || !arguments.shallows.empty())
      shallow = protocol::ShallowInfo{walk->shallow(), walk->unshallow()};
    sink(protocol::encode_fetch_pack_head(acknowledgments, shallow, wanted_refs));
    started = true;
    FetchPackOptions options = limits.pack;
    options.ofs_delta = arguments.ofs_delta;
    if (arguments.thin_pack) {
      const Walk* walked = walk.get();
      options.client_has = [walked](const git::ObjectId& id) { return walked->client_has(id); };
    }
    phase = Phase::pack;
    pack = std::make_unique<FetchPack>(format, walk->listed(), *locator, packs, [this](std::span<const uint8_t> bytes) { emit(bytes); }, options);
  }
};

FetchCommand::FetchCommand(git::ObjectFormat format, protocol::FetchArguments arguments, const RefResolver& refs, const Locator& locator,
                           std::vector<git::IndexedPack> packs, ResponseSink sink, FetchCommandLimits limits)
    : _state(std::make_unique<State>(format, locator, std::move(packs), limits)) {
  State& s = *_state;
  s.sink = std::move(sink);
  s.arguments = std::move(arguments);
  auto wants = s.arguments.wants;
  for (const auto& name : s.arguments.want_refs) {
    const auto id = refs(name);
    if (!id) throw protocol::ProtocolError("unknown ref " + name);
    s.wanted_refs.push_back({*id, name});
    wants.push_back(*id);
  }
  Deepen deepen;
  deepen.shallows = s.arguments.shallows;
  deepen.depth = s.arguments.deepen;
  deepen.relative = s.arguments.deepen_relative;
  deepen.since = s.arguments.deepen_since;
  for (const auto& name : s.arguments.deepen_not) {
    const auto id = refs(name);
    if (!id) throw protocol::ProtocolError("deepen-not is not a ref: " + name);
    deepen.not_tips.push_back(*id);
  }
  // What the client has that the repository holds: what is acknowledged.
  for (const auto& have : s.arguments.haves)
    if (locator.find(have) && std::find(s.common.begin(), s.common.end(), have) == s.common.end()) s.common.push_back(have);
  if (!s.arguments.done && (s.arguments.wait_for_done || s.common.empty())) {
    s.sink(protocol::encode_fetch_negotiation(protocol::Acknowledgments{s.common, false}));
    s.phase = State::Phase::done;
    return;
  }
  s.walk = std::make_unique<Walk>(format, std::move(wants), s.arguments.haves, s.arguments.filter, s.limits.walk, std::move(deepen));
  s.pump();
}

FetchCommand::~FetchCommand() = default;

std::vector<Range> FetchCommand::requests() {
  State& s = *_state;
  if (s.phase == State::Phase::walk) return s.reader.requests();
  if (s.phase == State::Phase::pack) return s.pack->requests();
  return {};
}

void FetchCommand::supply(const Range& range, std::span<const uint8_t> bytes) {
  State& s = *_state;
  if (s.phase == State::Phase::walk) {
    s.reader.supply(range, bytes);
  } else if (s.phase == State::Phase::pack) {
    s.pack->supply(range, bytes);
  } else {
    throw std::logic_error("fetch command: a range once answered");
  }
  s.pump();
}

bool FetchCommand::finished() const noexcept { return _state->phase == State::Phase::done; }

bool FetchCommand::pack_started() const noexcept { return _state->started; }

}  // namespace ilmarinen::repo
