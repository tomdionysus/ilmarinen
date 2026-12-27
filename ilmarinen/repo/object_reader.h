//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Reading a repository's objects from its stored packs (design, section
// 4.1), as a fetch's walk and its pack need them.
//
// PackLayouts is where each entry of a stored pack lies: from a pack's own
// index (pack_index.h), every entry's offset in order, so an entry's length
// is the distance to the next (or to the checksum) and an ofs-delta's base
// is the entry at its offset.
//
// ObjectReader gives an object's type, size and content by id. The Locator
// says where it is; its entry is read, and a delta's chain followed down to a
// whole object, within max_delta_depth, then applied back up. A delta's base
// is read from the delta's own pack when that holds it, as git reads it: a
// stored pack holds its deltas' bases, so its chains are no longer than when it
// was received, whatever other packs hold the same objects as. A blob asked for
// without its content is answered from the index alone. It reads nothing
// itself: it asks `requests()` for byte ranges of stored packs and is answered
// with `supply()`, as the walk and the fetch pack are. Several objects are read
// at once, at most `in_flight`; one range asked by two of them is asked once,
// and an entry read lately is kept, within `cache_bytes`, for the next chain
// through it. The ranges outstanding are bounded by the objects in flight
// (discipline 5); the memory their pieces take is the node's ledger's, which
// pauses a read it cannot hold rather than failing it.
// One thread at a time; waits on nothing.

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/locator.h"
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo {

// Stored bytes that are not what the index says, or past a bound: damage
// to the stored state, never the client's bytes. Where it is known, the
// message ends with the pack and the offset of the entry being read.
class StoredPackError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
  StoredPackError(const std::string& what, const git::PackName& pack, uint64_t offset);
};

// Bytes of a stored pack.
struct Range {
  git::PackName pack;
  uint64_t offset;
  uint64_t length;
  friend bool operator==(const Range&, const Range&) = default;
};

class PackLayouts {
 public:
  struct Entry {
    uint64_t length;
    git::ObjectId id;
  };

  // Every pack's own index; they outlive this. Throws std::invalid_argument
  // for a null index or a multi-pack index.
  PackLayouts(git::ObjectFormat format, std::vector<git::IndexedPack> packs);

  // The entry at `offset` of `pack`. Throws std::invalid_argument for a pack
  // not given, and StoredPackError for an offset that is no entry's.
  Entry at(const git::PackName& pack, uint64_t offset);

  // Where `pack` itself holds `id`; nothing when it does not. Throws
  // std::invalid_argument for a pack not given.
  std::optional<uint64_t> offset_of(const git::PackName& pack, const git::ObjectId& id) const;

 private:
  struct Layout {
    const git::PackIndex* index;
    std::vector<std::pair<uint64_t, git::ObjectId>> by_offset;  // made when first read
  };
  git::ObjectFormat _format;
  std::map<git::PackName, Layout> _packs;
};

struct ReaderLimits {
  uint64_t max_object_size = uint64_t{1} << 28;
  uint32_t max_delta_depth = 50;
  // Objects read at once.
  size_t in_flight = 64;
  // Entries kept once read, most recent first, for the chains that share
  // them: at most this many bytes (discipline 5).
  size_t cache_bytes = size_t{32} << 20;
};

class ObjectReader {
 public:
  // `locator` and `layouts` outlive this.
  ObjectReader(git::ObjectFormat format, const Locator& locator, PackLayouts& layouts, ReaderLimits limits = {});
  ~ObjectReader();
  ObjectReader(const ObjectReader&) = delete;
  ObjectReader& operator=(const ObjectReader&) = delete;

  // Asks for an object; a blob's content only with `blob_content`. Each is
  // answered once by take(), in no set order.
  void want(const git::ObjectId& id, bool blob_content = false);
  // The ranges to read next.
  std::vector<Range> requests();
  // A range asked for, all of it. Throws StoredPackError for stored bytes
  // that are not what the index says, a chain past its bound, or a delta that
  // does not apply; std::logic_error for a range not asked for.
  void supply(const Range& range, std::span<const uint8_t> bytes);
  // The objects read since the last call: each with what the store holds, or
  // nothing when no pack the record names holds it.
  std::vector<std::pair<git::ObjectId, std::optional<Looked>>> take();
  // Whether every object asked for has been taken.
  bool idle() const noexcept;

 private:
  struct State;
  std::unique_ptr<State> _state;
};

}  // namespace ilmarinen::repo
