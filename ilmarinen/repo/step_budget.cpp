//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/step_budget.h"

#include <limits>

namespace ilmarinen::repo {
namespace {

using Rep = std::chrono::milliseconds::rep;
constexpr auto most = std::numeric_limits<Rep>::max();

// `a` and `b` summed, or the longest budget a duration holds.
std::chrono::milliseconds plus(std::chrono::milliseconds a, std::chrono::milliseconds b) {
  return std::chrono::milliseconds(a.count() > most - b.count() ? most : a.count() + b.count());
}

}  // namespace

std::chrono::milliseconds step_budget(uint64_t bytes) {
  // Whole floors and what is left, so nothing overflows: at most 2^40 floors
  // of 120000 ms each, and a remainder under 2^24 bytes times 120000.
  const auto period = static_cast<uint64_t>(floor_period.count());
  const uint64_t at_floor = bytes / floor_bytes * period + (bytes % floor_bytes * period + floor_bytes - 1) / floor_bytes;
  if (at_floor <= period) return floor_period;
  return std::chrono::milliseconds(static_cast<Rep>(at_floor));
}

std::chrono::milliseconds index_offer_budget(uint64_t index_bytes, size_t active_nodes, std::chrono::milliseconds silent_peer) {
  const auto each = step_budget(index_bytes).count();
  const auto nodes = static_cast<uint64_t>(active_nodes);
  const auto all = nodes > static_cast<uint64_t>(most / each) ? most : each * static_cast<Rep>(nodes);
  return plus(std::chrono::milliseconds(all), silent_peer);
}

std::chrono::milliseconds commit_budget(uint64_t operations) {
  const auto each = operations > static_cast<uint64_t>(most) ? most : static_cast<Rep>(operations);
  return plus(std::chrono::seconds(60), std::chrono::milliseconds(each));
}

}  // namespace ilmarinen::repo
