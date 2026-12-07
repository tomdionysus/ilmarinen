//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Helpers for tests on Dagda's simulated nodes (Dagda's guide, "Testing on
// simulated nodes"): an asynchronous call made with an executor of the
// world's io and the world stepped until it completes, and whether every node
// has met every other.

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

#include "dagda/test/fixtures/sim_nodes.h"

namespace ilmarinen::repo::testing {

// Starts the call with the world's executor and a completion, and steps the
// world until it completes: its value, or none when it never did.
template <class T, class Start>
std::optional<T> call(dannan::test::sim::World& world, Start&& start) {
  auto result = std::make_shared<std::optional<T>>();
  start(world.io.get_executor(), [result](T value) { *result = std::move(value); });
  if (!dagda::test::run_paced(world, [&] { return result->has_value(); })) return std::nullopt;
  return std::move(*result);
}

inline bool everyone_knows_everyone(dannan::test::sim::SimNodes& nodes) {
  for (size_t i = 0; i < nodes.size(); ++i) {
    if (!nodes.up(i)) return false;
    const auto roster = nodes.node(i).context().nodes().active();
    for (size_t j = 0; j < nodes.size(); ++j)
      if (i != j && std::none_of(roster.begin(), roster.end(), [&](const auto& record) { return record.id == nodes.id(j); })) return false;
  }
  return true;
}

}  // namespace ilmarinen::repo::testing
