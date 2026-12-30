//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A node's wait for the shard count (design 4.2, node/await_shards.h) on a
// quiet cluster, where no notice ever comes (law 4, discipline 2):
// - a read of the count that does not finish is tried again by the wait
//   itself, after a back-off on the injected timer, so one failed read
//   never leaves the node waiting for ever;
// - the back-off starts at retry.first and doubles at each failure in a
//   row, never past retry.longest, and never parks;
// - what the wait tells while short names the attempt and when the next
//   one is;
// - a read that finishes and finds no count (the cluster not initialised)
//   is not a failure: it waits for init's notice and asks no retry;
// - stopped, a retry timer that fires after reads nothing.
// Quiet means: watches placed, no head ever moves unless a case moves it.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/node/await_shards.h"
#include "ilmarinen/node/caught_up_gate.h"

namespace ilmarinen::node {
namespace {

using std::chrono::milliseconds;

constexpr milliseconds deadline{10000};

// One space's heads, by hand: watches are placed and nothing ever moves.
class QuietHeads final : public GateHeads {
 public:
  explicit QuietHeads(boost::asio::io_context& io) : _io(io) {}

  // The directory's head moves, as init's write moves it.
  void move() {
    boost::asio::post(_io, [notice = _moved] { notice(dagda::heads::HeadMoved{}); });
  }

  dagda::HeadWatch watch(const dagda::heads::SpaceId&, boost::asio::any_io_executor, std::function<void(dagda::heads::HeadMoved)> notice) override {
    _moved = std::move(notice);
    return {true, 1, ""};
  }
  void unwatch(const dagda::heads::SpaceId&, uint64_t) override {}
  dagda::CaughtUpWatch watch_caught_up(const dagda::heads::SpaceId&, boost::asio::any_io_executor, std::function<void(dagda::CaughtUp)>) override {
    return {true, 2, ""};
  }
  void unwatch_caught_up(const dagda::heads::SpaceId&, uint64_t) override {}
  void caught_up(const dagda::heads::SpaceId&, dagda::heads::Freshness, milliseconds, boost::asio::any_io_executor,
                 std::function<void(dagda::CaughtUp)> done) override {
    boost::asio::post(_io, [done = std::move(done)] { done(dagda::CaughtUp{}); });
  }
  void read(const dagda::heads::SpaceId&, dagda::HeadRead, milliseconds, boost::asio::any_io_executor,
            std::function<void(dagda::HeadReadEvidence)> done) override {
    boost::asio::post(_io, [done = std::move(done)] { done(dagda::HeadReadEvidence{}); });
  }

 private:
  boost::asio::io_context& _io;
  std::function<void(dagda::heads::HeadMoved)> _moved;
};

class AwaitShardsTest : public ::testing::Test {
 protected:
  // The count's reads, in order, by `script`: f a read that could not
  // happen, n one that finds the cluster not initialised, c one that finds
  // the count; past its end, its last.
  void start(std::string script) {
    awaiting = AwaitShards::start(
        heads, dagda::heads::SpaceId{},
        [this, script](milliseconds, boost::asio::any_io_executor, std::function<void(directory::Found<directory::Shards>)> done) {
          const char outcome = script[std::min(reads++, script.size() - 1)];
          directory::Found<directory::Shards> got;
          if (outcome == 'f') {
            got.why = "the deadline passed";
          } else {
            got.finished = true;
            if (outcome == 'c') got.value = directory::Shards{4};
          }
          boost::asio::post(io, [done = std::move(done), got] { done(got); });
        },
        time, deadline,
        [this](milliseconds delay, std::function<void()> fn) {
          delays.push_back(delay);
          timers.push_back(std::move(fn));
        },
        retry, io.get_executor(), [this](std::string why) { said.push_back(std::move(why)); }, [this](uint32_t count) { found = count; });
  }

  void run() {
    io.restart();
    io.run();
  }

