//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A reachability bitmap and its coding (repo/bitmap.h; design, section
// 4.5): the set's operations; every set has one coding, which decodes to
// it; every other coding is refused, whatever rule it breaks; a check
// builds nothing.

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "ilmarinen/repo/bitmap.h"

namespace ilmarinen::repo {
namespace {

void put32(std::vector<uint8_t>& out, uint32_t value) {
  for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
}

void put64(std::vector<uint8_t>& out, uint64_t value) {
  for (int shift = 56; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
}

// One run, as the coding writes it.
void run(std::vector<uint8_t>& out, bool fill, uint32_t clean, std::vector<uint64_t> literals) {
  put32(out, (fill ? 0x80000000u : 0) | clean);
  put32(out, static_cast<uint32_t>(literals.size()));
  for (const uint64_t word : literals) put64(out, word);
}

TEST(BitmapTest, ASetHoldsWhatIsSetAndCombines) {
  Bitmap a(130);
  a.set(0);
  a.set(64);
  a.set(129);
  EXPECT_TRUE(a.test(64));
  EXPECT_FALSE(a.test(65));
  EXPECT_EQ(a.count(), 3u);
  EXPECT_EQ(a.positions(), (std::vector<uint32_t>{0, 64, 129}));
  Bitmap b(130);
  b.set(64);
  b.set(100);
  Bitmap both = a;
  both |= b;
  EXPECT_EQ(both.positions(), (std::vector<uint32_t>{0, 64, 100, 129}));
  both.subtract(a);
  EXPECT_EQ(both.positions(), (std::vector<uint32_t>{100}));
  EXPECT_THROW(a.set(130), std::out_of_range);
  EXPECT_THROW(a.test(130), std::out_of_range);
  EXPECT_THROW(a |= Bitmap(129), std::invalid_argument);
  EXPECT_THROW(a.subtract(Bitmap(131)), std::invalid_argument);
}

TEST(BitmapTest, EverySetHasOneCodingThatDecodesToIt) {
  std::vector<Bitmap> sets;
  sets.emplace_back(0);
  sets.emplace_back(1);
  sets.emplace_back(64 * 10);
  Bitmap full(64 * 5 + 3);
  for (uint32_t at = 0; at < full.size(); ++at) full.set(at);
  sets.push_back(full);
  Bitmap mixed(64 * 40);
  for (uint32_t at = 64 * 3; at < 64 * 9; ++at) mixed.set(at);
  mixed.set(64 * 12 + 5);
  mixed.set(64 * 13 + 1);
  for (uint32_t at = 64 * 20; at < 64 * 21; ++at) mixed.set(at);
  for (uint32_t at = 64 * 21; at < 64 * 30; at += 3) mixed.set(at);
  sets.push_back(mixed);
  for (const auto& set : sets) {
    const auto coded = encode_bitmap(set);
    EXPECT_NO_THROW(check_bitmap(coded, set.size()));
    EXPECT_EQ(decode_bitmap(coded, set.size()), set);
  }
  // The mixed set: three zero words, six of ones, three zero words then two
  // literals, six zero words, one of ones then nine literals, ten zero words.
  std::vector<uint8_t> expected;
  run(expected, false, 3, {});
  run(expected, true, 6, {});
  run(expected, false, 3, {uint64_t{1} << 5, uint64_t{1} << 1});
  run(expected, false, 6, {});
  std::vector<uint64_t> thirds;
  for (uint32_t word = 21; word < 30; ++word) thirds.push_back(mixed.words()[word]);
  run(expected, true, 1, thirds);
  run(expected, false, 10, {});
  EXPECT_EQ(encode_bitmap(mixed), expected);
}

TEST(BitmapTest, EveryOtherCodingIsRefused) {
  const auto refused = [](const std::vector<uint8_t>& coded, uint32_t bits) {
    EXPECT_THROW(check_bitmap(coded, bits), MalformedBitmap);
    EXPECT_THROW(decode_bitmap(coded, bits), MalformedBitmap);
  };
  std::vector<uint8_t> coded;
  // Clean words split across two runs.
  run(coded, false, 2, {});
  run(coded, false, 2, {});
  refused(coded, 256);
  // A clean literal.
  coded.clear();
  run(coded, false, 1, {0});
  refused(coded, 128);
  coded.clear();
  run(coded, false, 1, {~uint64_t{0}});
  refused(coded, 128);
  // A run of no clean words after the first, or filling with ones.
  coded.clear();
  run(coded, false, 1, {5});
  run(coded, false, 0, {6});
  refused(coded, 192);
  coded.clear();
  run(coded, true, 0, {5});
  refused(coded, 64);
  // An empty run.
  coded.clear();
  run(coded, false, 0, {});
  refused(coded, 0);
  // Too few words, too many, cut short.
  coded.clear();
  run(coded, false, 1, {});
  refused(coded, 128);
  refused(coded, 0);
  coded.clear();
  run(coded, false, 1, {5});
  coded.pop_back();
  refused(coded, 128);
  // A bit past the set's size, and a fill of ones over a partial last word.
  coded.clear();
  run(coded, false, 0, {uint64_t{1} << 10});
  refused(coded, 10);
  coded.clear();
  run(coded, true, 1, {});
  refused(coded, 63);
  EXPECT_NO_THROW(check_bitmap(coded, 64));
}

TEST(BitmapTest, ACheckBuildsNothing) {
  // One run of 2^31 - 1 zero words declares a set of about 16 GiB; checked
  // against a smaller size it is refused at once, and against its own it
  // is accepted without building it.
  std::vector<uint8_t> coded;
  run(coded, false, 0x7fffffff, {});
  EXPECT_THROW(check_bitmap(coded, 64 * 1000), MalformedBitmap);
  // Every word of a set of 2^32 - 1 bits: 67108864 words, one run.
  std::vector<uint8_t> whole;
  run(whole, false, 67108864, {});
  EXPECT_NO_THROW(check_bitmap(whole, 0xffffffff));
}

}  // namespace
}  // namespace ilmarinen::repo
