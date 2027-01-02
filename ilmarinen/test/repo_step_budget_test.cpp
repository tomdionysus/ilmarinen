//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The budgets on progress (TODO/ACTIVE.md, Decisions, "Progress budgets
// replace the fetch and push totals", LDC's values): one floor of 16 MiB in
// two minutes; each step's budget the longer of two minutes and its bytes at
// the floor; a larger piece gets a longer budget and never a shorter one; the
// index offer on Dagda 0.8.6 its bytes at the floor for each active node and
// a silent peer's calls; a commit 60 s and 1 ms for each operation, up to
// operations_max 4097 at about 64 s.

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <limits>

#include "ilmarinen/repo/step_budget.h"

namespace ilmarinen::repo {
namespace {

using std::chrono::milliseconds;
using std::chrono::minutes;
using std::chrono::seconds;

TEST(StepBudget, IsTheFloorsPeriodUpToTheFloorsBytes) {
  EXPECT_EQ(step_budget(0), minutes(2));
  EXPECT_EQ(step_budget(1), minutes(2));
  EXPECT_EQ(step_budget(floor_bytes), minutes(2));
}

TEST(StepBudget, PastTheFloorsBytesIsTheirTimeAtTheFloorRoundedUp) {
  EXPECT_EQ(step_budget(2 * floor_bytes), minutes(4));
  EXPECT_EQ(step_budget(floor_bytes + 1), milliseconds(120'001));
  EXPECT_EQ(step_budget(uint64_t{1} << 30), minutes(128));
}

TEST(StepBudget, ALargerPieceNeverGetsAShorterBudget) {
  const uint64_t sizes[] = {
      0, 1, uint64_t{16} << 10, floor_bytes, floor_bytes + 1, uint64_t{64} << 20, uint64_t{1} << 40, std::numeric_limits<uint64_t>::max()};
  for (size_t i = 1; i < std::size(sizes); ++i) EXPECT_GE(step_budget(sizes[i]), step_budget(sizes[i - 1])) << sizes[i];
  EXPECT_GT(step_budget(uint64_t{64} << 20), step_budget(floor_bytes));
  EXPECT_GT(step_budget(std::numeric_limits<uint64_t>::max()), step_budget(uint64_t{1} << 63));
}

TEST(IndexOfferBudget, IsTheIndexAtTheFloorForEachActiveNodeAndASilentPeersCalls) {
  const milliseconds silent = seconds(30) + minutes(5);
  EXPECT_EQ(index_offer_budget(1000, 3, silent), 3 * minutes(2) + silent);
  EXPECT_EQ(index_offer_budget(2 * floor_bytes, 3, silent), 3 * minutes(4) + silent);
  EXPECT_EQ(index_offer_budget(1000, 1, silent), minutes(2) + silent);
  EXPECT_GT(index_offer_budget(1000, 5, silent), index_offer_budget(1000, 3, silent));
  EXPECT_GE(index_offer_budget(uint64_t{64} << 20, 3, silent), index_offer_budget(floor_bytes, 3, silent));
}

TEST(CommitBudget, IsSixtySecondsAndAMillisecondForEachOperation) {
  EXPECT_EQ(commit_budget(0), seconds(60));
  EXPECT_EQ(commit_budget(1), milliseconds(60'001));
  EXPECT_EQ(commit_budget(4097), milliseconds(64'097));
}

}  // namespace
}  // namespace ilmarinen::repo
