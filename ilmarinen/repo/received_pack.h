//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The pack a push sends, checked and made ready to store (design, sections
// 4.1 and 6.2), as git's receive-pack has `index-pack --strict --fix-thin`
// check and complete it.
//
// The bytes are scanned as they arrive (git/pack.h), bounded by the push's
// limits, while the caller spools them where it can read them again: the
// pack is never held whole (discipline 5). Nor is what it keeps for each
// object: the entries, the objects they resolve to and what those name are
// tables on the spool (repo/pack_tables.h), so its memory does not grow with
// the pack's count of objects, but for one bit for each delta that names its
// base by id. What is held besides is the outside bases, bounded, the ids of
// the .gitmodules blobs the repository is asked for, and in index() the index
// itself, which is made in memory. A thin pack's outside bases are
// the ref-delta bases no whole object of the pack is: the caller reads those
// the repository holds through its object reader and gives them, bounded
// in total. Then every delta is resolved and every commit, tree and tag is
// checked as git's fsck checks it, a finding of error severity refusing the
// pack, warnings and infos not (receive.fsckObjects). A blob a tree names
// .gitmodules is checked too: one in the pack at once, one the repository
// holds once the caller reads it, as git's fsck_finish reads it.
//
// The connectivity check is the pack's own (index-pack --strict): every
// object a commit, tree or tag of the pack names must be in the pack or the
// repository, of the type its referrer says; a gitlink is not followed. The
// repository's objects passed the same check when they came, so the pack's
// history is then complete. Each new tip is the push command's to check.
//
// The pack stored is the received one, byte for byte, unless it was thin:
// then, as git's --fix-thin, its header's count grows by the bases it used,
// those follow its entries as whole objects, and the checksum is made again
// over the spool read once more. Its index (git/pack_index.h) is made once
// the caller says where the bytes went.
//
// Anything refused throws UnpackError, whose message is the "unpack" line's
// reason: it names ids, never content. A spool with no room left throws
// SpoolFull, and one that fails throws what failed. One thread at a time; all
// but checksummed(), outside_gitmodules() and object_count() may wait on the
// disk and run on the blocking executor.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/pack_tables.h"

namespace ilmarinen::repo {

// A pack the push refused: its message is report-status's unpack reason.
class UnpackError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// An object the repository holds, given to base() or gitmodules(), whose
// content does not hash to its id: the stored state is damaged, the pack
// pushed is not at fault.
class DamagedObject : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct ReceiveLimits {
  git::PackLimits pack;
  // Bytes of outside bases held at once, to complete a thin pack.
  uint64_t max_outside_bytes = uint64_t{1} << 28;
  // Past this, a .gitmodules blob is gitmodulesLarge.
  size_t max_gitmodules_size = size_t{1} << 20;
  // The spool is read again in reads of at most this many bytes.
  size_t spool_read_bytes = size_t{1} << 16;
};

// `length` bytes of the received pack from `offset`, read again from where
// the caller spooled them: exactly that many, or it throws.
using SpoolReader = std::function<std::vector<uint8_t>(uint64_t offset, size_t length)>;
// The type of an object the repository holds, or nothing.
using Presence = std::function<std::optional<git::ObjectType>(const git::ObjectId& id)>;

class ReceivedPack {
 public:
  // Its tables go in `space`, whose spool and room outlive it, and are gone
  // when it is.
  ReceivedPack(git::ObjectFormat format, const TableSpace& space, ReceiveLimits limits = {});

  // 1. The pack's next bytes, then its end.
  void feed(std::span<const uint8_t> bytes);
  void finish();
  // Whether the bytes fed so far end with the pack's checksum, so its end
  // may be told without waiting for the stream's.
  bool checksummed() const noexcept { return _scanner.finished(); }

  // 2. The ids a thin pack may need from the repository, sorted: each
  // ref-delta's base that no whole object of the pack is. Some may be deltas
  // in the pack; the caller gives those the repository holds, with base().
  std::vector<git::ObjectId> outside_candidates() const;
  void base(const git::ObjectId& id, git::OutsideObject object);

  // 3. Resolves the deltas, runs fsck, and checks the pack's links against
  // itself and `present`.
  void check(const SpoolReader& spool, const Presence& present);
  // 4. The .gitmodules blobs a tree of the pack names that the repository
  // holds, sorted: each read by the caller and given to gitmodules().
  const std::vector<git::ObjectId>& outside_gitmodules() const noexcept { return _outside_gitmodules; }
  void gitmodules(const git::ObjectId& id, std::span<const uint8_t> content);

  // How many objects the stored pack holds, once checked, the bases it used
  // included.
  uint64_t object_count() const { return _objects.size() + _outside_bases.size(); }
  // The bytes of memory its tables hold.
  size_t held() const;

  // 5. The pack to store, to `sink` in order; its length.
  uint64_t write(const SpoolReader& spool, const git::PackSink& sink);
  // 6. Its index, the bytes stored where `bytes` says.
  std::vector<uint8_t> index(const git::PackBytes& bytes) const;

 private:
  enum class Stage : uint8_t { scanning, scanned, checked, written };

  void expect(Stage stage, const char* what) const;
  void check_links(const Presence& present) const;
  std::unique_ptr<PackIds> names_inside();

  git::ObjectFormat _format;
  TableSpace _space;
  ReceiveLimits _limits;
  Stage _stage = Stage::scanning;
  git::PackScanner _scanner;
  uint64_t _length = 0;
  std::map<git::ObjectId, git::OutsideObject> _bases;
  uint64_t _base_bytes = 0;
  // The entries go once they are checked; the links and the names of
  // .gitmodules blobs are there only while they are.
  std::unique_ptr<PackEntries> _entries;
  PackObjects _objects;
  std::unique_ptr<PackLinks> _links;
  std::unique_ptr<PackIds> _names;
  // The outside bases a thin pack used, sorted.
  std::vector<git::ObjectId> _outside_bases;
  std::vector<git::ObjectId> _outside_gitmodules;
  std::set<git::ObjectId> _gitmodules_checked;
  // The bases a thin pack used, as written after its entries.
  std::vector<git::ResolvedObject> _appended;
  uint64_t _stored_length = 0;
};

// An entry reader over a spooled pack: what memory_reader is over one in
// memory. Throws MalformedPack as memory_reader does.
git::EntryReader spool_reader(git::ObjectFormat format, SpoolReader spool, uint64_t max_object_size);

}  // namespace ilmarinen::repo
