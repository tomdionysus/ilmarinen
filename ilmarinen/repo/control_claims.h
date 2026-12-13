//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The claims on the CONTROL objects a head space names, made again and proved.
// Dagda keeps a CONTROL object while a claim stands on it. A commit claims
// what it introduces; this claims all of it once more, on every node present,
// for a store whose earlier claims may not stand (an upgrade from a Dagda that
// made them otherwise, a restore), and says what this node holds no claim on.
//
// What a space names, at this node's committed head:
// - each present pack's index, each multi-pack index and each reachability
//   index, under the dot of the commit that named it (records.h, Candidate);
// - the nodes of the space's own tree, under a dot the head's clock covers:
//   a claim under a dot no clock covers would never be released.
// A pack that is removed is not named. Pieces and LFS objects are DATA, which
// this leaves alone. A space that is not one of the shards given (the
// directory) has its tree's nodes claimed and nothing else. A space founded
// and never committed to names nothing: no dot covers its founding tree, which
// every node makes for itself.
//
// The proof is `unclaimed`: the ids, of those named, on which this node holds
// no claim once the work is done. Dagda drops an id it neither holds nor can
// fetch from a claim without an error, so only this says a claim stands. It
// answers for this node alone: check() is asked on each node.
//
// Contract. claim() and check() complete on the caller's executor, exactly
// once, never inline, by the deadline: `finished` false when the tree could
// not be read, a claim did not run, or the deadline passed, with `why`.
// Claiming again is harmless. The deadline is checked at each entry, so a run
// may end late by one read of a tree node, which Dagda bounds. The walk runs
// on the blocking executor: it waits on the state device and, for a tree node
// not here, the network. Thread-safe; immutable; kept alive by each run it
// starts.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dagda/context.h"
#include "dagda/heads/spaces.h"
#include "dannan/contract/time_source.h"
#include "dannan/sched/work.h"
#include "ilmarinen/repo/records.h"
#include "ilmarinen/repo/shard.h"

namespace ilmarinen::repo {

// CONTROL ids, sorted and each once, by the dot they are claimed under.
using ControlNames = std::map<Dot, std::vector<dagda::store::ObjectId>>;

// What the shard head `head` names, its tree read through `nodes`. Throws as
// the tree's walk does when a node cannot be read: an incomplete answer is
// never given for a whole one. `pause` is called at each entry. Nothing for a
// head with no tree, or whose clock is empty.
ControlNames shard_names(const dagda::heads::Tree<Entry>& tree, const ShardHead& head, const dagda::heads::TreeNodeStore& nodes,
                         const dagda::heads::TreePause& pause = {});

// Claims `ids` as CONTROL under `dot` on every node present (Context::Claims::
// retain, Scope::every_node), completing on the executor given, never inline.
using ControlClaimer = std::function<void(std::vector<dagda::store::ObjectId> ids, dagda::contract::RetentionDot dot, std::chrono::milliseconds deadline,
                                          boost::asio::any_io_executor executor, std::function<void(dagda::ClaimEvidence)> done)>;
// Whether this node holds a CONTROL claim on the object (Context::Claims::
// retained). Reads this node's own state.
using ControlClaimed = std::function<bool(const dagda::store::ObjectId& id)>;

struct ClaimReport {
  bool finished = false;
  // The committed head whose names these are.
  dagda::heads::HeadIdentity at;
  // How many CONTROL objects the head names.
  size_t named = 0;
  // Of those, sorted, the ones this node holds no claim on.
  std::vector<dagda::store::ObjectId> unclaimed;
  std::string why;
};

struct ClaimLimits {
  // Ids in one claim.
  size_t batch = 256;
};

class ControlClaims : public std::enable_shared_from_this<ControlClaims> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;
  using Done = std::function<void(ClaimReport)>;

  // `shards`: which of the spaces are repository shards, their trees `owner`'s.
  // `spaces`, `time` and what the functions use must outlive every run. Throws
  // std::invalid_argument for no owner, claimer or claimed, or a batch of zero.
  ControlClaims(dagda::heads::Spaces& spaces, std::shared_ptr<const ShardOwner> owner, std::vector<dagda::heads::SpaceId> shards, ControlClaimer claimer,
                ControlClaimed claimed, const dannan::contract::TimeSource& time, boost::asio::any_io_executor blocking, ClaimLimits limits = {});

  // Claims all the space names, one claim after another, then checks it.
  void claim(const dagda::heads::SpaceId& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Done done) const;
  // Claims nothing: what this node holds no claim on.
  void check(const dagda::heads::SpaceId& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Done done) const;

 private:
  struct Run;
  void start(const dagda::heads::SpaceId& space, bool claims, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Done done) const;

  dagda::heads::Spaces& _spaces;
  const std::shared_ptr<const ShardOwner> _owner;
  const std::vector<dagda::heads::SpaceId> _shards;
  const ControlClaimer _claimer;
  const ControlClaimed _claimed;
  const dannan::contract::TimeSource& _time;
  const boost::asio::any_io_executor _blocking;
  const ClaimLimits _limits;
};

}  // namespace ilmarinen::repo
