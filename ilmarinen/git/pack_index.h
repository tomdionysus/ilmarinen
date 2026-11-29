//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Ilmarinen's pack index (TODO/2026-11-29-design.md, section 4.1): where each
// git object of a repository is, as the pack it lies in and its offset there.
// One format serves a single pack's index (every entry in pack 0) and the
// multi-pack index (entries across the repository's packs, numbered as the
// repository's record lists them), as git's .idx and multi-pack-index do.
// It is stored as a Dagda control object, so its bytes come from other nodes
// and are parsed as untrusted: every size is checked against the bytes, the
// ids must be strictly increasing and agree with the fan-out table, and
// every pack number must be one the index declares.
//
// Version 1, all integers big-endian:
//   "ILPX", version (u32 = 1), object format (u8: 1 sha1, 2 sha256), three
//   zero bytes, pack count (u32), object count (u32), fan-out (256 u32: the
//   count of ids whose first byte is at most each value), the ids (sorted,
//   raw), their pack numbers (u32 each), their offsets (u64 each).
// A lookup is a binary search within the fan-out's range for the id's first
// byte.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

#include "ilmarinen/git/object_id.h"

namespace ilmarinen::git {

inline constexpr uint32_t pack_index_version = 1;

class MalformedIndex : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct IndexEntry {
  ObjectId id;
  uint32_t pack;
  uint64_t offset;

  friend bool operator==(const IndexEntry&, const IndexEntry&) = default;
};

// The index of `entries`, in any order. Throws std::invalid_argument for an id
// not of `format`, the same id twice, or a pack number not below `packs`.
std::vector<uint8_t> encode_pack_index(ObjectFormat format, uint32_t packs, std::vector<IndexEntry> entries);

class PackIndex {
 public:
  // Throws MalformedIndex for anything version 1 does not allow, a version
  // other than 1 included.
  static PackIndex parse(std::span<const uint8_t> bytes);

  ObjectFormat format() const noexcept { return _format; }
  uint32_t packs() const noexcept { return _packs; }
  size_t size() const noexcept { return _count; }
  IndexEntry entry(size_t index) const;
  std::optional<IndexEntry> find(const ObjectId& id) const;

 private:
  PackIndex() = default;

  std::vector<uint8_t> _bytes;
  ObjectFormat _format = ObjectFormat::sha1;
  uint32_t _packs = 0;
  size_t _count = 0;
  size_t _fanout = 0;
  size_t _ids = 0;
  size_t _pack_numbers = 0;
  size_t _offsets = 0;
};

}  // namespace ilmarinen::git
