//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The budgets on progress that bound a fetch and a push, in place of a total:
// git has no total on either, so a total would be a cap from our internals
// (the capability principle). One floor rate, 16 MiB in two minutes, is what
// a slow node legitimately moves; every step that moves bytes is given at
// least two minutes, and longer where its bytes at the floor take longer: a
// fetch's range, a push's piece, its index and an LFS piece alike. A commit
// is given 60 s and 1 ms for each operation it carries, as the store claims
// each; the 60 s is an assumption, set against the commit's time measured
// before and after these budgets.

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace ilmarinen::repo {

// The floor: this many bytes in this long.
inline constexpr uint64_t floor_bytes = uint64_t{16} << 20;
inline constexpr std::chrono::milliseconds floor_period{std::chrono::minutes(2)};

// How long a step that moves `bytes` may take: the floor's period, or the
// bytes at the floor rate when that is longer, rounded up to the millisecond.
std::chrono::milliseconds step_budget(uint64_t bytes);

// How long a push's index offer may take on Dagda 0.8.6, whose offer asks each
// active node in turn with no deadline of its own: the index's bytes at the
// floor for each of `active_nodes`, and `silent_peer` (the store's
// control_call and metadata_call) for one that never answers. It goes at
// the Dagda 0.9.0 repin, whose offer takes a deadline and asks side by side.
std::chrono::milliseconds index_offer_budget(uint64_t index_bytes, size_t active_nodes, std::chrono::milliseconds silent_peer);

// How long one attempt to commit `operations` may take: 60 s, and 1 ms each.
std::chrono::milliseconds commit_budget(uint64_t operations);

}  // namespace ilmarinen::repo
