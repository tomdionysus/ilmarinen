//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/repack.h"

#include <algorithm>
#include <stdexcept>

namespace ilmarinen::repo {
namespace {

[[noreturn]] void overflow() { throw std::invalid_argument("geometric repack: object counts past what 64 bits hold"); }

// factor * value, refusing what overflows.
uint64_t times(uint32_t factor, uint64_t value) {
  if (value > UINT64_MAX / factor) overflow();
  return value * factor;
}

uint64_t plus(uint64_t a, uint64_t b) {
  if (a > UINT64_MAX - b) overflow();
  return a + b;
}

}  // namespace

std::vector<PackId> geometric_roll_up(std::vector<PackWeight> packs, uint32_t factor) {
  if (factor < 2) throw std::invalid_argument("geometric repack: a factor below two");
  std::sort(packs.begin(), packs.end(), [](const PackWeight& a, const PackWeight& b) {
    if (a.objects != b.objects) return a.objects < b.objects;
    return a.pack < b.pack;
  });
  std::vector<PackId> ids;
  for (const auto& weight : packs) ids.push_back(weight.pack);
  std::sort(ids.begin(), ids.end());
  if (std::adjacent_find(ids.begin(), ids.end()) != ids.end()) throw std::invalid_argument("geometric repack: a pack listed twice");

  // From the largest down, the first pack less than `factor` times the next
  // smaller: everything below it is out of progression.
  size_t split = 0;
  for (size_t at = packs.size(); at-- > 1;) {
    if (packs[at].objects < times(factor, packs[at - 1].objects)) {
      split = at;
      break;
    }
  }
  if (split > 0) {
    // The roll-up grows past each pack less than `factor` times it.
    uint64_t total = 0;
    for (size_t at = 0; at < split; ++at) total = plus(total, packs[at].objects);
    while (split < packs.size() && packs[split].objects < times(factor, total)) {
      total = plus(total, packs[split].objects);
      ++split;
    }
  }
  std::vector<PackId> out;
  for (size_t at = 0; at < split; ++at) out.push_back(packs[at].pack);
  return out;
}

}  // namespace ilmarinen::repo
