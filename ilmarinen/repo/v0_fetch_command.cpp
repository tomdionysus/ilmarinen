//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/v0_fetch_command.h"

#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/v2.h"
#include "ilmarinen/repo/pack_sender.h"
#include "ilmarinen/repo/reach_select.h"
#include "ilmarinen/repo/ready_check.h"
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo {

struct V0FetchCommand::State {
  // In order: wants not advertised checked; the shallow answer; the haves
  // answered, and over a stateful connection the next round awaited between
  // rounds; the walk; the pack.
  enum class Phase : uint8_t { reach, shallow, haves, negotiate, select, walk, pack, done };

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
  protocol::UploadRequest request;
  std::vector<git::ObjectId> tag_refs;
  Deepen deepen;
  Phase phase = Phase::done;

  // check_non_tip: the wants no advertised ref names, walked to see that
  // the advertised refs reach them.
  std::vector<git::ObjectId> non_tips;
  std::unique_ptr<Walk> reach_walk;

  std::unique_ptr<Walk> walk;
  // The reachability index, and what it selected when it could answer.
  std::shared_ptr<const ReachView> reach;
  std::unique_ptr<ReachSelect> select;
  std::optional<ReachSelection> selection;
  std::unique_ptr<ReadyCheck> ready;
  std::unique_ptr<PackSender> sender;
  std::unique_ptr<Progress> progress;
  // The last acknowledgment is sent: what follows is the pack's stream.
  bool started = false;

  // get_common_commits: the next have to answer; have_obj's count; whether a
  // have was held, or not; a ready sent; the last held have; whether the
  // record changed since the last check.
  size_t at = 0;
  size_t objects = 0;
  bool got_common = false;
  bool got_other = false;
  bool sent_ready = false;
  std::optional<git::ObjectId> last;
  bool changed = true;
  std::vector<git::ObjectId> held;

  void line(const std::string& text) { sink(protocol::encode_data(text)); }

  // Reads for `T` (a walk or the ready check) through the reader; whether any came.
  template <class T>
  bool exchange(T& reading) {
    for (const auto& id : reading.requests()) reader.want(id, false);
    auto read = reader.take();
    if (read.empty()) return false;
    for (auto& [id, looked] : read) reading.supply(id, std::move(looked));
    return true;
  }

  void start_shallow() {
    walk = std::make_unique<Walk>(format, request.arguments.wants, haves_later, request.arguments.filter, limits.walk, deepen, reach);
    phase = Phase::shallow;
  }

  void start_negotiation() {
    ready = std::make_unique<ReadyCheck>(format, *locator, request.arguments.wants, limits.walk.max_objects);
    if (request.stateful) {
      phase = Phase::haves;
      return;
    }
    take_haves(request.arguments.haves);
    phase = Phase::negotiate;
  }

  // The haves the repository holds, recorded for the walk and read for the ready check.
  void take_haves(const std::vector<git::ObjectId>& haves) {
    std::vector<git::ObjectId> found;
    for (const auto& id : haves)
      if (locator->find(id)) found.push_back(id);
    ready->read(found);
    held.insert(held.end(), found.begin(), found.end());
  }

  // A stateful round: its haves after those answered, negotiation going on from there.
  void next_round(protocol::HavesRound round) {
    if (phase != Phase::haves) throw std::logic_error("v0 fetch command: no round awaited");
    auto& haves = request.arguments.haves;
    haves.insert(haves.end(), round.haves.begin(), round.haves.end());
    request.arguments.done = round.done;
    take_haves(round.haves);
    phase = Phase::negotiate;
    pump();
  }

  // ok_to_give_up over what is recorded so far; nothing while it reads.
  std::optional<bool> give_up() {
    if (objects == 0) return false;
    if (changed) {
      changed = false;
      ready->check();
    }
    return ready->answer();
  }

  // get_common_commits; false while the ready check reads.
  bool negotiate() {
    if (!ready->idle()) return false;
    const bool detailed = request.multi_ack_detailed;
    const auto& haves = request.arguments.haves;
    while (at < haves.size()) {
      const auto& id = haves[at];
      if (locator->find(id)) {
        if (ready->got(id)) ++objects;
        changed = true;
        got_common = true;
        last = id;
        if (detailed) {
          line("ACK " + id.hex() + " common\n");
        } else if (objects == 1) {
          line("ACK " + id.hex() + "\n");
        }
        ++at;
        continue;
      }
      got_other = true;
      if (detailed) {
        const auto ready_now = give_up();
        if (!ready_now) return false;
        if (*ready_now) {
          sent_ready = true;
          line("ACK " + id.hex() + " ready\n");
        }
      }
      ++at;
    }
    if (request.arguments.done) {
      if (objects == 0) {
        line("NAK\n");
      } else if (detailed) {
        line("ACK " + last->hex() + "\n");
      }
      start_walk();
      return true;
    }
    if (detailed && got_common && !got_other) {
      const auto ready_now = give_up();
      if (!ready_now) return false;
      if (*ready_now) {
        sent_ready = true;
        line("ACK " + last->hex() + " ready\n");
      }
    }
    if (objects == 0 || detailed) line("NAK\n");
    if (request.no_done && sent_ready) {
      line("ACK " + last->hex() + "\n");
      start_walk();
      return true;
    }
    if (request.stateful) {
      // The client's next round, after this one's answer, as get_common_commits goes on.
      got_common = false;
      got_other = false;
      phase = Phase::haves;
      return true;
    }
    phase = Phase::done;
    return true;
  }

  void start_walk() {
    started = true;
    if (reach) {
      select = std::make_unique<ReachSelect>(reach, request.arguments.wants, held, request.arguments.filter, deepen, limits.walk);
      if (select->answers()) {
        phase = Phase::select;
        return;
      }
      select.reset();
    }
    walk->give_haves(held);
    phase = Phase::walk;
  }

  void start_pack() {
    PackSenderOptions options;
    options.pack = limits.pack;
    options.pack.ofs_delta = request.arguments.ofs_delta;
    options.thin = request.arguments.thin_pack;
    if (selection) {
      options.client_has = [chosen = &*selection](const git::ObjectId& id) { return chosen->client_has(id); };
    } else {
      options.client_has = [walked = walk.get()](const git::ObjectId& id) { return walked->client_has(id); };
    }
    options.include_tag = request.arguments.include_tag;
    options.tag_refs = tag_refs;
    options.max_chain = limits.reader.max_delta_depth;
    options.sideband = request.side_band_64k;
    options.progress = progress.get();
    std::vector<Listed> listed = selection ? std::move(selection->listed) : walk->listed();
    progress->enumerated(listed.size());
    phase = Phase::pack;
    sender = std::make_unique<PackSender>(format, std::move(listed), reader, *locator, packs, sink, std::move(options));
  }

  void pump() {
    for (;;) {
      switch (phase) {
        case Phase::reach: {
          if (exchange(*reach_walk)) continue;
          if (!reach_walk->finished()) return;
          // Anything listed is a want the advertised refs do not reach.
          if (!reach_walk->listed().empty()) {
            std::set<git::ObjectId> listed;
            for (const auto& item : reach_walk->listed()) listed.insert(item.id);
            git::ObjectId named = non_tips.front();
            for (const auto& id : non_tips)
              if (listed.count(id)) {
                named = id;
                break;
              }
            throw protocol::ProtocolError("upload-pack: not our ref " + named.hex());
          }
          reach_walk.reset();
          start_shallow();
          continue;
        }
        case Phase::shallow:
          if (exchange(*walk)) continue;
          if (!walk->settled()) return;
          if (request.deepens()) {
            for (const auto& id : walk->shallow()) line("shallow " + id.hex());
            for (const auto& id : walk->unshallow()) line("unshallow " + id.hex());
            sink(protocol::encode_flush());
          }
          start_negotiation();
          continue;
        case Phase::negotiate:
          if (exchange(*ready)) continue;
          if (negotiate()) continue;
          // A check begun asks for what it reads: those asks go to the reader before the wait.
          if (exchange(*ready)) continue;
          return;
        case Phase::haves:
          return;
        case Phase::select:
          if (exchange(*select)) continue;
          if (!select->finished()) return;
          selection = select->take();
          start_pack();
          continue;
        case Phase::walk:
          if (exchange(*walk)) {
            progress->enumerating(walk->found());
            continue;
          }
          if (!walk->finished()) return;
          start_pack();
          continue;
        case Phase::pack:
          if (sender->finished()) phase = Phase::done;
          return;
        case Phase::done:
          return;
      }
    }
  }
};

V0FetchCommand::V0FetchCommand(git::ObjectFormat format, protocol::UploadRequest request, const RefResolver& refs, const std::vector<git::ObjectId>& advertised,
                               const std::vector<git::ObjectId>& tags, const Locator& locator, std::vector<git::IndexedPack> packs, ResponseSink sink,
                               FetchCommandLimits limits, std::shared_ptr<const ReachView> reach)
    : _state(std::make_unique<State>(format, locator, std::move(packs), limits)) {
  State& s = *_state;
  s.reach = std::move(reach);
  s.sink = std::move(sink);
  s.request = std::move(request);
  s.tag_refs = tags;
  // Progress only on side-band: without it the stream is the raw pack.
  s.progress = std::make_unique<Progress>(s.sink, s.request.side_band_64k && !s.request.arguments.no_progress);
  const auto& arguments = s.request.arguments;
  if (arguments.wants.empty()) return;
  s.deepen.shallows = arguments.shallows;
  s.deepen.depth = arguments.deepen;
  s.deepen.relative = arguments.deepen_relative;
  s.deepen.since = arguments.deepen_since;
  for (const auto& name : arguments.deepen_not) {
    const auto id = refs(name);
    if (!id) throw protocol::ProtocolError("upload-pack: deepen-not is not a ref: " + name);
    s.deepen.not_tips.push_back(*id);
  }
  const std::set<git::ObjectId> tips(advertised.begin(), advertised.end());
  for (const auto& id : arguments.wants) {
    if (tips.count(id)) continue;
    if (!locator.find(id)) throw protocol::ProtocolError("upload-pack: not our ref " + id.hex());
    s.non_tips.push_back(id);
  }
  if (s.non_tips.empty()) {
    s.start_shallow();
  } else {
    // Commits alone: what reaches what, read without a tree.
    protocol::Filter commits;
    commits.kind = protocol::Filter::Kind::object_type;
    commits.type = git::ObjectType::commit;
    s.reach_walk = std::make_unique<Walk>(format, s.non_tips, advertised, std::vector<protocol::Filter>{commits}, s.limits.walk, Deepen{}, s.reach);
    s.phase = State::Phase::reach;
  }
  s.pump();
}

V0FetchCommand::~V0FetchCommand() = default;

std::vector<Range> V0FetchCommand::requests() {
  State& s = *_state;
  switch (s.phase) {
    case State::Phase::pack:
      return s.sender->requests();
    case State::Phase::haves:
    case State::Phase::done:
      return {};
    default:
      return s.reader.requests();
  }
}

void V0FetchCommand::supply(const Range& range, std::span<const uint8_t> bytes) {
  State& s = *_state;
  switch (s.phase) {
    case State::Phase::pack:
      s.sender->supply(range, bytes);
      break;
    case State::Phase::haves:
    case State::Phase::done:
      throw std::logic_error("v0 fetch command: a range once answered");
    default:
      s.reader.supply(range, bytes);
      break;
  }
  s.pump();
}

bool V0FetchCommand::finished() const noexcept { return _state->phase == State::Phase::done; }

bool V0FetchCommand::pack_started() const noexcept { return _state->started; }

bool V0FetchCommand::awaiting_haves() const noexcept { return _state->phase == State::Phase::haves; }

void V0FetchCommand::round(protocol::HavesRound round) { _state->next_round(std::move(round)); }

}  // namespace ilmarinen::repo
