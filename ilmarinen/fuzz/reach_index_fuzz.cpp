//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A reachability index as another node stored it. Only MalformedReach may
// escape; an index that parses encodes back to exactly its bytes, and each
// of its bitmaps decodes to a set whose one coding is the bitmap's.

#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/repo/reach_index.h"

namespace {

using namespace ilmarinen::repo;

void fail(const char* what) { throw std::logic_error(std::string("reach index: ") + what); }

void check(std::span<const uint8_t> data) {
  try {
    const auto index = parse_reach_index(data);
    const auto again = encode_reach_index(index);
    if (!std::equal(again.begin(), again.end(), data.begin(), data.end())) fail("an index that does not encode back to its bytes");
    const auto bits = static_cast<uint32_t>(index.order.size());
    for (const auto& bitmap : index.bitmaps) {
      if (encode_bitmap(decode_bitmap(bitmap.coded, bits)) != bitmap.coded) fail("a bitmap whose set codes otherwise");
    }
  } catch (const MalformedReach&) {
  }
}

const dannan::fuzz::Registration registration("reach_index", check, [] {
  ReachIndex index;
  index.midx = ilmarinen::git::PackName{1};
  index.order = {2, 0, 3, 1};
  index.commits = {{0, 1, 1, 1700000000, {reach_outside}}, {2, 3, 2, 1700000100, {0}}};
  Bitmap first(4);
  first.set(0);
  first.set(1);
  Bitmap second = first;
  second.set(2);
  second.set(3);
  index.bitmaps = {{0, encode_bitmap(first)}, {2, encode_bitmap(second)}};
  ReachIndex empty;
  empty.format = ilmarinen::git::ObjectFormat::sha256;
  return std::vector<std::vector<uint8_t>>{encode_reach_index(index), encode_reach_index(empty)};
});

}  // namespace
