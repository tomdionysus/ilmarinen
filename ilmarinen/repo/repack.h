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
// Pure: waits on nothing; thread-safe.

#include <cstdint>
#include <vector>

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

}  // namespace ilmarinen::repo
