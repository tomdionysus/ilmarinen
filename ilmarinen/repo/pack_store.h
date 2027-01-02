//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A repository's packs in Dagda (design, section 4.1): the store driver's
// half that moves bytes. A pack's bytes are Dagda DATA objects, cut at the
// storing node's extent size (`piece_bytes`), each written at `persisted`
// (a push's) or at the level the caller names (a repack's, `replicated`);
// its index (git/pack_index.h) is a CONTROL object, put here and offered to
// the other nodes, named by its id, and taken once `index_holders` nodes, or
// the number the caller names, hold it. Claims come with the commit that names
// them (`AddPack`, repo/shard.h), under that commit's dot, so nothing here
// claims anything.
//
// Writing reads the pack from the spool it was written to, through the
// spool's port (repo/spool.h), at most
// `pieces_in_flight` pieces read or written at once (discipline 5). Reading
// maps a range of a pack to its pieces by the index's `PackBytes` alone,
// reads each piece through Objects::read, and keeps the pieces read lately
// within `piece_cache_bytes`. A cached piece is a copy of its bytes, Dagda's
// read buffer let go at once (its lease is sized to a whole extent, whatever
// the piece's size), charged to the node's retained-memory ledger at its own
// size as speculative work that sheds: a higher class that would wait drops
// it from the cache (law 4), and a piece the ledger has no room for is served
// uncached. Indexes are kept within `index_cache_bytes`,
// and reachability indexes, bound to their multi-pack index, within
// `reach_cache_bytes`, each always at least one whole (discipline 5). Two
// reads of one piece or one index at once are one read of the store.
//
// Pieces are written and read through the data store's port
// (repo/data_store.h), which completes on the caller's executor. Dagda's
// CONTROL calls, through the control store's port (repo/control_store.h),
// block their caller's thread (put, offer, get, ensure_local), and so do the
// spool's reads: they run on
// `blocking`, an executor whose threads may block, never on the caller's.
// Dagda bounds each of them itself (its control call bound); the operation
// still completes by its deadline.
//
// Contract. Every call takes a deadline and the caller's executor, and
// completes there exactly once, never inline, at the latest when the
// deadline passes (then unfinished, saying so, and the work may yet land).
// `finished` false means it could not happen, and `why` says why, naming
// ids, never content. Arguments past the bounds throw std::invalid_argument
// before anything starts.
//
// Stopping (law 4). stop() ends every operation out as its deadline would,
// `why` saying the node is stopping, so none holds the caller's executor to a
// deadline of an hour; every later call ends the same way. Work not yet begun
// on `blocking` makes no call to Dagda. A CONTROL call already inside Dagda is
// not cut short: it holds its thread until Dagda gives it up.
//
// Waits: writes as Objects::write and Control::offer do, reads as
// Objects::read and Control::ensure_local do; the ledger is only asked,
// never waited on. Thread-safe; kept alive by each call it starts. Its
// caches share one lock, never held across a call to the store or a request
// to the ledger; lock order: that lock, then the ledger's (a lease let go
// under it).

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

#include "dagda/context.h"
#include "dagda/store/distributed_store.h"
#include "dagda/store/messages.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/sched/retained_memory.h"
#include "dannan/sched/work.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/byte_cache.h"
#include "ilmarinen/repo/control_store.h"
#include "ilmarinen/repo/data_store.h"
#include "ilmarinen/repo/reach_view.h"
#include "ilmarinen/repo/records.h"
#include "ilmarinen/repo/spool.h"

