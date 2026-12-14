//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/repack.h"

#include <algorithm>
#include <map>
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

RolledPack rolled_pack(git::ObjectFormat format, std::span<const RollSource> sources) {
  if (sources.empty()) throw std::invalid_argument("repack: no packs to roll up");
  const uint64_t frame = 12 + git::raw_size(format);
  RolledPack out;
  uint64_t count = 0;
  uint64_t at = 12;
  for (const auto& source : sources) {
    if (!source.index) throw std::invalid_argument("repack: a pack with no index");
    if (source.index->multi()) throw std::invalid_argument("repack: a multi-pack index given as a pack");
    if (source.index->format() != format) throw std::invalid_argument("repack: a pack of another object format");
    const auto length = source.index->pack_bytes().length;
    if (length < frame) throw std::invalid_argument("repack: a pack shorter than its header and checksum");
    count += source.header_count;
    if (count > UINT32_MAX) throw std::invalid_argument("repack: entries past the 2^32 - 1 a pack header counts");
    out.starts.push_back(at);
    if (at > UINT64_MAX - (length - frame)) throw std::invalid_argument("repack: pack lengths past what 64 bits hold");
    at += length - frame;
  }
  out.count = static_cast<uint32_t>(count);
  if (at > UINT64_MAX - git::raw_size(format)) throw std::invalid_argument("repack: pack lengths past what 64 bits hold");
  out.length = at + git::raw_size(format);
  return out;
}

std::vector<git::IndexEntry> rolled_entries(std::span<const RollSource> sources, const RolledPack& rolled) {
  if (rolled.starts.size() != sources.size()) throw std::invalid_argument("repack: a layout of other sources");
  std::map<git::ObjectId, git::IndexEntry> by_id;
  // Oldest first, so a later source's copy replaces an earlier one's.
  for (size_t source = 0; source < sources.size(); ++source) {
    const auto& index = *sources[source].index;
    for (size_t at = 0; at < index.size(); ++at) {
      auto entry = index.entry(at);
      entry.pack = 0;
      entry.offset = entry.offset - 12 + rolled.starts[source];
      by_id.insert_or_assign(entry.id, entry);
    }
  }
  std::vector<git::IndexEntry> out;
  out.reserve(by_id.size());
  for (auto& [id, entry] : by_id) out.push_back(entry);
  return out;
}

}  // namespace ilmarinen::repo
