//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The pack store's paced completion (EachPiece), the progress budgets'
// rules for pieces: a budget bounds the store's progress, so it counts only
// while a write to the store is out; each write is given the whole budget,
// however long another has been out; a write that is out and never
// acknowledged still ends the operation at its budget.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <optional>
#include <stop_token>
#include <string>

#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/repo/completion.h"

namespace ilmarinen::repo {
namespace {

struct Out {
  bool finished = false;
  std::string why;
};

class PacedCompletionTest : public ::testing::Test {
 protected:
  std::shared_ptr<Completion<Out>> make() {
    return completion<Out>(
        time, io.get_executor(), [this](Out out) { answered = std::move(out); }, budget, "writing a pack's pieces", stopping.get_token(), true);
  }
  void advance(std::chrono::milliseconds by) {
    time.advance(by);
    io.restart();
    io.poll();
  }

  const std::chrono::milliseconds budget{120};
  dannan::test::SteppedTime time;
  boost::asio::io_context io;
  std::stop_source stopping;
  std::optional<Out> answered;
};

TEST_F(PacedCompletionTest, NoTimeCountsWhileNoWriteIsOut) {
  const auto paced = make();
  advance(budget * 10);
  EXPECT_FALSE(paced->ended());
  EXPECT_FALSE(answered);
  EXPECT_EQ(paced->write_out(), budget);
  EXPECT_FALSE(paced->ended());
  paced->finish(Out{true, ""});
  advance(std::chrono::milliseconds(0));
  ASSERT_TRUE(answered);
  EXPECT_TRUE(answered->finished);
}

// A, out for 110 of 120 ms; B starts then and is given the whole budget, not
// the 10 ms left; C's acknowledgement 5 ms later moves the deadline on, and
// B's write, past A's first deadline, still stands.
TEST_F(PacedCompletionTest, AWriteStartedLateIsGivenTheWholeBudget) {
  const auto paced = make();
  EXPECT_EQ(paced->write_out(), budget);
  advance(std::chrono::milliseconds(110));
  EXPECT_EQ(paced->write_out(), budget) << "the late write was given only what was left";
  advance(std::chrono::milliseconds(5));
  paced->acknowledged();
  advance(std::chrono::milliseconds(10));
  EXPECT_FALSE(paced->ended());
  EXPECT_FALSE(answered);
  paced->finish(Out{true, ""});
  advance(std::chrono::milliseconds(0));
}

// Counting only the writes out must not hide a stuck one: out and never
// acknowledged, it ends the operation at its budget, whatever else waits.
TEST_F(PacedCompletionTest, AWriteNeverAcknowledgedEndsAtItsBudget) {
  const auto paced = make();
  paced->write_out();
  advance(budget - std::chrono::milliseconds(1));
  EXPECT_FALSE(answered);
  advance(std::chrono::milliseconds(1));
  ASSERT_TRUE(answered) << "a write out and never acknowledged held the operation past its budget";
  EXPECT_FALSE(answered->finished);
  EXPECT_EQ(answered->why, "writing a pack's pieces: no piece written in 120 ms");
}

}  // namespace
}  // namespace ilmarinen::repo
