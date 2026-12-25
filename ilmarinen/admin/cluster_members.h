//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The cluster's members as the administration API's list carries them
// (dannan/admin/common.h, ClusterMember): Dannan's members of the agreed
// roster, by this node's partition reading, with what each node's record says
// of it. Present is up, draining is leaving, silent and departed are down;
// Dannan names no member that is still joining. The address is the record's
// host and port, an IPv6 host in brackets. The version is the one the node
// itself advertises under `version_advert`: a record holds none otherwise.
// What no record says is empty, never guessed.
//
// Pure: waits on nothing; thread-safe.

#include <string>
#include <vector>

#include "dannan/admin/common.h"
#include "dannan/admin/dannan_routes.h"
#include "dannan/membership/node_record.h"

namespace ilmarinen::admin {

// The advert each node says its own version in, as text.
inline constexpr const char* version_advert = "ilmarinen/version";

// `records`: every node record this node knows, its own included.
std::vector<dannan::admin::ClusterMember> cluster_members(const std::vector<dannan::admin::DannanMember>& members,
                                                          const std::vector<dannan::membership::NodeRecord>& records);

}  // namespace ilmarinen::admin
