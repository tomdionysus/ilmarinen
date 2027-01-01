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
// what the repository's record names, a page at a time: the multi-pack
// index's and the reachability index's candidates, each present pack's
// index and the pieces its index names, and the pieces each Git LFS
// object's live candidates name, a manifest's data pieces among them
// (design 4.7); and asks Dagda's copy count of each piece, at most
// `in_flight` at once, as they are listed. It is what an operator reads to
// know a push taken by one node alone has reached its copies, before that
// node may go.
//
// Pages (Tom, 2027-01-01: cursor pages, each its own head). A page lists at
// most `max_objects` and ends with `next`, the cursor the following page
// starts from, or none at the repository's end. Each page reads its own head
// and names it: a repository that changes between pages may have an object
// listed on two pages, or one added behind the cursor not listed. Within a
// page an object is listed once. The cursor names the source it is in and
// what its offset counts in (CensusCursor), so a source replaced between
// pages is started again, never resumed at an offset into something else.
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
// inline, by the deadline. The deadline is a wait on the pack store's time,
// the one clock every bound of the census reads, so a page is told at it
// even while nothing answers, and no copy count answered after it is
// recorded. Every page moves on (LDC's condition, 2027-01-01): at the
// deadline it answers the objects done, in the walk's order, up to the
// first not done, and `next` is that one; a count asked and not answered
// is done, listed as `unknown`. A page with nothing done is not `finished`,
// and `why` names the source it was reading; so is one whose record or
// index could not be read. A cursor past its source's end is `refused`.
// Waits as Repositories' reads, PackStore::index and Dagda's copy count do.
// Thread-safe; immutable; kept alive by each count it starts.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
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

// Where a census page starts, version 1. The walk's order: the multi-pack
// index's candidates and then the reachability index's, each by id; each
// present pack by id, its index and then its pieces; each Git LFS object
// by oid, each live candidate by its identity, its pieces and then a
// manifest's data pieces.
struct CensusCursor {
  enum class Stage : uint8_t { multi_pack_index, reach_index, pack, lfs };
  Stage stage = Stage::multi_pack_index;
  // The pack's id or the LFS object's oid, as sixty-four lowercase hex
  // digits; empty for the two indexes, and for a pack or LFS stage from its
  // first source.
  std::string source;
  // For an index, the first candidate not done; for an LFS object, the
  // candidate the offset counts in (identity_of); zero, which is none, for
  // a pack, which its id makes immutable, and at a stage's start.
  dagda::store::ObjectId identity{};
  // The source's objects done: for a pack, its index and then its pieces;
  // for an LFS candidate, its pieces and then its data pieces. Zero for an
  // index.
  uint64_t offset = 0;
  friend bool operator==(const CensusCursor&, const CensusCursor&) = default;
};
// The longest cursor text; a longer one is refused unread.
inline constexpr size_t census_cursor_max = 160;
// "1.<m|r|p|l>.<source>.<identity>.<offset>": an empty source or identity
// is none, the offset is decimal with no leading zero, and at a stage's
// start (no source, or an index with no identity) it is 0.
std::string to_string(const CensusCursor& cursor);
// The cursor `text` names in its one canonical form; none for any other
// text, a longer one than census_cursor_max among them. A parser of outside
// bytes: it reads at most census_cursor_max of them.
std::optional<CensusCursor> parse_census_cursor(std::string_view text);
// An LFS candidate's identity: the id of its value's bytes (length, piece
// size, whether a manifest, its pieces), so two candidates differ in it
// whenever an offset into one would mean something else in the other.
dagda::store::ObjectId identity_of(const LfsValue& candidate);

struct Census {
  // False: the page could not be made, and `why` says where the walk was.
  bool finished = false;
  // The cursor named a place past its source's end; `why` says which.
  bool refused = false;
  // The pieces, each once within the page, with Dagda's copy count.
  std::vector<StoredCopies> objects;
  // The pack indexes, the multi-pack and reachability indexes, each once
  // within the page: CONTROL objects, which Dagda does not count.
  std::vector<StoredObject> uncounted;
  // Pieces whose count was asked and not answered by the page's deadline.
  std::vector<StoredObject> unknown;
  // Where the following page starts; none at the repository's end.
  std::optional<CensusCursor> next;
  // The head the page read.
  dagda::heads::HeadIdentity at;
  // Finished, at the repository's end, and every piece on it counted.
  bool complete = false;
  // Why a page stopped short of its window, or could not be made.
  std::string why;
};

struct CensusLimits {
  // Objects listed by one page, counted or not (discipline 5).
  size_t max_objects = 4096;
  // Copy counts asked at once.
  size_t in_flight = 8;
  // Packs listed per read of the record.
  size_t page = 256;
  // The time each copy count is given (LDC, 2027-01-01), or the page's
  // deadline if that is less: no count is asked with less time than this
  // left, so one not answered has had its whole time and is unknown; the
  // page's first count always has it.
  std::chrono::milliseconds ask{10000};
};

class CopyCensus : public std::enable_shared_from_this<CopyCensus> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  // `packs` measures every deadline by its time source, the census's own
  // included. Throws std::invalid_argument for no repositories, packs or
  // counter, or a limit of zero.
  CopyCensus(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs, CopyCounter counter, CensusLimits limits = {});

  // The page of `repo` that starts at `after`, or its first.
  void count(const RepoId& repo, const std::optional<CensusCursor>& after, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
             std::function<void(Census)> done) const;

 private:
  struct Walk;
  const std::shared_ptr<const Repositories> _repositories;
  const std::shared_ptr<PackStore> _packs;
  const CopyCounter _counter;
  const CensusLimits _limits;
};

}  // namespace ilmarinen::repo
