//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A repository shard entry as another node wrote it. Only MalformedEntry may
// escape; an entry that decodes encodes back to exactly its bytes, and
// merges with itself to itself.

#include <algorithm>
#include <span>
#include <stdexcept>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/repo/records.h"

namespace {

using namespace ilmarinen::repo;

void check(std::span<const uint8_t> data) {
  try {
    const auto entry = decode_entry(data);
    const auto again = encode(entry);
    if (!std::equal(again.begin(), again.end(), data.begin(), data.end())) throw std::logic_error("an entry that does not encode back to its bytes");
    if (!(merge(entry, entry) == entry)) throw std::logic_error("an entry that does not merge with itself to itself");
  } catch (const MalformedEntry&) {
  }
}

const dannan::fuzz::Registration registration("repo_entry", check, [] {
  NodeId one;
  one.bytes.fill(1);
  NodeId two;
  two.bytes.fill(2);
  std::array<uint8_t, 20> raw{};
  raw.fill(7);
  const auto id = *ilmarinen::git::ObjectId::from_raw(ilmarinen::git::ObjectFormat::sha1, raw);
  const auto ref = write<RefValue>(std::nullopt, id, {one, 1}, 10);
  PackId midx{};
  midx.bytes.fill(9);
  const auto conflicted_ref = merge(write<RefValue>(ref, std::nullopt, {two, 1}, 20), write<RefValue>(ref, id, {one, 2}, 30));
  return std::vector<std::vector<uint8_t>>{
      encode(Entry{write<Meta>(std::nullopt, {ilmarinen::git::ObjectFormat::sha256, "refs/heads/main"}, {one, 1}, 5)}),
      encode(Entry{ref}),
      encode(Entry{conflicted_ref}),
      encode(Entry{write<PackValue>(std::nullopt, true, {two, 3}, -1)}),
      encode(Entry{merge(write<PackId>(std::nullopt, PackId{}, {one, 4}, 8), write<PackId>(std::nullopt, midx, {two, 4}, 9))}),
      encode(
          Entry{merge(write<ReachValue>(std::nullopt, ReachValue{PackId{}}, {one, 6}, 13), write<ReachValue>(std::nullopt, ReachValue{midx}, {two, 6}, 14))}),
      encode(Entry{merge(write<LfsValue>(std::nullopt, LfsValue{5, 4, {midx.bytes, midx.bytes}}, {one, 5}, 11),
                         write<LfsValue>(std::nullopt, LfsValue{}, {two, 5}, 12))}),
  };
});

}  // namespace
