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

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "ilmarinen/repo/repack.h"

namespace ilmarinen::repo {
namespace {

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

}  // namespace
}  // namespace ilmarinen::repo
