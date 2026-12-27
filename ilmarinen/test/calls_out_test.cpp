//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A component's calls out in the store, ended by its stop (law 4: a stop is
// bounded whatever a peer does): each is answered once, by whichever of the
// store and the stop is first; after a cut the store's late answer reaches
// nothing of the caller; an answer is posted, never given inline.

#include "ilmarinen/limit/calls_out.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ilmarinen::limit {
namespace {

struct CallsOutTest : ::testing::Test {
  std::function<void(std::string)> ask(std::string cut) {
    return calls.out<std::string>(io->get_executor(), [this](std::string answer) { answers.push_back(std::move(answer)); }, std::move(cut));
  }
  std::vector<std::string> answers;
  std::unique_ptr<boost::asio::io_context> io = std::make_unique<boost::asio::io_context>();
  CallsOut calls;
};

TEST_F(CallsOutTest, AnAnswerReachesTheCallerAndAStopAfterItDoesNothing) {
  const auto store = ask("cut");
  store("answered");
  calls.stop();
  io->run();
  EXPECT_EQ(answers, std::vector<std::string>{"answered"});
}

TEST_F(CallsOutTest, AStopEndsEveryCallOutOnItsExecutorAndNotInline) {
  const auto first = ask("first cut");
  const auto second = ask("second cut");
  calls.stop();
  calls.stop();
  EXPECT_TRUE(answers.empty()) << "answered inline";
  io->run();
  std::sort(answers.begin(), answers.end());
  EXPECT_EQ(answers, (std::vector<std::string>{"first cut", "second cut"}));
}

TEST_F(CallsOutTest, ACallMadeOnceStoppedIsAnsweredAsCut) {
  calls.stop();
  const auto store = ask("cut");
  EXPECT_TRUE(answers.empty()) << "answered inline";
  io->run();
  store("late");
  EXPECT_EQ(answers, std::vector<std::string>{"cut"});
}

TEST_F(CallsOutTest, TheStoreIsNotReachedOnceStopped) {
  int reached = 0;
  const auto make = [&] {
    calls.call<std::string>(
        io->get_executor(), [this](std::string answer) { answers.push_back(std::move(answer)); }, "cut",
        [&](std::function<void(std::string)> store) {
          ++reached;
          store("answered");
        });
  };
  make();
  io->run();
  EXPECT_EQ(answers, std::vector<std::string>{"answered"});
  calls.stop();
  make();
  EXPECT_EQ(answers.size(), 1u) << "answered inline";
  io->restart();
  io->run();
  EXPECT_EQ(answers, (std::vector<std::string>{"answered", "cut"}));
  EXPECT_EQ(reached, 1);
}

TEST_F(CallsOutTest, AnAnswerAfterTheCutReachesNothingThatHasGone) {
  auto service = std::make_shared<std::string>("the service");
  const std::weak_ptr<std::string> held = service;
  std::optional<std::string> answer;
  std::optional<CallsOut> component(std::in_place);
  const auto store =
      component->out<std::string>(io->get_executor(), [&answer, service = std::move(service)](std::string got) { answer = *service + ": " + got; }, "cut");
  component->stop();
  io->run();
  EXPECT_EQ(answer, "the service: cut");
  EXPECT_TRUE(held.expired()) << "the store's copy still holds what asked";
  component.reset();
  io.reset();
  store("late");
  EXPECT_EQ(answer, "the service: cut");
}

}  // namespace
}  // namespace ilmarinen::limit
