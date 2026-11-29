//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Deltas (gitformat-pack, "Deltified representation"): the base's size and
// the result's as little-endian base-128 numbers; then instructions. A copy
// is 1xxxxxxx, its low four bits saying which of four offset bytes follow
// and the next three which of three size bytes, a size of 0 meaning 0x10000.
// An insert is 0xxxxxxx, its seven bits the count of bytes that follow. 0
// is reserved.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ilmarinen/git/delta.h"

namespace ilmarinen::git {
namespace {

std::vector<uint8_t> bytes(std::string_view text) { return {text.begin(), text.end()}; }

TEST(GitDelta, CopiesAndInsertsAsTheFormatSays) {
  const auto base = bytes("hello world");
  // base 11, result 13; copy offset 6 size 5 ("world"); insert ", hi" ; copy offset 0 size 4 ("hell").
  const std::vector<uint8_t> delta{11, 13, 0x91, 6, 5, 4, ',', ' ', 'h', 'i', 0x90, 4};
  EXPECT_EQ(delta_sizes(delta).base, 11u);
  EXPECT_EQ(delta_sizes(delta).result, 13u);
  EXPECT_EQ(apply_delta(base, delta, 1024), bytes("world, hihell"));
}

TEST(GitDelta, SizesAreBase128LittleEndian) {
  // 300 = 0b1_0010_1100: 0xac 0x02.
  const std::vector<uint8_t> delta{0xac, 0x02, 0x00};
  EXPECT_EQ(delta_sizes(delta).base, 300u);
  EXPECT_EQ(delta_sizes(delta).result, 0u);
}

TEST(GitDelta, ACopyOfSizeZeroIs0x10000) {
  std::vector<uint8_t> base(0x10000, 'x');
  // result 0x10000 = 0x80 0x80 0x04; copy with no offset or size bytes.
  const std::vector<uint8_t> delta{0x80, 0x80, 0x04, 0x80, 0x80, 0x04, 0x80};
  EXPECT_EQ(apply_delta(base, delta, 0x10000), base);
}

TEST(GitDelta, RefusesEveryMalformation) {
  const auto base = bytes("hello world");
  const std::vector<std::vector<uint8_t>> bad{
      {},                                                                     // no sizes
      {11},                                                                   // no result size
      {0x80},                                                                 // a size cut off
      {12, 5, 0x90, 5},                                                       // base size not the base's
      {11, 5, 0x00},                                                          // the reserved instruction
      {11, 5, 0x91, 8, 5},                                                    // a copy past the base's end
      {11, 5, 0x93, 0xff, 0xff, 1},                                           // a copy offset far past it
      {11, 5, 5, 'a', 'b'},                                                   // an insert past the delta's end
      {11, 6, 0x90, 5},                                                       // the result shorter than declared
      {11, 3, 0x90, 5},                                                       // the result longer than declared
      {11, 5, 0x91},                                                          // copy bytes cut off
      {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x01, 0},  // past 64 bits
  };
  for (size_t index = 0; index < bad.size(); ++index) {
    SCOPED_TRACE(index);
    EXPECT_THROW(apply_delta(base, bad[index], 1024), MalformedDelta);
  }
}

TEST(GitDelta, ADeclaredResultPastTheLimitIsRefusedBeforeAnythingIsBuilt) {
  // Declares a 2^40-byte result: refused by the limit, not by running out of memory.
  const std::vector<uint8_t> delta{11, 0x80, 0x80, 0x80, 0x80, 0x80, 0x20, 0x90, 1};
  EXPECT_THROW(apply_delta(bytes("hello world"), delta, 1u << 20), MalformedDelta);
}

// Creation's contract is the format's: applying the delta made from a base
// and a target gives the target back, and a target much like its base costs
// far less than storing it whole.

std::vector<uint8_t> random_bytes(size_t size, uint64_t seed) {
  std::vector<uint8_t> out(size);
  for (auto& byte : out) {
    seed = seed * 6364136223846793005ull + 1442695040888963407ull;
    byte = static_cast<uint8_t>(seed >> 56);
  }
  return out;
}

TEST(GitDeltaCreate, RoundTripsAndIsSmallForASmallChange) {
  const auto base = random_bytes(100000, 1);
  auto target = base;
  target[50000] ^= 0xff;
  target.insert(target.begin() + 70000, {'n', 'e', 'w'});
  target.erase(target.begin() + 10, target.begin() + 200);
  const auto delta = create_delta(base, target, target.size());
  ASSERT_TRUE(delta);
  EXPECT_EQ(apply_delta(base, *delta, target.size()), target);
  EXPECT_LT(delta->size(), 200u);
}

TEST(GitDeltaCreate, AnIdenticalTargetIsCopiesAlone) {
  const auto base = random_bytes(300000, 2);
  const auto delta = create_delta(base, base, base.size());
  ASSERT_TRUE(delta);
  EXPECT_EQ(apply_delta(base, *delta, base.size()), base);
  // Sizes, then a copy of at most 0x10000 every few bytes.
  EXPECT_LT(delta->size(), 64u);
}

TEST(GitDeltaCreate, EdgeSizesRoundTrip) {
  const auto some = random_bytes(1000, 3);
  for (const auto& [base, target] : std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>>{
           {{}, some}, {some, {}}, {{}, {}}, {random_bytes(5, 4), random_bytes(5, 5)}, {bytes("abc"), bytes("abcabcabc")}}) {
    const auto delta = create_delta(base, target, target.size() + 64);
    ASSERT_TRUE(delta);
    EXPECT_EQ(apply_delta(base, *delta, target.size()), target);
  }
}

TEST(GitDeltaCreate, UnrelatedDataIsNotWorthADelta) {
  const auto base = random_bytes(10000, 6);
  const auto target = random_bytes(10000, 7);
  EXPECT_FALSE(create_delta(base, target, target.size()));
  // Allowed a size past the target's, it is inserts, and still round-trips.
  const auto delta = create_delta(base, target, target.size() * 2);
  ASSERT_TRUE(delta);
  EXPECT_EQ(apply_delta(base, *delta, target.size()), target);
}

TEST(GitDeltaCreate, ABasePastTheIndexBoundIsNotIndexed) { EXPECT_FALSE(create_delta(random_bytes(1000, 8), random_bytes(1000, 8), 2000, 999)); }

}  // namespace
}  // namespace ilmarinen::git
