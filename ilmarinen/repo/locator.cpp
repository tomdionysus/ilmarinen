//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/locator.h"

#include <algorithm>
#include <set>
#include <stdexcept>

namespace ilmarinen::repo {
namespace {

void check_multis(std::span<const git::PackIndex* const> multis) {
  for (const auto* multi : multis) {
    if (multi == nullptr) throw std::invalid_argument("locator: a null multi-pack index");
    if (!multi->multi()) throw std::invalid_argument("locator: a pack's index given as a multi-pack index");
  }
}

bool named(std::span<const git::PackIndex* const> multis, const git::PackName& pack) {
  for (const auto* multi : multis) {
    const auto& names = multi->pack_names();
    if (std::find(names.begin(), names.end(), pack) != names.end()) return true;
  }
  return false;
}

}  // namespace

std::vector<git::PackName> uncovered(std::span<const git::PackName> packs, std::span<const git::PackIndex* const> multis) {
  check_multis(multis);
  std::vector<git::PackName> out;
  for (const auto& pack : packs)
    if (!named(multis, pack)) out.push_back(pack);
  return out;
}

Locator::Locator(git::ObjectFormat format, std::vector<git::PackName> packs, std::vector<const git::PackIndex*> multis, std::vector<git::IndexedPack> indexes) {
  check_multis(multis);
  const std::set<git::PackName> present(packs.begin(), packs.end());
  if (present.size() != packs.size()) throw std::invalid_argument("locator: a pack named twice");
  for (const auto* multi : multis) {
    if (multi->format() != format) throw std::invalid_argument("locator: a multi-pack index of another object format");
    Multi entry{multi, {}};
    for (const auto& name : multi->pack_names()) entry.present.push_back(present.count(name) != 0);
    _multis.push_back(std::move(entry));
  }
  for (const auto& pack : uncovered(packs, multis)) {
    const auto found = std::find_if(indexes.begin(), indexes.end(), [&](const git::IndexedPack& given) { return given.name == pack; });
    if (found == indexes.end() || found->index == nullptr) throw std::invalid_argument("locator: a pack no multi-pack index names, without its index");
    if (found->index->multi()) throw std::invalid_argument("locator: a multi-pack index given as a pack's index");
    if (found->index->format() != format) throw std::invalid_argument("locator: a pack's index of another object format");
    _uncovered.push_back(*found);
  }
}

std::optional<Location> Locator::find(const git::ObjectId& id) const {
  for (const auto& multi : _multis) {
    const auto entry = multi.index->find(id);
    if (entry && entry->pack < multi.present.size() && multi.present[entry->pack])
      return Location{multi.index->pack_names()[entry->pack], entry->offset, entry->type, entry->size};
  }
  for (const auto& pack : _uncovered) {
    const auto entry = pack.index->find(id);
    if (entry) return Location{pack.name, entry->offset, entry->type, entry->size};
  }
  return std::nullopt;
}

}  // namespace ilmarinen::repo
