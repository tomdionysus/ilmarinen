//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/advertisement.h"

#include <algorithm>
#include <optional>

namespace ilmarinen::repo {
namespace {

// The value a ref's name carries: its first candidate's, the cluster's order.
std::optional<git::ObjectId> advertised(const RefSlot& ref) {
  if (ref.candidates.empty()) return std::nullopt;
  return ref.candidates.front().value;
}

}  // namespace

std::vector<protocol::LsRefsEntry> advertised_refs(const Meta& meta, const std::vector<std::pair<std::string, RefSlot>>& refs) {
  std::vector<protocol::LsRefsEntry> listed;
  std::optional<git::ObjectId> head;
  for (const auto& [name, slot] : refs) {
    if (deleted(slot)) continue;
    const auto value = advertised(slot);
    if (name == meta.head) head = value;
    if (value) listed.push_back({name, value, std::nullopt, std::nullopt});
    if (!conflicted(slot)) continue;
    for (size_t at = 0; at < slot.candidates.size(); ++at) {
      const auto& candidate = slot.candidates[at].value;
      if (!candidate) continue;
      listed.push_back({std::string(conflicts_prefix) + name + "/" + std::to_string(at + 1), candidate, std::nullopt, std::nullopt});
    }
  }
  std::sort(listed.begin(), listed.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
  std::vector<protocol::LsRefsEntry> out;
  out.reserve(listed.size() + 1);
  out.push_back({"HEAD", head, meta.head, std::nullopt});
  for (auto& entry : listed) out.push_back(std::move(entry));
  return out;
}

}  // namespace ilmarinen::repo