  // Fires the timers asked so far, as their time comes, and runs what they post.
  void fire() {
    for (auto& timer : std::exchange(timers, {})) timer();
    run();
  }

  boost::asio::io_context io;
  dannan::test::SteppedTime time;
  QuietHeads heads{io};
  AwaitShards::Retry retry{milliseconds(1000), milliseconds(60000)};
  size_t reads = 0;
  std::vector<milliseconds> delays;
  std::vector<std::function<void()>> timers;
  std::vector<std::string> said;
  std::optional<uint32_t> found;
  std::shared_ptr<AwaitShards> awaiting;
};

TEST_F(AwaitShardsTest, OneFailedReadOnAQuietClusterIsTriedAgainAndTheNodeFindsTheCount) {
  start("fc");
  run();
  ASSERT_FALSE(found);
  ASSERT_EQ(delays, std::vector<milliseconds>{milliseconds(1000)}) << "a failed read with no notice to come was not tried again";
  ASSERT_FALSE(said.empty());
  EXPECT_NE(said.back().find("attempt 1"), std::string::npos) << said.back();
  EXPECT_NE(said.back().find("next in 1000 ms"), std::string::npos) << said.back();
  fire();
  EXPECT_EQ(found, 4u);
  EXPECT_EQ(reads, 2u);
  EXPECT_TRUE(timers.empty()) << "a retry was asked after the count was found";
  awaiting->stop();
}

TEST_F(AwaitShardsTest, TheBackOffDoublesFromTheFirstToTheLongestAndNeverParks) {
  start("f");
  run();
  for (int i = 0; i < 9; ++i) {
    ASSERT_EQ(timers.size(), 1u) << "after " << delays.size() << " failures: one retry at a time, and never none";
    fire();
  }
  const std::vector<milliseconds> expected{milliseconds(1000),  milliseconds(2000),  milliseconds(4000),  milliseconds(8000),  milliseconds(16000),
                                           milliseconds(32000), milliseconds(60000), milliseconds(60000), milliseconds(60000), milliseconds(60000)};
  EXPECT_EQ(delays, expected);
  ASSERT_FALSE(said.empty());
  EXPECT_NE(said.back().find("attempt 10"), std::string::npos) << said.back();
  EXPECT_NE(said.back().find("next in 60000 ms"), std::string::npos) << said.back();
  EXPECT_FALSE(found);
  awaiting->stop();
}

TEST_F(AwaitShardsTest, AClusterNotInitialisedWaitsForInitsNoticeAndAsksNoRetry) {
  start("n");
  run();
  EXPECT_TRUE(delays.empty()) << "a finished read is not a failure";
  ASSERT_FALSE(said.empty());
  EXPECT_NE(said.back().find("not initialised"), std::string::npos) << said.back();
  awaiting->stop();
}

TEST_F(AwaitShardsTest, AFinishedReadStartsTheBackOffOver) {
  // Two failures, then not initialised: no retry, until a notice's read fails
  // again, which waits the first wait, not the third.
  start("ffnf");
  run();
  fire();
  fire();
  EXPECT_EQ(delays, (std::vector<milliseconds>{milliseconds(1000), milliseconds(2000)}));
  EXPECT_TRUE(timers.empty()) << "a finished read asked a retry";
  EXPECT_EQ(reads, 3u);
  heads.move();
  run();
  EXPECT_EQ(reads, 4u);
  EXPECT_EQ(delays, (std::vector<milliseconds>{milliseconds(1000), milliseconds(2000), milliseconds(1000)}));
  awaiting->stop();
}

TEST_F(AwaitShardsTest, ARetryThatFiresAfterStopReadsNothing) {
  start("fc");
  run();
  ASSERT_EQ(timers.size(), 1u);
  awaiting->stop();
  awaiting.reset();
  fire();
  EXPECT_EQ(reads, 1u);
  EXPECT_FALSE(found);
}

}  // namespace
}  // namespace ilmarinen::node
