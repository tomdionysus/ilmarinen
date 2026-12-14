//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Which packs a repack rolls into one (TODO/2026-11-29-design.md, section
// 4.1: geometric repack under a lease), as `git repack --geometric=<factor>`
// chooses them (git's builtin/repack.c, split_pack_geometry): the packs in
// order of their object counts, smallest first, the smallest ones rolled up
// until every pack left holds at least `factor` times as many objects as the
// next smaller and the rolled-up pack together. A repository pushed to often
// so keeps a logarithmic number of packs, each push's small pack soon folded
// into a larger one, without ever rewriting the largest.
//
// The packs chosen are rolled into one by copying, never recompressing
// (TODO/2026-12-13-repack.md, "The roll-up"): one pack header, then each
// source's bytes from offset 12 to its checksum, oldest first, whole and in
// their own order, so every OFS_DELTA distance holds; then the checksum over
// all of it. The new pack's index is computed from the sources' indexes
// alone: each entry's offset moved by its source's place, an object held by
// more than one source indexed once, from the newest, its other copies left
// in the bytes (another entry's OFS_DELTA may name one). Offsets are 64 bits
// throughout, so a rolled pack past 4 GiB needs nothing more; the header's
// count is git's 32 bits, so a roll-up past 2^32 - 1 entries is refused.
//
// Pure: waits on nothing; thread-safe.

#include <cstdint>
#include <span>
#include <vector>

#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/records.h"

namespace ilmarinen::repo {

inline constexpr uint32_t default_geometric_factor = 2;

struct PackWeight {
  PackId pack;
  uint64_t objects = 0;
};

// The packs to roll into one, smallest first; none when the packs already
// progress by `factor`. Ties in object count are ordered by pack id, so every
// node chooses alike. Throws std::invalid_argument for a factor below 2, a
// pack listed twice, or counts whose products overflow.
std::vector<PackId> geometric_roll_up(std::vector<PackWeight> packs, uint32_t factor = default_geometric_factor);

// A pack to roll up: its own index, and the count its own header gives,
// which a rolled pack's index falls short of by the copies it omits.
struct RollSource {
  const git::PackIndex* index = nullptr;
  uint32_t header_count = 0;
};

// Where the rolled pack's parts lie.
struct RolledPack {
  // The header's: every source's own count together.
  uint32_t count = 0;
  // Each source's first copied byte in the rolled pack, in source order.
  std::vector<uint64_t> starts;
  // The whole rolled pack, its checksum included.
  uint64_t length = 0;
};

// The rolled pack of `sources`, oldest first. Throws std::invalid_argument
// for no sources, an index missing, a multi-pack index or one of another
// format than `format`, a source shorter than a header and checksum, or
// counts past 2^32 - 1 or lengths past 2^64 together.
RolledPack rolled_pack(git::ObjectFormat format, std::span<const RollSource> sources);

// The rolled pack's index entries, every one in pack 0: each source's
// entries moved to its place in `rolled`, an object held by more than one
// source taken from the newest (the last).
std::vector<git::IndexEntry> rolled_entries(std::span<const RollSource> sources, const RolledPack& rolled);

}  // namespace ilmarinen::repo
