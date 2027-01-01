//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// How many copies of a repository's stored objects the cluster holds (design
// 4.4: a push is acknowledged by the node that took it, and its copies
// follow; Dagda's copy count, contract 7, Ilmarinen's ask). The census lists
// what the repository's record names at one head of its shard: each present
// pack's index and the pieces its index names, the multi-pack index, the
// reachability index, and the pieces each Git LFS object's live candidates
// name (design 4.7), each once; then asks Dagda's copy count of each piece,
// at most `in_flight` at once. It is what an operator reads to know a push
// taken by one node alone has reached its copies, before that node may go.
//
// Dagda counts copies of DATA objects only (Context::Objects). The indexes
// are CONTROL objects, put on the node that made them and offered to the
// nodes active then (PackStore::write_index); Dagda gives no count of them,
// so they are listed as `uncounted`, never reported as held. An LFS
// object's pieces are DATA, as a pack's are, and are counted.
//
// The copy count is Dagda's evidence as it gives it: who holds the object,
// who did not answer, which members of its set are not present, how many
// copies the store keeps, and whether this node still owes copies of it.
//
// Contract. count() completes on the caller's executor, exactly once, never
// inline, by the deadline: `finished` false when the record or an index could
// not be read, or the deadline passed, with `why`. The deadline is a wait on the pack store's
// time, the one clock every bound of the census reads, so a census is told
// at it even while nothing answers, and no copy count answered after it is recorded: a late one
// stays held 0, as Census gives it. Waits as Repositories'
// reads, PackStore::index and Dagda's copy count do. Thread-safe; immutable;
// kept alive by each count it starts.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "dagda/store/distributed_store.h"
#include "dannan/sched/work.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/repositories.h"

namespace ilmarinen::repo {

using CopyCount = dagda::store::DistributedStore::CopyCount;
// Dagda's copy count of one object (Context::Objects::copies), within the
// deadline, completing on the executor given, never inline.
using CopyCounter = std::function<void(const dagda::store::ObjectId& id, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                                       std::function<void(CopyCount)> done)>;

enum class StoredKind : uint8_t { pack_index, pack_piece, multi_pack_index, reach_index, lfs_piece };
inline constexpr StoredKind stored_kinds[] = {StoredKind::pack_index, StoredKind::pack_piece, StoredKind::multi_pack_index, StoredKind::reach_index,
                                              StoredKind::lfs_piece};
std::string_view kind_name(StoredKind kind) noexcept;
// Whether Dagda counts the kind's copies: DATA objects, the pieces; the
// indexes are CONTROL objects, listed as uncounted.
bool counted(StoredKind kind) noexcept;

struct StoredCopies {
  dagda::store::ObjectId id{};
  StoredKind kind = StoredKind::pack_piece;
  CopyCount count;
};

struct StoredObject {
  dagda::store::ObjectId id{};
  StoredKind kind = StoredKind::pack_index;
};

struct Census {
  bool finished = false;
  // The packs' pieces, each once, with Dagda's copy count.
  std::vector<StoredCopies> objects;
  // The pack indexes, the multi-pack and reachability indexes, each once:
  // CONTROL objects, which Dagda does not count.
  std::vector<StoredObject> uncounted;
  // Every object the record names is here; otherwise the census stopped at
  // `max_objects`.
  bool complete = false;
  std::string why;
};

struct CensusLimits {
  // Objects listed by one census, counted or not (discipline 5).
  size_t max_objects = 4096;
  // Copy counts asked at once.
  size_t in_flight = 8;
  // Packs listed per read of the record.
  size_t page = 256;
};

class CopyCensus : public std::enable_shared_from_this<CopyCensus> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  // `packs` measures every deadline by its time source, the census's own
  // included. Throws std::invalid_argument for no repositories, packs or
  // counter, or a limit of zero.
  CopyCensus(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs, CopyCounter counter, CensusLimits limits = {});

  void count(const RepoId& repo, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Census)> done) const;

 private:
  struct Walk;
  const std::shared_ptr<const Repositories> _repositories;
  const std::shared_ptr<PackStore> _packs;
  const CopyCounter _counter;
  const CensusLimits _limits;
};

}  // namespace ilmarinen::repo
