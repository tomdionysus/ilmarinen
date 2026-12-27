//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The walk that indexes keys, tokens and repositories by whose they are
// (directory/index_walk.h): every page of each, in order; a page that fails tried again from where it was,
// after a wait that doubles to its most; done only at the end; nothing begun
// once stopped, and a stop that is a barrier: what the walk was given may be
// destroyed after it.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "dannan/test/fixtures/recording_sink.h"
#include "ilmarinen/directory/index_walk.h"
#include "ilmarinen/test/fixtures/held.h"

namespace ilmarinen::directory {
namespace {

using std::chrono::milliseconds;

Indexed more(std::string next) { return {true, 1, false, std::move(next), {}}; }
Indexed end() { return {true, 0, true, std::nullopt, {}}; }
Indexed failed() { return {false, 0, false, std::nullopt, "no head"}; }

class IndexWalkTest : public ::testing::Test {
 protected:
  using Asked = std::pair<Owned, std::optional<std::string>>;

  std::shared_ptr<IndexWalk> make(IndexWalkOptions options = {milliseconds(10), milliseconds(40)}) {
    return std::make_shared<IndexWalk>(
        [this](Owned what, std::optional<std::string> after, boost::asio::any_io_executor, std::function<void(Indexed)> done) {
          asked.emplace_back(what, std::move(after));
          on_page();
          if (answers.empty()) {
            held = std::move(done);
            return;
          }
          auto answer = std::move(answers.front());
          answers.pop_front();
          done(std::move(answer));
        },
        [this](milliseconds delay, std::function<void()> fn) {
          waits.push_back(delay);
          on_wait();
          timer = std::move(fn);
        },
        io.get_executor(), dannan::status::ScopedLogger(sink, "index"), options);
  }

  void run() {
    io.restart();
    io.poll();
  }

  // The timer comes due.
  void due() {
    ASSERT_TRUE(timer);
    std::exchange(timer, nullptr)();
    run();
  }

  const std::shared_ptr<dannan::test::RecordingSink> sink = std::make_shared<dannan::test::RecordingSink>();
  boost::asio::io_context io;
  std::deque<Indexed> answers;
  std::vector<Asked> asked;
  std::vector<milliseconds> waits;
  std::function<void()> timer;
  std::function<void(Indexed)> held;
  std::function<void()> on_page = [] {};
  std::function<void()> on_wait = [] {};
};

TEST_F(IndexWalkTest, EveryPageOfKeysThenOfTokensThenOfRepositoriesIsWalked) {
  answers = {more("b"), more("d"), end(), more("c"), end()};
  const auto walk = make();
  walk->start();
  EXPECT_TRUE(asked.empty());
  run();
  EXPECT_EQ(asked, (std::vector<Asked>{{Owned::ssh_key, std::nullopt},
                                       {Owned::ssh_key, "b"},
                                       {Owned::ssh_key, "d"},
                                       {Owned::token, std::nullopt},
                                       {Owned::token, "c"},
                                       {Owned::repo, std::nullopt}}));
  EXPECT_FALSE(walk->done());
  held(end());
  EXPECT_TRUE(walk->done());
  EXPECT_TRUE(waits.empty());
}

TEST_F(IndexWalkTest, APageThatFailsIsTriedAgainFromWhereItWas) {
  answers = {more("b"), failed(), failed(), failed(), failed(), end(), failed(), end(), end()};
  const auto walk = make();
  walk->start();
  run();
  for (int i = 0; i < 4; ++i) {
    EXPECT_FALSE(walk->done());
    due();
  }
  ASSERT_EQ(asked.size(), 7u);
  EXPECT_EQ(asked.back(), (Asked{Owned::token, std::nullopt}));
  for (size_t i = 1; i < 6; ++i) EXPECT_EQ(asked[i], (Asked{Owned::ssh_key, "b"})) << i;
  due();
  ASSERT_EQ(asked.size(), 9u);
  EXPECT_EQ(asked.back(), (Asked{Owned::repo, std::nullopt}));
  EXPECT_TRUE(walk->done());
  // Doubling to the most, and from the first again after a page that passed.
  EXPECT_EQ(waits, (std::vector<milliseconds>{milliseconds(10), milliseconds(20), milliseconds(40), milliseconds(40), milliseconds(10)}));
}

TEST_F(IndexWalkTest, APageWithNoWayOnIsAFailure) {
  answers = {more("b"), more("b"), {true, 0, false, std::nullopt, {}}, end(), end(), end()};
  const auto walk = make();
  walk->start();
  run();
  ASSERT_EQ(waits.size(), 1u);
  due();
  ASSERT_EQ(waits.size(), 2u);
  EXPECT_FALSE(walk->done());
  due();
  EXPECT_TRUE(walk->done());
}

TEST_F(IndexWalkTest, NothingIsBegunOnceStopped) {
  const auto walk = make();
  walk->start();
  run();
  ASSERT_EQ(asked.size(), 1u);
  walk->stop();
  held(more("b"));
  run();
  EXPECT_EQ(asked.size(), 1u);
  EXPECT_FALSE(walk->done());

  // Stopped while it waits to try again.
  answers = {failed()};
  const auto waiting = make();
  waiting->start();
  run();
  ASSERT_EQ(asked.size(), 2u);
  waiting->stop();
  due();
  EXPECT_EQ(asked.size(), 2u);
}

TEST_F(IndexWalkTest, StopWaitsForAPageBeingAsked) {
  const auto walk = make();
  ilmarinen::testing::Held seam([&] { return walk->stop_waits(); });
  on_page = [&] { seam.hold(); };
  walk->start();
  EXPECT_TRUE(seam.stop_is_a_barrier(io, [&] { walk->stop(); }));
}

TEST_F(IndexWalkTest, StopWaitsForAPagesAnswer) {
  const auto walk = make();
  walk->start();
  run();
  ASSERT_TRUE(held);
  ilmarinen::testing::Held seam([&] { return walk->stop_waits(); });
  on_wait = [&] { seam.hold(); };
  EXPECT_TRUE(seam.stop_is_a_barrier([&] { held(failed()); }, [&] { walk->stop(); }));
}

TEST_F(IndexWalkTest, WaitsOutOfOrderAreRefused) {
  EXPECT_THROW(make({milliseconds(0), milliseconds(10)}), std::invalid_argument);
  EXPECT_THROW(make({milliseconds(10), milliseconds(9)}), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::directory