namespace ilmarinen::repo {

struct PackStoreOptions {
  // The extent size of this node's store (DistributedStoreOptions::extent_size):
  // the bytes of each piece a pack is cut into here.
  uint64_t piece_bytes = uint64_t{16} << 20;
  // Pieces read or written at once by one call.
  size_t pieces_in_flight = 4;
  // The nodes that must hold a new index, this one counted, before it may be
  // named, where the caller names no number: a push's. This node alone, as its
  // pieces are at `persisted` (design 4.4), so a node cut off from the others
  // still takes pushes. The offer goes to every node all the same, and what
  // it could not reach is a debt this node pays as they return (Dagda's
  // Control::offer). Left: this node lost for good before it is back in touch
  // takes with it the pushes only it held.
  size_t index_holders = 1;
  // The largest index put here, in bytes: what a peer takes in one object. The
  // store takes a larger one on this node and no other could ever hold it.
  uint64_t max_index_bytes = dagda::store::message::max_object_bytes;
  // How long an index offer waits on a peer that never answers, on Dagda
  // 0.8.6: the store's control_call and metadata_call, as node::pack_options
  // sets them from the node's. It goes at the Dagda 0.9.0 repin, whose offer
  // takes a deadline.
  std::chrono::milliseconds silent_peer = dagda::store::DistributedStoreOptions{}.control_call + dagda::store::DistributedStoreOptions{}.metadata_call;
  size_t index_cache_bytes = size_t{64} << 20;
  size_t piece_cache_bytes = size_t{64} << 20;
  size_t reach_cache_bytes = size_t{64} << 20;
};

// A pack's pieces as written: where its bytes are, to make its index from.
struct PiecesWritten {
  bool finished = false;
  git::PackBytes bytes;
  // The acknowledgements each piece's write sought at its durability: for
  // `replicated`, the majority of its replication set.
  size_t sought = 0;
  std::string why;
};

// A new index, put here and offered: `held_by` nodes hold it.
struct IndexWritten {
  bool finished = false;
  PackId id{};
  size_t held_by = 0;
  std::string why;
};

struct IndexRead {
  bool finished = false;
  std::shared_ptr<const git::PackIndex> index;
  std::string why;
};

struct ReachRead {
  bool finished = false;
  std::shared_ptr<const ReachView> view;
  std::string why;
};

struct RangeRead {
  bool finished = false;
  std::vector<uint8_t> bytes;
  std::string why;
};

// Ilmarinen's owner of the node's retained memory for its piece cache.
// Dannan's owners are below hosted_first and Dagda's start just after it;
// Ilmarinen's start at hosted_first + 16.
inline constexpr dannan::sched::MemoryOwner piece_cache_owner =
    static_cast<dannan::sched::MemoryOwner>(static_cast<uint16_t>(dannan::sched::MemoryOwner::hosted_first) + 16);

// A git::PackName as Dagda names the object, and back.
dagda::store::ObjectId object_of(const git::PackName& name);
git::PackName name_of(const dagda::store::ObjectId& id);

class PackStore : public std::enable_shared_from_this<PackStore> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  using Wrote = std::function<void(PiecesWritten)>;
  using Indexed = std::function<void(IndexWritten)>;
  using Loaded = std::function<void(IndexRead)>;
  using Read = std::function<void(RangeRead)>;
  using ReachLoaded = std::function<void(ReachRead)>;

  const PackStoreOptions& options() const noexcept { return _options; }
  // What every deadline here is measured by; a load that drives this store
  // measures its own by it too.
  const dannan::contract::TimeSource& time() const noexcept { return _time; }

  // The `length` bytes of the pack read from `spool`, written as pieces at
  // `persisted`; up to pieces_in_flight of them are read at once, on the
  // blocking executor. Throws for a length of zero or no spool.
  void write_pieces(std::shared_ptr<SpoolInput> spool, uint64_t length, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done);
  // A bound on the store's progress, not on the whole: the write fails only
  // when a write to the store is out and no piece has been written for
  // `budget`, each piece's write given that long, so a slow store that keeps
  // taking pieces is never cut off (an LFS object's, whose length has no
  // bound of ours). Waiting for a blocking thread and reading the spool count
  // for nothing, so a node whose blocking thread never comes holds the write
  // until the store's stop, which alone ends it.
  struct EachPiece {
    std::chrono::milliseconds budget;
  };
  // As the first form, bounded by `each` in place of a deadline.
  void write_pieces(std::shared_ptr<SpoolInput> spool, uint64_t length, EachPiece each, boost::asio::any_io_executor executor, Wrote done);
  // As above, each piece written at `durability`: a repack's pieces, which
  // replace sources every replica holds, at `replicated`.
  void write_pieces(std::shared_ptr<SpoolInput> spool, uint64_t length, dagda::store::Durability durability, std::chrono::milliseconds deadline,
                    boost::asio::any_io_executor executor, Wrote done);
  // A pack's index, put here and offered; unfinished when fewer than
  // `index_holders` nodes hold it after, or when it is larger than
  // `max_index_bytes`: then it is not put at all. Throws for no bytes.
  void write_index(std::vector<uint8_t> bytes, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Indexed done);
  // As above, unfinished when fewer than `holders` nodes hold it after.
  // Throws also for holders of zero.
  void write_index(std::vector<uint8_t> bytes, size_t holders, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Indexed done);
  // A push's index: `budget` starts when the index is offered, so the wait
  // for a blocking thread and the put on this node count for nothing.
  struct FromOffer {
    std::chrono::milliseconds budget;
  };
  // As the first form, bounded by `from` in place of a deadline.
  void write_index(std::vector<uint8_t> bytes, FromOffer from, boost::asio::any_io_executor executor, Indexed done);
  // A pack's index or a multi-pack index by its id, from the cache, this
  // node's control store, or a peer that holds it. Unfinished when no node
  // could supply it (a record names it, so it should be there) or its bytes
  // are no index (MalformedIndex's message).
  void index(const PackId& id, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Loaded done);
  // The multi-pack indexes a reachability index may be bound to, by name.
  using Multis = std::map<git::PackName, std::shared_ptr<const git::PackIndex>>;
  // The reachability index `id`, read as index() reads an index, bound to the
  // one of `multis` it names. Unfinished, as index() is, and also when its
  // bytes are no reachability index, it names none of `multis`, or it does
  // not fit the one it names (MalformedReach's message). Two calls at once
  // for one id are one read, bound from the first call's `multis`.
  void reach(const PackId& id, Multis multis, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, ReachLoaded done);
  // `length` bytes of the pack `where` says, from `offset`. Throws for a
  // range past the pack or a `where` whose pieces are not what its length
  // takes; a length of zero reads nothing. Unfinished for a piece that could
  // not be read or is not the length its place in the pack takes.
  void read(const git::PackBytes& where, uint64_t offset, uint64_t length, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
            Read done);

