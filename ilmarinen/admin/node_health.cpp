//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/admin/node_health.h"

#include <optional>
#include <string>

namespace ilmarinen::admin {

namespace {

bool takes_work(dannan::status::Health health) { return health == dannan::status::Health::ready || health == dannan::status::Health::degraded; }

}  // namespace

dannan::admin::Readiness node_ready(const dannan::status::Readiness& readiness) {
  if (takes_work(readiness.health())) return {};
  std::string names;
  for (const auto& check : readiness.checks())
    if (!takes_work(check.health)) names += (names.empty() ? "" : ", ") + check.name;
  // No check says so before startup is complete, or after it failed.
  return {false, names.empty() ? "the node has not started" : "not ready: " + names};
}

std::vector<dannan::admin::Check> node_checks(const dannan::status::Readiness& readiness) {
  std::vector<dannan::admin::Check> out;
  for (const auto& check : readiness.checks())
    out.push_back({check.name, check.health == dannan::status::Health::ready, check.reason.empty() ? std::nullopt : std::optional(check.reason)});
  return out;
}

}  // namespace ilmarinen::admin
