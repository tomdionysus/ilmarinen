//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A repository's reachability index (design, section 4.5, "The reachability
// index"): an object order, git's commit-graph over it, and reachability
// bitmaps over that order, stored as a Dagda control object named by
// `<repo>/reach`.
//
// It is built with, and used only with, one multi-pack index, which it
// names. Each object has a position: the covered packs oldest first, each
// by offset, an object two packs hold at its first place, so that adding a
// pack only appends positions and an older index's bitmaps stay true. The
// index keeps, for each position, the number of the multi-pack index's
// entry it is; the multi-pack index holds its id, type and place.
//
// The commit-graph: each commit's position, its tree's position, its
// parents (by commit number, or `reach_outside` for one the index does not
// hold, as a shallow history's), its generation (topological level: one
// more than its highest parent's, one without a parent held) and its commit
// time. The bitmaps: for each selected object (a commit, or an annotated
// tag at a ref tip), the set of positions it reaches, itself included,
// coded as repo/bitmap.h codes it. Objects by type need no bitmap: the
// multi-pack index has every type.
//
// Bytes come from other nodes and are parsed as untrusted: every count is
// checked against the bytes, the order is a permutation, commits and
// bitmaps are by strictly increasing position, every parent is a commit
// held or `reach_outside`, every generation is the one its parents give
// (which also refuses a cycle), and every bitmap is checked without being
// built. What needs the multi-pack index (the types at the positions) is
// checked by its user. An index encodes back to exactly its bytes.
//
// Version 1, all integers big-endian:
//   "ILRX", version (u32 = 1), object format (u8: 1 sha1, 2 sha256), three
//   zero bytes, the multi-pack index's name (32 bytes), object count (u32),
//   the order (u32 each: the entry at each position), commit count (u32),
//   per commit its position (u32), tree position (u32), generation (u32),
//   commit time (u64) and parent count (u32), then every parent (u32 each,
//   the commits' parents in turn), bitmap count (u32), per bitmap its
//   position (u32) and coded length (u32), then every coding in turn.
//
// Pure; thread-safe.

#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/bitmap.h"

namespace ilmarinen::repo {

inline constexpr uint32_t reach_index_version = 1;
// A parent the index does not hold.
inline constexpr uint32_t reach_outside = 0xffffffff;

class MalformedReach : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct ReachCommit {
  uint32_t position = 0;
  uint32_t tree = 0;
  uint32_t generation = 1;
  uint64_t time = 0;
  // Commit numbers in this index's commits, or reach_outside.
  std::vector<uint32_t> parents;
  friend bool operator==(const ReachCommit&, const ReachCommit&) = default;
};

struct ReachBitmap {
  uint32_t position = 0;
  // Coded as repo/bitmap.h codes it, over every position.
  std::vector<uint8_t> coded;
  friend bool operator==(const ReachBitmap&, const ReachBitmap&) = default;
};

struct ReachIndex {
  git::ObjectFormat format = git::ObjectFormat::sha1;
  git::PackName midx{};
  // For each position, the multi-pack index's entry number.
  std::vector<uint32_t> order;
  // By position.
  std::vector<ReachCommit> commits;
  // By position.
  std::vector<ReachBitmap> bitmaps;
  friend bool operator==(const ReachIndex&, const ReachIndex&) = default;
};

// Throws std::invalid_argument for an index its parser would refuse.
std::vector<uint8_t> encode_reach_index(const ReachIndex& index);
// Throws MalformedReach for anything version 1 does not allow, a version
// other than 1 included.
ReachIndex parse_reach_index(std::span<const uint8_t> bytes);
// Throws MalformedReach for an index its parser would refuse.
void check_reach_index(const ReachIndex& index);

}  // namespace ilmarinen::repo
