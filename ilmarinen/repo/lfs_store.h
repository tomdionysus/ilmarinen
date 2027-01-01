//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A Git LFS object stored in Dagda (design, sections 4.7 and 6.5): the store
// driver's half of an upload. The client names the object's SHA-256 and
// length; its bytes are fed in the order they arrive, spooled to this node's
// disk while their hash is computed, and stored only when both match: the
// spool written as pieces through the pack store, at `persisted` as a pack's
// are, then named by one AddLfsObject commit, which claims them. Anything
// else is refused and nothing is written. An object of length zero has no
// pieces and no spool.
//
// An object of more than lfs_pieces_max pieces is named by a manifest
// (TODO/2027-01-01-cluster-settings.md, "The piece cap"): `name_lfs` writes
// its name list, the data pieces' names, as pieces too, and the commit
// carries the data pieces' names beside the value so it claims every one.
//
// Reading: Repositories::lfs finds the slot, `served_bytes` chooses its
// candidate, and `read_lfs` reads its bytes: inline, as PackStore::read
// does; a manifest, the names of the pieces a range covers first, then those
// pieces. `lfs_names` reads a manifest's names for whoever needs its data
// pieces (the copy census, the refill).
//
// Contract. Each call takes the caller's executor and completes there, once,
// never inline. `feed` is called again only once the last feed completed,
// and `finish` once, after the last; a feed past the object's length is
// refused, and so is the finish after it. `finish` takes a deadline and is
// failed when it passes (the commit may yet land). The spool file is removed
// when the upload ends or is dropped.
//
// Waits: the spool's writes on `blocking`, then as PackStore::write_pieces
// and Repositories::commit do. One call at a time, as above; kept alive by
// each call it starts.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/identity/crypto.h"
#include "dannan/sched/work.h"
#include "ilmarinen/limit/call_limit.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/repo/spool.h"

namespace ilmarinen::repo {

// What an upload came to.
struct LfsStored {
  enum class Result : uint8_t {
    stored,   // committed in this node's head
    refused,  // its length or hash is not what the client named: nothing written
    failed    // it could not happen, or past the deadline
  };
  Result result = Result::failed;
  std::optional<Committed> committed;
  std::string why;
  // What the commit threw, when it did: a defect, not a refusal (the
  // length is bounded before it). Set with `why`, the result `failed`.
  std::string fault;
};

class LfsUpload : public std::enable_shared_from_this<LfsUpload> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::single_owner;

  using Fed = std::function<void(std::optional<std::string> refused)>;
  using Finished = std::function<void(LfsStored)>;

  // An upload of the object `oid`, `size` bytes, to `repo`, spooled under
  // `spool` through `files`, which outlives the upload, its file named from
  // `entropy`, which outlives the start.
  // `blocking`'s threads may block; deadlines are measured by `packs`'s time.
  static std::shared_ptr<LfsUpload> start(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs,
                                          boost::asio::any_io_executor blocking, const RepoId& repo, const LfsOid& oid, uint64_t size,
                                          std::filesystem::path spool, Spool& files, const Entropy& entropy);

  // The next `bytes`; `done` is given the reason when they are refused.
  void feed(std::vector<uint8_t> bytes, boost::asio::any_io_executor executor, Fed done);
  // Checks, writes and commits the object. No deadline bounds the whole, as
  // no bound of ours bounds the object's length: each piece is written within
  // lfs_piece_budget of the last (PackStore::EachPiece), and each attempt to
  // commit within lfs_commit_budget of the pieces it claims.
  void finish(boost::asio::any_io_executor executor, Finished done);

  LfsUpload(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs, boost::asio::any_io_executor blocking, const RepoId& repo,
            const LfsOid& oid, uint64_t size, std::filesystem::path spool, Spool& files, const Entropy& entropy);
  ~LfsUpload();
  LfsUpload(const LfsUpload&) = delete;
  LfsUpload& operator=(const LfsUpload&) = delete;

 private:
  void end(LfsStored out);
  void commit(LfsValue bytes);
  void commit_now(LfsValue bytes, std::chrono::milliseconds rest);

  const std::shared_ptr<const Repositories> _repositories;
  const std::shared_ptr<PackStore> _packs;
  Spool& _files;
  const boost::asio::any_io_executor _blocking;
  const RepoId _repo;
  const LfsOid _oid;
  const uint64_t _size;
  const std::filesystem::path _spool_path;

  // Touched on `blocking` by one feed or the finish at a time.
  std::unique_ptr<SpoolFile> _spool_out;
  // Shared with the pack store while it reads the pieces.
  std::shared_ptr<SpoolInput> _spool_in;
  dannan::identity::Sha256Hasher _hasher;
  uint64_t _spooled = 0;
  std::optional<std::string> _refused;

  // The finish's, on its executor.
  boost::asio::any_io_executor _executor;
  // The whole finish's, by the pack store's time source.
  std::optional<limit::CallLimit> _whole;
  Finished _done;
};

// The candidate an object is served from: the first, in the cluster's order,
// whose pieces are what its length takes; none if no candidate's are.
std::optional<LfsValue> served_bytes(const LfsSlot& slot);

// An object's value for its commit, and a manifest's data pieces, which its
// AddLfsObject carries for the commit's claims (none inline).
// How long one piece's write to the store may take before the upload fails:
// enough for an extent of the largest size a node may be set to, acknowledged
// on a slow device. It bounds progress, not the whole, so an object of any
// length is stored by a store that keeps taking its pieces.
inline constexpr std::chrono::milliseconds lfs_piece_budget{std::chrono::minutes(2)};

// How long one attempt to commit an object may take: 60 s, and 1 ms for each
// piece it claims (its data pieces and, for a manifest, its name list's), as
// the store claims each on the nodes that hold it. 4262 s at 2^22 data
// pieces of 16 KiB and their 8192 name pieces. A failed attempt's evidence
// is passed on; a retry resumes by the store's rule.
std::chrono::milliseconds lfs_commit_budget(uint64_t pieces_claimed);

struct LfsNamed {
  bool finished = false;
  LfsValue value;
  std::vector<git::PackName> data;
  std::string why;
};

// Names the object whose data pieces `written` holds: inline up to
// lfs_pieces_max pieces, else a manifest, its name list written first, as
// PackStore::write_pieces writes any bytes. Completes on `executor`, once,
// never inline. Waits as write_pieces does, each piece within
// lfs_piece_budget of the last.
void name_lfs(std::shared_ptr<PackStore> packs, git::PackBytes written, boost::asio::any_io_executor executor, std::function<void(LfsNamed)> done);

struct LfsNames {
  bool finished = false;
  std::vector<git::PackName> names;
  std::string why;
};

// The names of data pieces [first, first + count) of the manifest `where`,
// read from its name list; failed for a range past its data pieces or a value
// that is no whole manifest. Completes on `executor`, once, never inline.
// Waits as PackStore::read does, within `deadline`.
void lfs_names(std::shared_ptr<PackStore> packs, const LfsValue& where, uint64_t first, uint64_t count, std::chrono::milliseconds deadline,
               boost::asio::any_io_executor executor, std::function<void(LfsNames)> done);

// `length` bytes of the object `where` names, from `offset`: inline, one
// PackStore::read; a manifest, the names of the pieces the range covers, then
// their bytes, both within `deadline`. Completes on `executor`, once, never
// inline.
void read_lfs(std::shared_ptr<PackStore> packs, const LfsValue& where, uint64_t offset, uint64_t length, std::chrono::milliseconds deadline,
              boost::asio::any_io_executor executor, PackStore::Read done);

}  // namespace ilmarinen::repo
