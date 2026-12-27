//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/index_watch.h"

#include <algorithm>
#include <limits>
#include <utility>

#include "dannan/identity/random_id.h"

namespace ilmarinen::node {
namespace {

constexpr const char* indexes_check = "ilmarinen.indexes";

size_t behind_past(size_t rule) {
  const size_t least = std::max<size_t>(rule, 1);
  return least > std::numeric_limits<size_t>::max() / behind_factor ? std::numeric_limits<size_t>::max() : least * behind_factor;
}

std::string described(const repo::RepoId& repo, const repo::PacksIndexed& counts) {
  return "repository " + dannan::identity::to_string(repo) + " has " + std::to_string(counts.outside) + " of its " + std::to_string(counts.packs) +
         " packs outside its usable indexes";
}

}  // namespace

IndexWatch::IndexWatch(size_t max_unnamed_packs, Set set, Write write)
    : _rule(max_unnamed_packs), _behind_past(behind_past(max_unnamed_packs)), _set(std::move(set)), _write(std::move(write)) {}

void IndexWatch::look(const repo::RepoId& repo, repo::PacksIndexed counts) {
  dannan::contract::Lock lock(_mutex);
  const auto known = _behind.find(repo);
  if (known != _behind.end()) {
    if (counts.outside <= _rule) {
      _behind.erase(known);
      if (_behind.empty()) _more = false;
    } else {
      if (known->second == counts) return;
      known->second = counts;
    }
    return tell();
  }
  if (counts.outside <= _behind_past) return;
  const auto allowed = "; maintenance.index.max_unnamed_packs allows " + std::to_string(_rule) + ", so its builds are failing or not keeping up";
  if (_behind.size() < behind_most) {
    _behind.emplace(repo, counts);
    _write(described(repo, counts) + allowed);
    return tell();
  }
  if (_more) return;
  _more = true;
  _write(described(repo, counts) + allowed + "; more than " + std::to_string(behind_most) + " repositories are behind, and no more are named");
  tell();
}

void IndexWatch::tell() {
  if (_behind.empty()) return _set(indexes_check, dannan::status::Health::ready, {});
  const auto worst = std::max_element(_behind.begin(), _behind.end(), [](const auto& a, const auto& b) { return a.second.outside < b.second.outside; });
  const auto count = _behind.size();
  _set(indexes_check, dannan::status::Health::degraded,
       (_more ? "at least " : "") + std::to_string(count) + (count == 1 ? " repository" : " repositories") +
           " with indexes far behind the packs; the worst: " + described(worst->first, worst->second));
}

}  // namespace ilmarinen::node
