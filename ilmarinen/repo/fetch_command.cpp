//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/fetch_command.h"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <utility>

#include "ilmarinen/git/commit.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/response.h"

namespace ilmarinen::repo {

struct FetchCommand::State {
  enum class Phase : uint8_t { ready, walk, pack, done };
  // git's ok_to_give_up, in steps: the haves read, the wants peeled to
  // commits, each want's ancestry searched for what the client has.
  enum class Step : uint8_t { haves, peel, reach };

  struct CommitInfo {
    std::vector<git::ObjectId> parents;
    int64_t date = 0;
  };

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

  // What starting the walk needs, kept until the ready check passes.
  std::vector<git::ObjectId> wants;
  Deepen deepen;

  // The ready check.
  Step step = Step::haves;
  std::map<git::ObjectId, CommitInfo> commits;
  std::map<git::ObjectId, git::ObjectId> tags;
  std::set<git::ObjectId> missing;
  std::set<git::ObjectId> loading;
  std::set<git::ObjectId> they_have;
  int64_t oldest = 0;
  std::vector<git::ObjectId> peeling;
  std::vector<git::ObjectId> candidates;
  size_t candidate = 0;
  std::vector<git::ObjectId> frontier;
  std::set<git::ObjectId> visited;
  size_t visits = 0;

  void load(const git::ObjectId& id) {
    if (commits.count(id) || tags.count(id) || missing.count(id) || loading.count(id)) return;
    loading.insert(id);
    reader.want(id, false);
  }

  // What the reader has read: commits' parents and dates, tags' targets.
  void absorb() {
    for (auto& [id, looked] : reader.take()) {
      loading.erase(id);
      if (!looked) {
        missing.insert(id);
        continue;
      }
      try {
        if (looked->type == git::ObjectType::commit) {
          const auto commit = git::parse_commit(format, looked->content);
          commits[id] = CommitInfo{commit.parents, git::committer_date(commit)};
        } else if (looked->type == git::ObjectType::tag) {
          tags.emplace(id, git::parse_tag(format, looked->content).object);
        } else {
          missing.insert(id);
        }
      } catch (const git::MalformedObject&) {
        missing.insert(id);
      }
    }
  }

  // Whether the check has its answer; false while reads are owed.
  bool ready_step() {
    for (;;) {
      if (!loading.empty()) return false;
      if (step == Step::haves) {
        // got_oid: every have the client holds, and each have commit's parents.
        bool any = false;
        oldest = std::numeric_limits<int64_t>::max();
        for (const auto& id : common) {
          they_have.insert(id);
          const auto found = commits.find(id);
          if (found == commits.end()) continue;
          any = true;
          oldest = std::min(oldest, found->second.date);
          for (const auto& parent : found->second.parents) they_have.insert(parent);
        }
        if (!any) oldest = 0;
        peeling = wants;
        step = Step::peel;
        continue;
      }
      if (step == Step::peel) {
        std::vector<git::ObjectId> next;
        for (const auto& id : peeling) {
          const auto found = locator->find(id);
          if (!found || missing.count(id)) continue;
          if (found->type == git::ObjectType::commit) {
            candidates.push_back(id);
          } else if (found->type == git::ObjectType::tag) {
            const auto target = tags.find(id);
            if (target != tags.end()) {
              next.push_back(target->second);
            } else {
              load(id);
              next.push_back(id);
            }
          }
          // A tree or blob says nothing of ancestry: it does not hold the answer back.
        }
        peeling = std::move(next);
        if (!peeling.empty()) continue;
        step = Step::reach;
        continue;
      }
      return reach_step();
    }
  }

  // can_all_from_reach_with_flag: each wanted commit, one at a time, its
  // ancestry searched for a commit the client has, not past commits older
  // than the oldest have. A search past the walk's bound is not ready.
  bool reach_step() {
    while (candidate < candidates.size()) {
      const auto& want = candidates[candidate];
      if (frontier.empty()) {
        if (they_have.count(want)) {
          ++candidate;
          continue;
        }
        frontier = {want};
        visited = {want};
      }
      bool owed = false;
      for (const auto& id : frontier) {
        if (!commits.count(id) && !missing.count(id)) {
          load(id);
          owed = true;
        }
      }
      if (owed) return false;
      std::vector<git::ObjectId> next;
      bool reached = false;
      for (const auto& id : frontier) {
        const auto found = commits.find(id);
        if (found == commits.end()) continue;
        if (id != want && found->second.date < oldest) continue;
        for (const auto& parent : found->second.parents) {
          if (they_have.count(parent)) reached = true;
          if (visited.insert(parent).second) next.push_back(parent);
        }
      }
      if (reached) {
        frontier.clear();
        ++candidate;
        continue;
      }
      visits += next.size();
      if (next.empty() || visits > limits.walk.max_objects) return finish_ready(false);
      frontier = std::move(next);
    }
    return finish_ready(true);
  }

  bool finish_ready(bool ready) {
    if (!ready) {
      sink(protocol::encode_fetch_negotiation(protocol::Acknowledgments{common, false}));
      phase = Phase::done;
      return true;
    }
    start_walk();
    return true;
  }

  void start_walk() {
    walk = std::make_unique<Walk>(format, wants, arguments.haves, arguments.filter, limits.walk, deepen);
    phase = Phase::walk;
  }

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
      if (phase == Phase::ready) {
        absorb();
        if (!ready_step()) return;
        continue;
      }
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
    for (const auto& have : s.common)
      if (locator.find(have)->type == git::ObjectType::commit) s.load(have);
  }
  s.pump();
}

FetchCommand::~FetchCommand() = default;

std::vector<Range> FetchCommand::requests() {
  State& s = *_state;
  if (s.phase == State::Phase::ready || s.phase == State::Phase::walk) return s.reader.requests();
  if (s.phase == State::Phase::pack) return s.pack->requests();
  return {};
}

void FetchCommand::supply(const Range& range, std::span<const uint8_t> bytes) {
  State& s = *_state;
  if (s.phase == State::Phase::ready || s.phase == State::Phase::walk) {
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
