//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

// A node's own stores filled again: every object a head space names, fetched
// to this node where it is not here already. It is for a node whose stores
// were lost and whose peers still hold the copies. It fetches copies and makes
// no claim, so it leaves what Dagda keeps, and for whom, as it was.
//
// What a space names, at this node's committed head:
// - CONTROL: what control_claims.h names, the tree's nodes and, of a shard,
//   each present pack's index, each multi-pack and each reachability index;
// - DATA, of a shard: the pieces each present pack's index lists, and the
//   pieces of each LFS object.
// A pack's pieces are known only from its index. One whose index cannot be
// read is `unlisted`: its pieces are neither fetched nor counted in `named`.
//
// The answer. An object is here only when this node's own store says so once
// the fetch is done; every one that is not is in `missing`. `unvisited` counts
// the named objects the deadline left. whole() is the only success: the walk
// finished with nothing missing, unlisted or unvisited. Nothing is remembered
// between runs: what is here is passed over by a look at this node's own
// store, so a run the deadline ended is finished by running again.
//
// Contract. fill() completes on the caller's executor, exactly once, never
// inline. The deadline is checked before each object; a fetch takes none, so a
// run may end late by one fetch, which Dagda bounds. `finished` false: the tree
// could not be read whole, the deadline passed, or stop() was called, and `why`
// says which. Objects are fetched one at a time (discipline 5), each a piece of
// work of its own on the blocking executor, so a long run holds none of its
// threads. Thread-safe; kept alive by each run it starts.

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "dagda/heads/spaces.h"
#include "dannan/contract/time_source.h"
#include "dannan/sched/work.h"
#include "ilmarinen/repo/control_claims.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/records.h"
#include "ilmarinen/repo/shard.h"

namespace ilmarinen::repo {

// The DATA a shard's head leads to, each list sorted and each id once.
struct ShardData {
  // The present packs, whose indexes list their pieces.
  std::vector<PackId> packs;
  // The LFS objects' pieces the entries name: an inline object's data, a
  // manifest's name list.
  std::vector<dagda::store::ObjectId> lfs_pieces;
  // The manifests, whose name lists name their data pieces.
  std::vector<LfsValue> manifests;
};
// Read as shard_names reads: throws when a tree node cannot be read.
ShardData shard_data(const dagda::heads::Tree<Entry>& tree, const ShardHead& head, const dagda::heads::TreeNodeStore& nodes,
                     const dagda::heads::TreePause& pause = {});

// One of Dagda's two stores at this node.
struct LocalStore {
  // Whether this node's own store holds the object; asks no peer.
  std::function<bool(const dagda::store::ObjectId& id)> has;
  // Fetches it from a peer into this node's own store. Blocks its thread.
  std::function<bool(const dagda::store::ObjectId& id)> ensure;
};

enum class StoreClass : uint8_t { control, data };

struct MissingObject {
  dagda::store::ObjectId id;
  StoreClass store = StoreClass::control;
  bool operator==(const MissingObject&) const = default;
};

struct RefillReport {
  bool finished = false;
  // The committed head whose names these are.
  dagda::heads::HeadIdentity at;
  size_t named = 0;
  // Of those: here before the run, brought by it, not looked at.
  size_t held = 0;
  size_t fetched = 0;
  size_t unvisited = 0;
  // Of those: looked at, and not here after it. CONTROL first, each sorted.
  std::vector<MissingObject> missing;
  // The packs whose pieces are not known, by index id: the index could not be
  // read, or the run ended before it was.
  std::vector<PackId> unlisted;
  // The LFS manifests whose data pieces are not known: the name list could
  // not be read, or the run ended before it was.
  size_t unread = 0;
  // Why it is not finished, else the first object's failure.
  std::string why;

  bool whole() const noexcept { return finished && unvisited == 0 && missing.empty() && unlisted.empty() && unread == 0; }
};

class Refill : public std::enable_shared_from_this<Refill> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;
  using Done = std::function<void(RefillReport)>;

  // `shards`: which of the spaces are repository shards, their trees `owner`'s.
  // `spaces`, `time` and what the functions use must outlive every run. Throws
  // std::invalid_argument for a missing collaborator.
  Refill(dagda::heads::Spaces& spaces, std::shared_ptr<const ShardOwner> owner, std::vector<dagda::heads::SpaceId> shards, std::shared_ptr<PackStore> packs,
         LocalStore control, LocalStore data, const dannan::contract::TimeSource& time, boost::asio::any_io_executor blocking);

  void fill(const dagda::heads::SpaceId& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Done done) const;
  // Ends every run before its next object, as its deadline would, and any later
  // one at once: called before what it was given stops. Waits for nothing.
  void stop() noexcept { _stopping = true; }

 private:
  struct Run;

  dagda::heads::Spaces& _spaces;
  const std::shared_ptr<const ShardOwner> _owner;
  const std::vector<dagda::heads::SpaceId> _shards;
  const std::shared_ptr<PackStore> _packs;
  const LocalStore _control;
  const LocalStore _data;
  const dannan::contract::TimeSource& _time;
  const boost::asio::any_io_executor _blocking;
  std::atomic<bool> _stopping{false};
};

}  // namespace ilmarinen::repo
