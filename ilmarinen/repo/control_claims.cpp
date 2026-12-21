//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/control_claims.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

namespace ilmarinen::repo {
namespace {

using dagda::store::ObjectId;

// The names gathered so far, each id under the first dot that named it.
struct Gathered {
  std::map<Dot, std::set<ObjectId>> by_dot;
  std::set<ObjectId> all;

  void add(const Dot& dot, const ObjectId& id) {
    if (all.insert(id).second) by_dot[dot].insert(id);
  }
  ControlNames names() const {
    ControlNames out;
    for (const auto& [dot, ids] : by_dot) out.emplace(dot, std::vector<ObjectId>(ids.begin(), ids.end()));
    return out;
  }
};

// A dot the clock covers: the highest sequence it holds. None for an empty clock.
std::optional<Dot> covered_dot(const dagda::heads::HeadClock& clock) {
  std::optional<Dot> out;
  for (const auto& [author, sequence] : clock)
    if (sequence > 0 && (!out || sequence > out->sequence)) out = Dot{author, sequence};
  return out;
}

// The nodes of a tree that is not a shard's.
ControlNames tree_names(const dagda::heads::TreeShape& tree, const dagda::heads::HeadFields& head, const dagda::heads::TreeNodeStore& nodes,
                        const dagda::heads::TreePause& pause) {
  const auto dot = covered_dot(head.clock);
  if (!head.root || !dot) return {};
  std::vector<ObjectId> read;
  tree.collect_nodes(*head.root, nodes, read, pause);
  Gathered out;
  for (const auto& id : read) out.add(*dot, id);
  return out.names();
}

}  // namespace

ControlNames shard_names(const dagda::heads::Tree<Entry>& tree, const ShardHead& head, const dagda::heads::TreeNodeStore& nodes,
                         const dagda::heads::TreePause& pause) {
  const auto dot = covered_dot(head.clock);
  if (!head.root || !dot) return {};
  Gathered out;
  std::vector<ObjectId> read;
  tree.walk(
      *head.root, nodes,
      [&out](const std::string& key, const Entry& entry) {
        if (const auto* pack = std::get_if<PackSlot>(&entry.slot)) {
          const auto id = pack_of_key(key);
          if (!id) throw MalformedEntry("a pack under a key that names none");
          for (const auto& candidate : pack->candidates)
            if (candidate.value) out.add(candidate.dot, *id);
        } else if (const auto* multi = std::get_if<MidxSlot>(&entry.slot)) {
          for (const auto& candidate : multi->candidates)
            if (candidate.value != ObjectId{}) out.add(candidate.dot, candidate.value);
        } else if (const auto* reach = std::get_if<ReachSlot>(&entry.slot)) {
          for (const auto& candidate : reach->candidates)
            if (candidate.value.index != ObjectId{}) out.add(candidate.dot, candidate.value.index);
        }
      },
      pause, &read);
  for (const auto& id : read) out.add(*dot, id);
  return out.names();
}

// One run: the walk on the blocking executor, the claims one after another on
// the run's strand, then the check on the blocking executor.
struct ControlClaims::Run : std::enable_shared_from_this<ControlClaims::Run> {
  struct Claim {
    Dot dot;
    std::vector<ObjectId> ids;
  };

  std::shared_ptr<const ControlClaims> claims;
  dagda::heads::SpaceId space;
  bool makes = false;
  dannan::contract::TimePoint end;
  boost::asio::any_io_executor strand;
  boost::asio::any_io_executor caller;
  Done done;

  ClaimReport out;
  ControlNames names;
  std::vector<Claim> pending;

  // What is left of the deadline; none once it has passed.
  std::optional<std::chrono::milliseconds> remaining() const {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - claims->_time.now());
    if (left.count() <= 0) return std::nullopt;
    return left;
  }

