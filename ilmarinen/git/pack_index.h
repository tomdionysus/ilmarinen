//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Ilmarinen's pack index (TODO/2026-11-29-design.md, section 4.1): where each
// git object of a repository is, as the pack it lies in and its offset there,
// with the object's type and size so a fetch's filter and walk need not read
// the pack to learn them. One format serves a single pack's index (every
// entry in pack 0, the pack it is stored beside) and the multi-pack index
// (entries across packs it names itself, numbered by its own list of names),
// as git's .idx and multi-pack-index do. A pack's name is its index object's
// id in the store, 32 bytes.
//
// It is stored as a Dagda control object, so its bytes come from other nodes
// and are parsed as untrusted: every size is checked against the bytes, the
// ids must be strictly increasing and agree with the fan-out table, every
// type must be one of the four, every pack number must be one the index
// declares, and a multi-pack index names no pack twice.
//
// A pack's index also says where the pack's bytes are, since the record names
// a pack by its index alone: the pack's length and the Dagda data objects that
// hold it, cut at `piece_bytes` (the extent size of the node that stored it,
// a setting of that node), the last piece shorter or equal. Each of its
// entries lies within the pack, after its header and before its checksum.
//
// Version 1, all integers big-endian:
//   "ILPX", version (u32 = 1), object format (u8: 1 sha1, 2 sha256), kind
//   (u8: 1 a pack's index, 2 the multi-pack index), two zero bytes, pack
//   count (u32: 1 for a pack's index), object count (u32), a pack's index's
//   pack length (u64), piece size (u64) and piece ids (32 bytes each, as many
//   as the length takes), the pack names
//   (a multi-pack index only, 32 bytes each), fan-out (256 u32: the count of
//   ids whose first byte is at most each value), the ids (sorted, raw), their
//   types (u8 each, as a pack numbers them), their pack numbers (u32 each),
//   their offsets (u64 each), their sizes (u64 each, the object's, not a
//   delta's).
// A lookup is a binary search within the fan-out's range for the id's first
// byte.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/object_id.h"

namespace ilmarinen::git {

inline constexpr uint32_t pack_index_version = 1;

class MalformedIndex : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// A pack as a multi-pack index names it: its index object's id in the store.
using PackName = std::array<uint8_t, 32>;

struct IndexEntry {
  ObjectId id;
  ObjectType type;
  // The object's size, not its delta's.
  uint64_t size;
  uint32_t pack;
  uint64_t offset;

  friend bool operator==(const IndexEntry&, const IndexEntry&) = default;
};

// Where a pack's bytes are: `length` bytes in `pieces`, each `piece_bytes`
// long but the last, which holds the rest.
struct PackBytes {
  uint64_t length = 0;
  uint64_t piece_bytes = 0;
  std::vector<PackName> pieces;
  friend bool operator==(const PackBytes&, const PackBytes&) = default;
};

// A single pack's index of `entries`, in any order, each in pack 0, its pack
// at `bytes`. Throws std::invalid_argument for an id not of `format`, the same
// id twice, a pack number other than 0, a pack shorter than its header and
// checksum, a piece size of zero, pieces other than the length takes, or an
// entry outside the pack.
std::vector<uint8_t> encode_pack_index(ObjectFormat format, const PackBytes& bytes, std::vector<IndexEntry> entries);

// The bytes encode_pack_index gives for `objects` entries of a pack of
// `length` bytes, neither zero, cut at `piece_bytes`: known before a piece of
// it is written.
uint64_t pack_index_size(ObjectFormat format, uint64_t objects, uint64_t length, uint64_t piece_bytes);

// The multi-pack index of `entries` over `packs`, pack number n being
// packs[n]. Throws std::invalid_argument for an id not of `format`, the same
// id twice, the same pack named twice, or a pack number not below the count.
std::vector<uint8_t> encode_multi_pack_index(ObjectFormat format, std::span<const PackName> packs, std::vector<IndexEntry> entries);

class PackIndex;

// A pack as a multi-pack index is built from: its name and its own index.
struct IndexedPack {
  PackName name;
  const PackIndex* index = nullptr;
};

// The multi-pack index over `packs`, newest first, numbered in that order:
// every object of every pack, an object held by more than one taken from
// the newest. Throws std::invalid_argument for an index that is missing, a
// multi-pack index, or of another format, and for a pack named twice.
std::vector<uint8_t> multi_pack_index_of(ObjectFormat format, std::span<const IndexedPack> packs);

class PackIndex {
 public:
  // Throws MalformedIndex for anything version 1 does not allow, a version
  // other than 1 included.
  static PackIndex parse(std::span<const uint8_t> bytes);

  ObjectFormat format() const noexcept { return _format; }
  bool multi() const noexcept { return _multi; }
  // 1 for a single pack's index.
  uint32_t packs() const noexcept { return _packs; }
  // A multi-pack index's packs, in number order; empty for a single pack's.
  const std::vector<PackName>& pack_names() const noexcept { return _names; }
  // A pack's index's pack: where its bytes are. Empty for a multi-pack index.
  const PackBytes& pack_bytes() const noexcept { return _pack; }
  size_t size() const noexcept { return _count; }
  IndexEntry entry(size_t index) const;
  std::optional<IndexEntry> find(const ObjectId& id) const;
  // The number of `id`'s entry, for entry().
  std::optional<size_t> locate(const ObjectId& id) const;

 private:
  PackIndex() = default;

  std::vector<uint8_t> _bytes;
  ObjectFormat _format = ObjectFormat::sha1;
  bool _multi = false;
  uint32_t _packs = 0;
  std::vector<PackName> _names;
  PackBytes _pack;
  size_t _count = 0;
  size_t _fanout = 0;
  size_t _ids = 0;
  size_t _types = 0;
  size_t _pack_numbers = 0;
  size_t _offsets = 0;
  size_t _sizes = 0;
};

}  // namespace ilmarinen::git
