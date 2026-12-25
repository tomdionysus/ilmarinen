//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/admin/cluster_members.h"

#include <map>
#include <stdexcept>
#include <utility>

namespace ilmarinen::admin {

namespace {

std::string state_of(const std::string& state) {
  if (state == "present") return "up";
  if (state == "draining") return "leaving";
  if (state == "silent" || state == "departed") return "down";
  throw std::logic_error("Dannan named a member's state " + state + ", which the cluster list does not know");
}

std::string address_of(const dannan::membership::NodeRecord& record) {
  if (record.host.empty()) return {};
  const bool v6 = record.host.find(':') != std::string::npos;
  return (v6 ? "[" + record.host + "]" : record.host) + ":" + std::to_string(record.port);
}

}  // namespace

std::vector<dannan::admin::ClusterMember> cluster_members(const std::vector<dannan::admin::DannanMember>& members,
                                                          const std::vector<dannan::membership::NodeRecord>& records) {
  std::map<std::string, const dannan::membership::NodeRecord*> known;
  for (const auto& record : records) known.emplace(to_string(record.id), &record);
  std::vector<dannan::admin::ClusterMember> out;
  out.reserve(members.size());
  for (const auto& member : members) {
    dannan::admin::ClusterMember listed;
    listed.id = member.id;
    listed.state = state_of(member.state);
    if (const auto found = known.find(member.id); found != known.end()) {
      listed.address = address_of(*found->second);
      if (const auto version = found->second->advert(version_advert)) listed.version.assign(version->begin(), version->end());
    }
    out.push_back(std::move(listed));
  }
  return out;
}

}  // namespace ilmarinen::admin