  void finish(bool finished, std::string why = {}) {
    out.finished = finished;
    out.why = std::move(why);
    boost::asio::post(caller, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
  }

  void walk() {
    const auto in_time = [this] {
      if (!remaining()) throw std::runtime_error("the deadline passed reading the space's tree");
    };
    try {
      in_time();
      auto* held = claims->_spaces.find(space);
      if (!held) return finish(false, "the space is not open here");
      const auto current = held->current();
      const auto view = current ? *current : held->local();
      out.at = {view.generation, view.hash};
      const auto nodes = held->reader();
      if (std::find(claims->_shards.begin(), claims->_shards.end(), space) != claims->_shards.end())
        names = shard_names(claims->_owner->tree(), ShardOwner::head_of(view.state), *nodes, in_time);
      else if (held->spec().tree)
        names = tree_names(*held->spec().tree, held->fields(view), *nodes, in_time);
    } catch (const std::exception& error) {
      return finish(false, error.what());
    }
    for (const auto& [dot, ids] : names) {
      out.named += ids.size();
      if (!makes) continue;
      for (size_t from = 0; from < ids.size(); from += claims->_limits.batch) {
        const auto to = std::min(ids.size(), from + claims->_limits.batch);
        pending.push_back({dot, {ids.begin() + static_cast<std::ptrdiff_t>(from), ids.begin() + static_cast<std::ptrdiff_t>(to)}});
      }
    }
    boost::asio::post(strand, [self = shared_from_this()] { self->make(0); });
  }

  void make(size_t next) {
    if (next == pending.size()) {
      boost::asio::post(claims->_blocking, [self = shared_from_this()] { self->prove(); });
      return;
    }
    const auto left = remaining();
    if (!left) return finish(false, "the deadline passed making the claims");
    auto& claim = pending[next];
    claims->_claimer(std::move(claim.ids), {claim.dot.author, claim.dot.sequence}, *left, strand,
                     [self = shared_from_this(), next](dagda::ClaimEvidence evidence) {
                       if (!evidence.finished) return self->finish(false, "a claim did not run: " + evidence.why);
                       self->make(next + 1);
                     });
  }

  void prove() {
    try {
      for (const auto& [dot, ids] : names)
        for (const auto& id : ids) {
          if (!remaining()) return finish(false, "the deadline passed checking the claims");
          if (!claims->_claimed(id)) out.unclaimed.push_back(id);
        }
    } catch (const std::exception& error) {
      return finish(false, std::string("the claims here could not be read: ") + error.what());
    }
    std::sort(out.unclaimed.begin(), out.unclaimed.end());
    finish(true);
  }
};

ControlClaims::ControlClaims(dagda::heads::Spaces& spaces, std::shared_ptr<const ShardOwner> owner, std::vector<dagda::heads::SpaceId> shards,
                             ControlClaimer claimer, ControlClaimed claimed, const dannan::contract::TimeSource& time, boost::asio::any_io_executor blocking,
                             ClaimLimits limits)
    : _spaces(spaces),
      _owner(std::move(owner)),
      _shards(std::move(shards)),
      _claimer(std::move(claimer)),
      _claimed(std::move(claimed)),
      _time(time),
      _blocking(std::move(blocking)),
      _limits(limits) {
  if (!_owner || !_claimer || !_claimed) throw std::invalid_argument("the control claims need the shards' owner, a claimer and what is claimed");
  if (_limits.batch == 0) throw std::invalid_argument("a claim names at least 1 id");
}

void ControlClaims::claim(const dagda::heads::SpaceId& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Done done) const {
  start(space, true, deadline, std::move(executor), std::move(done));
}

void ControlClaims::check(const dagda::heads::SpaceId& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Done done) const {
  start(space, false, deadline, std::move(executor), std::move(done));
}

void ControlClaims::start(const dagda::heads::SpaceId& space, bool claims, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                          Done done) const {
  auto run = std::make_shared<Run>();
  run->claims = shared_from_this();
  run->space = space;
  run->makes = claims;
  run->end = _time.now() + deadline;
  run->strand = boost::asio::make_strand(executor);
  run->caller = std::move(executor);
  run->done = std::move(done);
  boost::asio::post(_blocking, [run] { run->walk(); });
}

}  // namespace ilmarinen::repo
