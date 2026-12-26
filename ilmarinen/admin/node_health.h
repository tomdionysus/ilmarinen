//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// This node's health as the administration kit's fixed routes carry it, from
// Dannan's readiness. A degraded node still takes work, as GET /health says
// of it to the load balancer. /ready is open to anyone, so it names the checks
// that keep the node out of service and never their reasons, which hold
// figures; those are behind a credential, on /api/v1/node.
//
// Thread-safe; waits on nothing but the readiness's own lock.

#include <vector>

#include "dannan/admin/common.h"
#include "dannan/status/readiness.h"

namespace ilmarinen::admin {

// /ready's answer.
dannan::admin::Readiness node_ready(const dannan::status::Readiness& readiness);

// Every check, by name, with its reason when it has one.
std::vector<dannan::admin::Check> node_checks(const dannan::status::Readiness& readiness);

}  // namespace ilmarinen::admin