  // Ends every operation out and every later one, each through its own
  // executor. Returns at once; a second call does nothing.
  void stop();

  // How long a push's offer of an index of `index_bytes` may take on Dagda
  // 0.8.6: index_offer_budget for the nodes active now, this one at least,
  // and `silent_peer`. Reads `active_nodes` on the caller's thread. It goes at
  // the Dagda 0.9.0 repin, with index_offer_budget.
  std::chrono::milliseconds offer_budget(uint64_t index_bytes) const;

  // `data` (its DATA objects), `control` (its CONTROL objects, over the same
  // store), `memory` (the node's retained-memory ledger, which the piece cache is
  // charged to) and `time`, which every deadline is measured by, outlive this and
  // every completion it posts; `blocking`'s threads may block. `active_nodes`
  // says how many nodes the cluster counts active now, for offer_budget; it is
  // called from any caller's thread, so it must be thread-safe, as every member
  // of Dannan's Nodes is (Nodes, dannan/context.h). Throws std::invalid_argument
  // for a piece size of zero, no pieces in flight or no `active_nodes`. A piece
  // size past this node's extent size fails each write, saying so.
  PackStore(DataStore& data, ControlStore& control, dannan::sched::RetainedMemoryLedger& memory, const dannan::contract::TimeSource& time,
            boost::asio::any_io_executor blocking, std::function<size_t()> active_nodes, PackStoreOptions options = {});

 private:
  // A piece's bytes, and their charge to the ledger while cached (none when
  // the ledger had no room and it is served uncached).
  struct Piece {
    std::vector<uint8_t> bytes;
    dannan::sched::RetainedMemoryLedger::Lease lease;
  };
  using PieceDone = std::function<void(std::shared_ptr<const Piece>, std::string why)>;
  using IndexDone = std::function<void(std::shared_ptr<const git::PackIndex>, std::string why)>;
  using ReachDone = std::function<void(std::shared_ptr<const ReachView>, std::string why)>;

  // Every write_index form: bounded by `deadline` as a whole, or, when
  // `from_offer`, by `deadline` from the offer, so only the offer counts.
  void write_index_at(std::vector<uint8_t> bytes, size_t holders, std::chrono::milliseconds deadline, bool from_offer, boost::asio::any_io_executor executor,
                      Indexed done);
  // Every write_pieces form: bounded by `deadline` as a whole, or, when
  // `each`, by `deadline` from the last piece acknowledged.
  void write_pieces_at(std::shared_ptr<SpoolInput> spool, uint64_t length, dagda::store::Durability durability, std::chrono::milliseconds deadline, bool each,
                       boost::asio::any_io_executor executor, Wrote done);
  // One piece, from the cache or the store, `expected` bytes long; `done` on
  // `executor`'s thread or the store's completion, not posted.
  void piece(const dagda::store::ObjectId& id, uint64_t expected, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, PieceDone done);

  // The piece Dagda's read gave, copied and charged; cached when the ledger
  // has room.
  std::shared_ptr<const Piece> keep(const dagda::store::ObjectId& id, const dagda::store::ObjectBuffer& read);
  // The ledger asks for a cached piece's bytes back: drops it from the cache
  // if it is still there.
  void shed(const dagda::store::ObjectId& id, const Piece* piece);

  DataStore& _data;
  ControlStore& _control;
  dannan::sched::RetainedMemoryLedger& _memory;
  const dannan::contract::TimeSource& _time;
  const boost::asio::any_io_executor _blocking;
  const std::function<size_t()> _active_nodes;
  const PackStoreOptions _options;
  std::stop_source _stopping;

  mutable dannan::contract::Mutex _mutex;
  ByteCache<PackId, git::PackIndex> _indexes DANNAN_GUARDED_BY(_mutex);
  ByteCache<dagda::store::ObjectId, Piece> _pieces DANNAN_GUARDED_BY(_mutex);
  ByteCache<PackId, ReachView> _reaches DANNAN_GUARDED_BY(_mutex);
  // The loads under way, each with the callers waiting on it.
  std::map<PackId, std::vector<IndexDone>> _loading_indexes DANNAN_GUARDED_BY(_mutex);
  std::map<dagda::store::ObjectId, std::vector<PieceDone>> _loading_pieces DANNAN_GUARDED_BY(_mutex);
  std::map<PackId, std::vector<ReachDone>> _loading_reaches DANNAN_GUARDED_BY(_mutex);
};

}  // namespace ilmarinen::repo
