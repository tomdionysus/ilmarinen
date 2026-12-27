//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/figures.h"

#include <variant>

namespace ilmarinen::node {
namespace {

Figure figure_of(const dannan::status::Surface::Snapshot& published, const std::string& key) {
  const auto found = published.values.find("dagda." + key);
  if (found == published.values.end()) return std::nullopt;
  const auto* value = std::get_if<uint64_t>(&found->second);
  return value ? Figure(*value) : std::nullopt;
}

}  // namespace

Figures store_figures(const dannan::status::Surface::Snapshot& published, const std::vector<PublishedSpace>& spaces) {
  const auto figure = [&](const std::string& key) { return figure_of(published, key); };
  Figures out;
  out.history_truncations = figure("maintenance.history_truncations");
  for (const auto& space : spaces) {
    const auto of_space = [&](const std::string& name) { return figure("heads." + space.published_as + "." + name); };
    SpaceFigures one;
    one.name = space.name;
    one.history_records = of_space("history_records");
    one.history_file_bytes = of_space("history_file_bytes");
    one.history_resident_payload_bytes = of_space("history_resident_payload_bytes");
    one.head_holders = of_space("head_holders");
    one.head_holders_present = of_space("head_holders_present");
    one.heads_set_aside = of_space("heads_set_aside");
    one.claims_owed_commits = of_space("claims_owed_commits");
    one.claims_owed_bytes = of_space("claims_owed_bytes");
    one.claims_owed_dropped = of_space("claims_owed_dropped");
    out.spaces.push_back(std::move(one));
  }
  return out;
}

StoresFill stores_fill(const dannan::status::Surface::Snapshot& published) {
  const auto store = [&](const std::string& name) { return StoreFill{figure_of(published, name + ".used"), figure_of(published, name + ".limit")}; };
  return {store("control"), store("storage")};
}

}  // namespace ilmarinen::node
