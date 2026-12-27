//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The wait for a space to open (node/await_opening.h), from the cluster design:
// - 4.1: a fixed domain is refused until its identity has reached the node, and
//   a decided space's birth needs a deciding half; neither ends the wait, and
//   each is asked again on a change, never on a timer;
// - 4.1: an opening whose end was not learnt is safe to repeat;
// - an ended domain opens nothing, whatever changes.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <chrono>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/node/await_opening.h"

namespace ilmarinen::node {
namespace {

using Outcome = OpenAnswer::Outcome;

class AwaitOpeningTest : public ::testing::Test {
 protected:
  AwaitOpeningTest() {
    wait = std::make_shared<AwaitOpening>(
        [this](std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(OpenAnswer)> done) {
          deadlines.push_back(deadline);
          asked.push_back([executor, done = std::move(done)](OpenAnswer answer) { boost::asio::post(executor, [done, answer] { done(answer); }); });
        },
        std::chrono::milliseconds(700), io.get_executor(), [this] { told.push_back("opened"); }, [this](std::string why) { told.push_back("waiting: " + why); },
        [this](std::string why) { told.push_back("refused: " + why); });
  }
  ~AwaitOpeningTest() override { wait->stop(); }

  // Answers the oldest ask not yet answered.
  void answer(Outcome outcome, std::string why = {}) {
    ASSERT_FALSE(asked.empty());
    auto next = std::move(asked.front());
    asked.pop_front();
    next({outcome, std::move(why)});
    run();
  }
  void run() {
    io.restart();
    io.poll();
  }
  using Told = std::vector<std::string>;

  boost::asio::io_context io;
  std::vector<std::chrono::milliseconds> deadlines;
  std::deque<std::function<void(OpenAnswer)>> asked;
  Told told;
  std::shared_ptr<AwaitOpening> wait;
};

TEST_F(AwaitOpeningTest, ASpaceThatOpensIsToldOnceAndAskedForNoMore) {
  wait->changed();
  ASSERT_EQ(deadlines, std::vector<std::chrono::milliseconds>{std::chrono::milliseconds(700)});
  answer(Outcome::opened);
  EXPECT_EQ(told, Told{"opened"});
  wait->changed();
  run();
  EXPECT_TRUE(asked.empty());
  EXPECT_EQ(told, Told{"opened"});
}

TEST_F(AwaitOpeningTest, ASpaceNotYetToBeOpenedIsAskedForAgainOnAChangeAndNotBefore) {
  wait->changed();
  answer(Outcome::not_yet, "the domain has not reached this node");
  EXPECT_EQ(told, Told{"waiting: the domain has not reached this node"});
  EXPECT_TRUE(asked.empty());
  wait->changed();
  ASSERT_EQ(asked.size(), 1u);
  answer(Outcome::opened);
  EXPECT_EQ(told, (Told{"waiting: the domain has not reached this node", "opened"}));
}

TEST_F(AwaitOpeningTest, ChangesToldDuringAnAskMakeOneMoreAfterIt) {
  wait->changed();
  wait->changed();
  wait->changed();
  EXPECT_EQ(asked.size(), 1u);
  answer(Outcome::not_yet, "no majority");
  EXPECT_EQ(asked.size(), 1u);
  answer(Outcome::not_yet, "no majority");
  EXPECT_TRUE(asked.empty());
}

TEST_F(AwaitOpeningTest, AnOpeningWhoseEndWasNotLearntIsRepeatedOnceThenWaitsForAChange) {
  wait->changed();
  answer(Outcome::unsettled, "timed out");
  ASSERT_EQ(asked.size(), 1u);
  answer(Outcome::unsettled, "timed out");
  EXPECT_TRUE(asked.empty());
  // The next change begins anew, its own repeat included.
  wait->changed();
  answer(Outcome::unsettled, "timed out");
  ASSERT_EQ(asked.size(), 1u);
  answer(Outcome::opened);
  EXPECT_EQ(told, (Told{"waiting: timed out", "waiting: timed out", "waiting: timed out", "opened"}));
}

TEST_F(AwaitOpeningTest, ARefusalEndsTheWaitWhateverChanged) {
  wait->changed();
  wait->changed();
  answer(Outcome::refused, "the domain has ended");
  wait->changed();
  run();
  EXPECT_TRUE(asked.empty());
  EXPECT_EQ(told, Told{"refused: the domain has ended"});
}

TEST_F(AwaitOpeningTest, StoppedItTellsNothingOfAnAnswerThatComesAfter) {
  wait->changed();
  wait->stop();
  answer(Outcome::opened);
  wait->changed();
  EXPECT_TRUE(asked.empty());
  EXPECT_EQ(told, Told{});
}

}  // namespace
}  // namespace ilmarinen::node
