//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The reachability index's stored form (repo/reach_index.h; design, section
// 4.5): an index encodes and parses back to itself, byte for byte; a
// version other than 1 is refused; so is every index the format does not
// allow: an order that is not a permutation, commits or bitmaps out of
// position order, a parent not held, a generation its parents do not give
// (and with it a cycle), a bitmap not coded over the objects, and bytes cut
// short or left over.

#include <gtest/gtest.h>

#include <vector>

#include "ilmarinen/repo/reach_index.h"

namespace ilmarinen::repo {
namespace {

// Six objects: c0 <- c1 <- c2 at positions 0, 2, 4, their trees at 1, 3, 5;
// c0's parent is outside (a shallow history). Bitmaps at c1 and c2.
ReachIndex sample() {
  ReachIndex index;
  index.format = git::ObjectFormat::sha1;
  index.midx = git::PackName{7, 7, 7};
  index.order = {5, 0, 4, 1, 3, 2};
  index.commits = {
      {0, 1, 1, 1700000000, {reach_outside}},
      {2, 3, 2, 1700000100, {0}},
      {4, 5, 3, 1700000200, {1}},
  };
  Bitmap one(6);
  for (uint32_t at : {0, 1, 2, 3}) one.set(at);
  Bitmap two = one;
  two.set(4);
  two.set(5);
  index.bitmaps = {{2, encode_bitmap(one)}, {4, encode_bitmap(two)}};
  return index;
}

TEST(ReachIndexTest, AnIndexParsesBackToItselfByteForByte) {
  const auto index = sample();
  const auto bytes = encode_reach_index(index);
  const auto parsed = parse_reach_index(bytes);
  EXPECT_EQ(parsed, index);
  EXPECT_EQ(encode_reach_index(parsed), bytes);
  EXPECT_EQ(decode_bitmap(parsed.bitmaps[1].coded, 6).count(), 6u);
  // And an empty one.
  ReachIndex empty;
  empty.format = git::ObjectFormat::sha256;
  EXPECT_EQ(parse_reach_index(encode_reach_index(empty)), empty);
}

TEST(ReachIndexTest, AnotherVersionIsRefused) {
  auto bytes = encode_reach_index(sample());
  bytes[7] = 2;
  EXPECT_THROW(parse_reach_index(bytes), MalformedReach);
}

TEST(ReachIndexTest, WhatTheFormatDoesNotAllowIsRefused) {
  const auto refused = [](const ReachIndex& index) { EXPECT_THROW(encode_reach_index(index), std::invalid_argument); };
  auto index = sample();
  index.order[0] = 4;  // 4 twice
  refused(index);
  index = sample();
  index.order[0] = 6;
  refused(index);
  index = sample();
  std::swap(index.commits[0].position, index.commits[1].position);
  refused(index);
  index = sample();
  index.commits[2].parents = {3};
  refused(index);
  index = sample();
  index.commits[2].generation = 4;
  refused(index);
  index = sample();
  index.commits[2].tree = 6;
  refused(index);
  // A cycle: c0's parent is c2, and no generations can agree.
  index = sample();
  index.commits[0].parents = {2};
  index.commits[0].generation = 4;
  refused(index);
  index = sample();
  std::swap(index.bitmaps[0], index.bitmaps[1]);
  refused(index);
  index = sample();
  // A bit past the six objects (an empty set of 7 codes as one of 6 does).
  Bitmap past(7);
  past.set(6);
  index.bitmaps[0].coded = encode_bitmap(past);
  refused(index);
  index = sample();
  index.bitmaps[0].position = 6;
  refused(index);
}

TEST(ReachIndexTest, BytesCutShortOrLeftOverAreRefused) {
  const auto bytes = encode_reach_index(sample());
  for (size_t length = 0; length < bytes.size(); ++length) {
    EXPECT_THROW(parse_reach_index(std::span<const uint8_t>(bytes).first(length)), MalformedReach) << length;
  }
  auto longer = bytes;
  longer.push_back(0);
  EXPECT_THROW(parse_reach_index(longer), MalformedReach);
  auto reserved = bytes;
  reserved[9] = 1;
  EXPECT_THROW(parse_reach_index(reserved), MalformedReach);
}

}  // namespace
}  // namespace ilmarinen::repo
