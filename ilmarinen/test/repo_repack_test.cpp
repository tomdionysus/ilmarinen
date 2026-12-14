//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The geometric repack's choice (repack.h; design, section 4.1), as git's
// `repack --geometric` makes it (builtin/repack.c, split_pack_geometry; git's
// t7703): an intact progression is left alone; small packs are rolled up,
// and so is a larger one when it is not `factor` times what is rolled up
// beneath it; the largest of a progression is never rewritten; the choice
// does not depend on the order the packs are listed in; and a factor below
// two, a pack twice or counts that overflow are refused.
//
// The roll-up's layout and index (TODO/2026-12-13-repack.md, "The roll-up"
// and "Offsets past 4 GiB", test 11): computed from the sources' indexes
// alone, with no bytes written, past 4 GiB and 8 GiB: each source starts
// where the one before ends, less its header and checksum; every entry moves
// by its source's place; an OFS_DELTA distance holds across the 4 GiB
// boundary; an object held twice is indexed once, from the newest source;
// the header counts every source's own entries, and a roll-up past 2^32 - 1
// entries is refused (git's pack header).

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/repack.h"

namespace ilmarinen::repo {
namespace {

const auto sha1 = git::ObjectFormat::sha1;
constexpr uint64_t gib = uint64_t{1} << 30;

PackId pack(uint8_t n) {
  PackId id{};
  id.bytes.fill(n);
  return id;
}

// Packs 1, 2, ... with these object counts.
std::vector<PackWeight> weighed(const std::vector<uint64_t>& counts) {
  std::vector<PackWeight> out;
  for (size_t at = 0; at < counts.size(); ++at) out.push_back({pack(static_cast<uint8_t>(at + 1)), counts[at]});
  return out;
}

std::vector<PackId> packs(const std::vector<uint8_t>& numbers) {
  std::vector<PackId> out;
  for (const auto n : numbers) out.push_back(pack(n));
  return out;
}

TEST(RepoRepack, AnIntactProgressionIsLeftAlone) {
  EXPECT_TRUE(geometric_roll_up(weighed({1, 2, 4})).empty());
  EXPECT_TRUE(geometric_roll_up(weighed({1, 100, 10000})).empty());
  EXPECT_TRUE(geometric_roll_up(weighed({7})).empty());
  EXPECT_TRUE(geometric_roll_up({}).empty());
}

TEST(RepoRepack, SmallPacksAreRolledUpAndTheLargestKept) {
  EXPECT_EQ(geometric_roll_up(weighed({1, 1, 1, 10})), packs({1, 2, 3}));
  EXPECT_EQ(geometric_roll_up(weighed({3, 3, 3, 3, 3})), packs({1, 2, 3, 4, 5}));
}

TEST(RepoRepack, ALargerPackNotFactorTimesTheRollUpJoinsIt) {
  // Three of one roll up to three; five is less than twice that.
  EXPECT_EQ(geometric_roll_up(weighed({1, 1, 1, 5})), packs({1, 2, 3, 4}));
  // Five is less than twice four; with it the roll-up is ten, and twenty is
  // twice that, so twenty stays.
  EXPECT_EQ(geometric_roll_up(weighed({1, 4, 5, 20})), packs({1, 2, 3}));
  EXPECT_EQ(geometric_roll_up(weighed({10, 15})), packs({1, 2}));
}

TEST(RepoRepack, TheFactorIsTheCallers) {
  EXPECT_TRUE(geometric_roll_up(weighed({1, 3, 9}), 3).empty());
  EXPECT_EQ(geometric_roll_up(weighed({1, 2, 9}), 3), packs({1, 2}));
  EXPECT_EQ(geometric_roll_up(weighed({1, 3, 9}), 4), packs({1, 2, 3}));
}

TEST(RepoRepack, TheChoiceDoesNotDependOnTheOrderGiven) {
  auto given = weighed({1, 1, 1, 5, 40});
  const auto expected = geometric_roll_up(given);
  EXPECT_EQ(expected, packs({1, 2, 3, 4}));
  std::reverse(given.begin(), given.end());
  EXPECT_EQ(geometric_roll_up(given), expected);
  std::rotate(given.begin(), given.begin() + 2, given.end());
  EXPECT_EQ(geometric_roll_up(given), expected);
}

TEST(RepoRepack, WhatCannotBeChosenFromIsRefused) {
  EXPECT_THROW((void)geometric_roll_up(weighed({1, 2}), 1), std::invalid_argument);
  EXPECT_THROW((void)geometric_roll_up(weighed({1, 2}), 0), std::invalid_argument);
  auto twice = weighed({1, 2});
  twice.push_back(twice.front());
  EXPECT_THROW((void)geometric_roll_up(twice), std::invalid_argument);
  // The same pack with two counts is listed twice too.
  auto recounted = weighed({1, 2, 4});
  recounted.push_back({pack(1), 8});
  EXPECT_THROW((void)geometric_roll_up(recounted), std::invalid_argument);
  EXPECT_THROW((void)geometric_roll_up(weighed({UINT64_MAX / 2 + 1, UINT64_MAX})), std::invalid_argument);
}

git::ObjectId oid(uint8_t n) {
  std::array<uint8_t, 20> raw{};
  raw.fill(n);
  return *git::ObjectId::from_raw(sha1, raw);
}

// A pack's index of `length` bytes, cut in GiB pieces, holding objects `n`
// at offsets, each a blob of 100 bytes.
git::PackIndex source(uint64_t length, const std::vector<std::pair<uint8_t, uint64_t>>& at) {
  git::PackBytes bytes{length, gib, {}};
  bytes.pieces.resize((length + gib - 1) / gib);
  for (size_t piece = 0; piece < bytes.pieces.size(); ++piece) bytes.pieces[piece].fill(static_cast<uint8_t>(piece + 1));
  std::vector<git::IndexEntry> entries;
  for (const auto& [n, offset] : at) entries.push_back({oid(n), git::ObjectType::blob, 100, 0, offset});
  return git::PackIndex::parse(git::encode_pack_index(sha1, bytes, entries));
}

TEST(RepoRepack, TheRolledIndexPast4And8GiBIsComputedFromTheSourcesAlone) {
  const auto a = source(3 * gib, {{1, 12}, {2, 1000}, {3, 3 * gib - 100}});
  const auto b = source(2 * gib, {{4, 12}, {5, 2 * gib - 100}});
  // Object 1 again, in the newest source.
  const auto c = source(4 * gib, {{6, 12}, {1, 4 * gib - 100}});
  const std::vector<RollSource> sources{{&a, 3}, {&b, 2}, {&c, 2}};

  const auto rolled = rolled_pack(sha1, sources);
  const uint64_t s0 = 12;
  const uint64_t s1 = s0 + 3 * gib - 32;
  const uint64_t s2 = s1 + 2 * gib - 32;
  EXPECT_EQ(rolled.count, 7u);
  EXPECT_EQ(rolled.starts, (std::vector<uint64_t>{s0, s1, s2}));
  EXPECT_EQ(rolled.length, s2 + 4 * gib - 32 + 20);
  EXPECT_GT(rolled.length, 8 * gib);
  // The second source straddles 4 GiB.
  EXPECT_LT(s1, 4 * gib);
  EXPECT_GT(s1 + 2 * gib - 32, 4 * gib);

  auto entries = rolled_entries(sources, rolled);
  std::sort(entries.begin(), entries.end(), [](const auto& x, const auto& y) { return x.id < y.id; });
  const std::vector<git::IndexEntry> expected{
      {oid(1), git::ObjectType::blob, 100, 0, s2 + 4 * gib - 100 - 12}, {oid(2), git::ObjectType::blob, 100, 0, s0 + 1000 - 12},
      {oid(3), git::ObjectType::blob, 100, 0, s0 + 3 * gib - 100 - 12}, {oid(4), git::ObjectType::blob, 100, 0, s1},
      {oid(5), git::ObjectType::blob, 100, 0, s1 + 2 * gib - 100 - 12}, {oid(6), git::ObjectType::blob, 100, 0, s2},
  };
  EXPECT_EQ(entries, expected);
  ASSERT_EQ(entries.size(), 6u);
  // An OFS_DELTA from object 5 to object 4 keeps its distance across 4 GiB.
  EXPECT_EQ(entries[4].offset - entries[3].offset, 2 * gib - 100 - 12);

  // It is an index the rolled pack's bytes can carry.
  git::PackBytes bytes{rolled.length, gib, {}};
  bytes.pieces.resize((rolled.length + gib - 1) / gib);
  const auto index = git::PackIndex::parse(git::encode_pack_index(sha1, bytes, entries));
  ASSERT_TRUE(index.find(oid(5)));
  EXPECT_EQ(index.find(oid(5))->offset, s1 + 2 * gib - 100 - 12);
}

TEST(RepoRepack, ARollUpItCannotMakeIsRefused) {
  const auto a = source(gib, {{1, 12}});
  const auto b = source(gib, {{2, 12}});
  EXPECT_THROW((void)rolled_pack(sha1, std::vector<RollSource>{}), std::invalid_argument);
  EXPECT_THROW((void)rolled_pack(sha1, std::vector<RollSource>{{&a, 1}, {nullptr, 1}}), std::invalid_argument);
  // Past git's 32-bit count of entries.
  EXPECT_THROW((void)rolled_pack(sha1, std::vector<RollSource>{{&a, UINT32_MAX}, {&b, 1}}), std::invalid_argument);
  EXPECT_NO_THROW((void)rolled_pack(sha1, std::vector<RollSource>{{&a, UINT32_MAX - 1}, {&b, 1}}));
  EXPECT_THROW((void)rolled_pack(git::ObjectFormat::sha256, std::vector<RollSource>{{&a, 1}, {&b, 1}}), std::invalid_argument);
  const std::vector<git::IndexedPack> both{{git::PackName{}, &a}};
  const auto multi = git::PackIndex::parse(git::multi_pack_index_of(sha1, both));
  EXPECT_THROW((void)rolled_pack(sha1, std::vector<RollSource>{{&a, 1}, {&multi, 1}}), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::repo
