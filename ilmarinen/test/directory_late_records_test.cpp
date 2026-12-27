//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The directory's answer to what a returning node brought
// (directory/late_records.h), from the cluster design:
// - 3.9: late data is never merged unasked and never dropped unasked; a write
//   the cluster never saw is kept as written, one it removed stays removed, and
//   one that cannot be told is an operator's;
// - 4.9: a hand-over is answered explicitly, an empty one too, and only when
//   every item was dealt with;
// - 3.7: a name decided in the founding left is not decided in this one, so the
//   name of each user and repository brought is owed a settlement.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/directory/late_records.h"
#include "ilmarinen/test/fixtures/scripted_late_batch.h"

namespace ilmarinen::directory {
namespace {

using Standing = LateRecord::Standing;
using Outcome = TakenOver::Outcome;
using Keys = std::vector<std::string>;

class LateRecordsTest : public ::testing::Test {
 protected:
  TakenOver run() {
    std::optional<TakenOver> out;
    take_over(
        batch,
        [this](std::string key, std::chrono::milliseconds, boost::asio::any_io_executor executor, LateBatch::Done done) {
          auto why = std::exchange(fail_owe, {});
          if (why.empty()) owed.push_back(key);
          boost::asio::post(executor, [why, done] { done(why); });
        },
        std::chrono::milliseconds(500), io.get_executor(), [&](TakenOver got) { out = std::move(got); });
    EXPECT_FALSE(out);
    io.restart();
    io.poll();
    EXPECT_TRUE(out);
    return out.value_or(TakenOver{});
  }

  boost::asio::io_context io;
  std::shared_ptr<test::ScriptedLateBatch> batch = std::make_shared<test::ScriptedLateBatch>();
  Keys owed;
  std::string fail_owe;
};

TEST_F(LateRecordsTest, AnEmptyBatchIsAnswered) {
  EXPECT_EQ(run().outcome, Outcome::taken);
  EXPECT_EQ(batch->taken, 1u);
}

TEST_F(LateRecordsTest, ARecordTheClusterNeverSawIsKeptAndOneItRemovedIsNot) {
  batch->records = {{"token/01", Standing::unseen, false}, {"token/02", Standing::removed, false}, {"token/03", Standing::held, false}};
  const auto out = run();
  EXPECT_EQ(out.outcome, Outcome::taken);
  EXPECT_EQ(out.kept, 1u);
  EXPECT_EQ(out.stay_removed, 1u);
  EXPECT_EQ(batch->kept, Keys{"token/01"});
  EXPECT_EQ(batch->taken, 1u);
  EXPECT_EQ(owed, Keys{});
}

TEST_F(LateRecordsTest, ABroughtRemovalTheClusterNeverSawIsKeptAndOwesNoName) {
  batch->records = {{"user/01", Standing::unseen, true}};
  EXPECT_EQ(run().outcome, Outcome::taken);
  EXPECT_EQ(batch->kept, Keys{"user/01"});
  EXPECT_EQ(owed, Keys{});
}

TEST_F(LateRecordsTest, TheNameOfEachUserAndRepositoryBroughtIsOwed) {
  batch->records = {{"repo/01", Standing::unseen, false},
                    {"repo/02", Standing::removed, false},
                    {"user/01", Standing::unseen, false},
                    {"user-token/01/02", Standing::unseen, false}};
  EXPECT_EQ(run().outcome, Outcome::taken);
  EXPECT_EQ(owed, (Keys{"repo/01", "user/01"}));
}

TEST_F(LateRecordsTest, ARecordThatCannotBeToldLeavesTheBatchUnansweredAndTheOthersKept) {
  batch->records = {{"token/01", Standing::uncertain, false}, {"token/02", Standing::unseen, false}};
  const auto out = run();
  EXPECT_EQ(out.outcome, Outcome::left);
  EXPECT_EQ(out.uncertain, 1u);
  EXPECT_EQ(out.named, Keys{"token/01"});
  EXPECT_EQ(batch->kept, Keys{"token/02"});
  EXPECT_EQ(batch->taken, 0u);
}

TEST_F(LateRecordsTest, EveryPageIsTakenOver) {
  batch->page_max = 2;
  batch->records = {{"token/01", Standing::unseen, false},
                    {"token/02", Standing::held, false},
                    {"token/03", Standing::held, false},
                    {"token/04", Standing::removed, false},
                    {"token/05", Standing::unseen, false}};
  EXPECT_EQ(run().outcome, Outcome::taken);
  EXPECT_EQ(batch->kept, (Keys{"token/01", "token/05"}));
}

TEST_F(LateRecordsTest, ACallThatFailsLeavesTheBatchUnanswered) {
  batch->records = {{"token/01", Standing::unseen, false}};
  batch->fail_list = "timed out";
  EXPECT_EQ(run().outcome, Outcome::unfinished);
  batch->fail_keep = "the disk is full";
  const auto out = run();
  EXPECT_EQ(out.outcome, Outcome::unfinished);
  EXPECT_EQ(out.why, "token/01 could not be kept: the disk is full");
  EXPECT_EQ(batch->taken, 0u);
  batch->fail_take = "timed out";
  EXPECT_EQ(run().outcome, Outcome::unfinished);
  EXPECT_EQ(run().outcome, Outcome::taken);
  EXPECT_EQ(batch->taken, 1u);
}

// The record is kept before its name is owed, so a node that stops between
// the two finds the record held when it runs again.
TEST_F(LateRecordsTest, ANameNotOwedBeforeTheEndIsOwedWhenRunAgain) {
  batch->records = {{"user/01", Standing::unseen, false}};
  fail_owe = "timed out";
  EXPECT_EQ(run().outcome, Outcome::unfinished);
  EXPECT_EQ(batch->taken, 0u);
  EXPECT_EQ(owed, Keys{});
  EXPECT_EQ(run().outcome, Outcome::taken);
  EXPECT_EQ(batch->kept, Keys{"user/01"});
  EXPECT_EQ(owed, Keys{"user/01"});
}

}  // namespace
}  // namespace ilmarinen::directory
