//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A repository's packs in Dagda (design, section 4.1): the store driver's
// half that moves bytes. A pack's bytes are Dagda DATA objects, cut at the
// storing node's extent size (`piece_bytes`), each written at `persisted`;
// its index (git/pack_index.h) is a CONTROL object, put here and offered to
// the other nodes, named by its id. Claims come with the commit that names
// them (`AddPack`, repo/shard.h), under that commit's dot, so nothing here
// claims anything.
//
// Writing reads the pack from the local file it was spooled to, at most
// `pieces_in_flight` pieces read or written at once (discipline 5). Reading
// maps a range of a pack to its pieces by the index's `PackBytes` alone,
// reads each piece through Objects::read, and keeps the pieces read lately
// within `piece_cache_bytes`; indexes are kept within `index_cache_bytes`,
// always at least one whole (discipline 5). Two reads of one piece or one
// index at once are one read of the store. However many reads ask, at most
// `pieces_loading` pieces are read from the store at once on this node, the
// rest waiting their turn in the order asked: a piece read holds its bytes on
// the node's retained-memory budget, and a fetch asks for many ranges at
// once, so unbounded it would take the room the control lane needs
// (discipline 5, law 2). Each piece read ends by `piece_read_bound`, whatever
// its caller's deadline, so one that stalls frees its turn and its waiters.
//
// Dagda's CONTROL calls block their caller's thread (Control::put, offer,
// get, ensure_local), and so do the spool file's reads: they run on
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
// Waits: writes as Objects::write and Control::offer do, reads as
// Objects::read and Control::ensure_local do. Thread-safe; kept alive by each
// call it starts. Its two caches share one lock, never held across a call to
// the store.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "dagda/context.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/sched/work.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/byte_cache.h"
#include "ilmarinen/repo/records.h"

namespace ilmarinen::repo {

struct PackStoreOptions {
  // The extent size of this node's store (DistributedStoreOptions::extent_size):
  // the bytes of each piece a pack is cut into here.
  uint64_t piece_bytes = uint64_t{16} << 20;
  // Pieces read or written at once by one call.
  size_t pieces_in_flight = 4;
  // The nodes that must hold a new index, this one counted, before it may be
  // named: as a piece's `persisted`, this node alone (design 4.4).
  size_t index_holders = 1;
  size_t index_cache_bytes = size_t{64} << 20;
  size_t piece_cache_bytes = size_t{64} << 20;
  // Pieces read from the store at once on this node, by every call together.
  size_t pieces_loading = 2;
  // The longest one piece's read from the store may take.
  std::chrono::milliseconds piece_read_bound{120000};
};

// The piece loads now and the most at once since the store was made.
struct PackStoreStats {
  size_t pieces_loading = 0;
  size_t pieces_waiting = 0;
  size_t peak_pieces_loading = 0;
  size_t peak_pieces_waiting = 0;
};

// A pack's pieces as written: where its bytes are, to make its index from.
struct PiecesWritten {
  bool finished = false;
  git::PackBytes bytes;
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

struct RangeRead {
  bool finished = false;
  std::vector<uint8_t> bytes;
  std::string why;
};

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

  // `context` outlives this; `blocking`'s threads may block. Throws
  // std::invalid_argument for a piece size of zero, no pieces in flight or
  // loading, or a piece read bound that is not positive. A
  // piece size past this node's extent size fails each write, saying so.
  static std::shared_ptr<PackStore> make(dagda::Context& context, boost::asio::any_io_executor blocking, PackStoreOptions options = {});

  const PackStoreOptions& options() const noexcept { return _options; }
  PackStoreStats stats() const;

  // The `length` bytes of the pack spooled to `file`, written as pieces at
  // `persisted`. Throws for a length of zero.
  void write_pieces(std::filesystem::path file, uint64_t length, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Wrote done);
  // A pack's index, put here and offered; unfinished when fewer than
  // `index_holders` nodes hold it after. Throws for no bytes.
  void write_index(std::vector<uint8_t> bytes, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Indexed done);
  // A pack's index or a multi-pack index by its id, from the cache, this
  // node's control store, or a peer that holds it. Unfinished when no node
  // could supply it (a record names it, so it should be there) or its bytes
  // are no index (MalformedIndex's message).
  void index(const PackId& id, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Loaded done);
  // `length` bytes of the pack `where` says, from `offset`. Throws for a
  // range past the pack or a `where` whose pieces are not what its length
  // takes; a length of zero reads nothing. Unfinished for a piece that could
  // not be read or is not the length its place in the pack takes.
  void read(const git::PackBytes& where, uint64_t offset, uint64_t length, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
            Read done);

  PackStore(dagda::Context& context, boost::asio::any_io_executor blocking, PackStoreOptions options);

 private:
  using Piece = dagda::store::ObjectBuffer;
  using PieceDone = std::function<void(std::shared_ptr<const Piece>, std::string why)>;
  using IndexDone = std::function<void(std::shared_ptr<const git::PackIndex>, std::string why)>;

  // One piece, from the cache or the store, `expected` bytes long; `done` on
  // `executor`'s thread or the store's completion, not posted.
  void piece(const dagda::store::ObjectId& id, uint64_t expected, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, PieceDone done);
  // Reads a piece whose turn has come from the store, then gives the next
  // waiting piece its turn.
  void load_piece(const dagda::store::ObjectId& id, std::chrono::steady_clock::time_point until, boost::asio::any_io_executor executor);

  // A piece waiting its turn to be read: by when its first caller must have
  // it, and that caller's executor.
  struct WaitingLoad {
    dagda::store::ObjectId id;
    std::chrono::steady_clock::time_point until;
    boost::asio::any_io_executor executor;
  };

  dagda::Context& _context;
  const boost::asio::any_io_executor _blocking;
  const PackStoreOptions _options;

  mutable dannan::contract::Mutex _mutex;
  ByteCache<PackId, git::PackIndex> _indexes DANNAN_GUARDED_BY(_mutex);
  ByteCache<dagda::store::ObjectId, Piece> _pieces DANNAN_GUARDED_BY(_mutex);
  // The loads under way, each with the callers waiting on it.
  std::map<PackId, std::vector<IndexDone>> _loading_indexes DANNAN_GUARDED_BY(_mutex);
  std::map<dagda::store::ObjectId, std::vector<PieceDone>> _loading_pieces DANNAN_GUARDED_BY(_mutex);
  // Of _loading_pieces, those waiting their turn, oldest first; the rest are
  // being read.
  std::deque<WaitingLoad> _waiting_loads DANNAN_GUARDED_BY(_mutex);
  size_t _reading_pieces DANNAN_GUARDED_BY(_mutex) = 0;
  size_t _peak_reading DANNAN_GUARDED_BY(_mutex) = 0;
  size_t _peak_waiting DANNAN_GUARDED_BY(_mutex) = 0;
};

}  // namespace ilmarinen::repo
