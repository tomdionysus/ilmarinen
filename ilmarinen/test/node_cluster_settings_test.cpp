//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A node's view of the cluster-wide settings
// (TODO/2027-01-01-cluster-settings.md, "The snapshot" and its reds):
// - before the first finished read, current() is the defaults, and the node
//   is not ready (red 7): a read that could not happen is told and tried
//   again, and only a finished read makes it ready, once;
// - a change of the directory's head reads again and the new values replace
//   the snapshot whole (red 2, on one node: the head moves, no time passes);
// - a read refused, as one finding a record of another version is, keeps
//   the last good snapshot and is told, naming the read's why (red 6);
// - stopped during a read or while a retry waits, nothing more is told and
//   the snapshot stays (red 9).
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
#include "ilmarinen/node/cluster_settings.h"

namespace ilmarinen::node {
namespace {

using std::chrono::milliseconds;
using Set = ClusterSettings::Set;

constexpr milliseconds deadline{10000};

// One space's heads, by hand: watches are placed and nothing moves unless a case moves it.
class QuietHeads final : public GateHeads {
 public:
  explicit QuietHeads(boost::asio::io_context& io) : _io(io) {}

  void move() {
    boost::asio::post(_io, [notice = _moved] { notice(dagda::heads::HeadMoved{}); });
  }
  size_t unwatched() const { return _unwatched; }

  dagda::HeadWatch watch(const dagda::heads::SpaceId&, boost::asio::any_io_executor, std::function<void(dagda::heads::HeadMoved)> notice) override {
    _moved = std::move(notice);
    return {true, 1, ""};
  }
  void unwatch(const dagda::heads::SpaceId&, uint64_t) override { ++_unwatched; }
  dagda::CaughtUpWatch watch_caught_up(const dagda::heads::SpaceId&, boost::asio::any_io_executor, std::function<void(dagda::CaughtUp)>) override {
    return {true, 2, ""};
  }
  void unwatch_caught_up(const dagda::heads::SpaceId&, uint64_t) override { ++_unwatched; }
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
  size_t _unwatched = 0;
};

class ClusterSettingsTest : public ::testing::Test {
 protected:
  // The reads answer in turn from `answers`, a failed read where one is
  // none; past its end, its last. A read is held, not answered, while
  // `hold` is set, in `held`.
  void start() {
    settings = std::make_shared<ClusterSettings>();
    settings->start(
        heads, dagda::heads::SpaceId{},
        [this](milliseconds, boost::asio::any_io_executor, std::function<void(directory::Found<Set>)> done) {
          const auto& answer = answers[std::min(reads++, answers.size() - 1)];
          directory::Found<Set> got;
          if (answer) {
            got.finished = true;
            got.value = *answer;
          } else {
            got.why = "the register settings/https.idle_ms is not a record of its kind: directory record: a version other than 1";
          }
          if (hold) {
            held = [this, done = std::move(done), got] { boost::asio::post(io, [done, got] { done(got); }); };
            return;
          }
          boost::asio::post(io, [done = std::move(done), got] { done(got); });
        },
        time, deadline,
        [this](milliseconds delay, std::function<void()> fn) {
          delays.push_back(delay);
          timers.push_back(std::move(fn));
        },
        DirectoryWatch::Retry{milliseconds(1000), milliseconds(60000)}, io.get_executor(), [this](std::string why) { said.push_back(std::move(why)); },
        [this] { ++ready; });
  }

  void run() {
    io.restart();
    io.run();
  }

  void fire() {
    for (auto& timer : std::exchange(timers, {})) timer();
    run();
  }

  boost::asio::io_context io;
  dannan::test::SteppedTime time;
  QuietHeads heads{io};
  std::vector<std::optional<Set>> answers;
  size_t reads = 0;
  bool hold = false;
  std::function<void()> held;
  std::vector<milliseconds> delays;
  std::vector<std::function<void()>> timers;
  std::vector<std::string> said;
  size_t ready = 0;
  std::shared_ptr<ClusterSettings> settings;
};

TEST_F(ClusterSettingsTest, TheDefaultsHoldAndTheNodeIsNotReadyUntilAReadFinishes) {
  answers = {std::nullopt, Set{{"ls_refs.max_prefixes", uint64_t{3}}}};
  start();
  EXPECT_EQ(*settings->current(), directory::ClusterValues{});
  run();
  EXPECT_EQ(ready, 0u) << "ready before any read finished";
  EXPECT_EQ(*settings->current(), directory::ClusterValues{});
  ASSERT_EQ(delays, std::vector<milliseconds>{milliseconds(1000)}) << "a failed read was not tried again";
  ASSERT_EQ(said.size(), 1u);
  EXPECT_NE(said.back().find("settings/https.idle_ms"), std::string::npos) << said.back();
  EXPECT_NE(said.back().find("attempt 1"), std::string::npos) << said.back();
  fire();
  EXPECT_EQ(ready, 1u);
  EXPECT_EQ(settings->current()->ls_refs_max_prefixes, 3u);
  EXPECT_TRUE(timers.empty()) << "a finished read asked a retry";
  settings->stop();
}

TEST_F(ClusterSettingsTest, AChangeOfTheHeadReadsAgainAndReplacesTheSnapshotWhole) {
  answers = {Set{{"ls_refs.max_prefixes", uint64_t{3}}, {"https.idle_ms", uint64_t{5000}}}, Set{{"https.idle_ms", uint64_t{7000}}}};
  start();
  run();
  ASSERT_EQ(ready, 1u);
  const auto first = settings->current();
  EXPECT_EQ(first->ls_refs_max_prefixes, 3u);
  EXPECT_EQ(first->idle, milliseconds(5000));
  heads.move();
  run();
  EXPECT_EQ(reads, 2u);
  const auto second = settings->current();
  EXPECT_EQ(second->idle, milliseconds(7000));
  EXPECT_EQ(second->ls_refs_max_prefixes, directory::ClusterValues{}.ls_refs_max_prefixes) << "a setting cleared kept its old value";
  // The snapshot a reader already held is not changed under it.
  EXPECT_EQ(first->idle, milliseconds(5000));
  EXPECT_EQ(ready, 1u) << "ready told twice";
  settings->stop();
}

TEST_F(ClusterSettingsTest, ARefusedReadKeepsTheLastGoodSnapshotAndIsTold) {
  answers = {Set{{"https.public_url", std::string("https://git.example.org")}}, std::nullopt};
  start();
  run();
  ASSERT_EQ(settings->current()->public_url, "https://git.example.org");
  heads.move();
  run();
  EXPECT_EQ(settings->current()->public_url, "https://git.example.org") << "a refused read dropped the last good snapshot";
  ASSERT_FALSE(said.empty());
  EXPECT_NE(said.back().find("a version other than 1"), std::string::npos) << said.back();
  EXPECT_EQ(delays, std::vector<milliseconds>{milliseconds(1000)});
  settings->stop();
}

TEST_F(ClusterSettingsTest, StoppedDuringAReadNothingMoreIsToldAndTheSnapshotStays) {
  answers = {Set{{"ls_refs.max_prefixes", uint64_t{3}}}};
  hold = true;
  start();
  run();
  ASSERT_TRUE(held) << "no read began";
  settings->stop();
  EXPECT_EQ(heads.unwatched(), 2u) << "stop left a watch placed";
  held();
  run();
  EXPECT_EQ(ready, 0u) << "told after stop";
  EXPECT_EQ(*settings->current(), directory::ClusterValues{});
}

TEST_F(ClusterSettingsTest, StoppedWhileARetryWaitsTheTimerReadsNothing) {
  answers = {std::nullopt};
  start();
  run();
  ASSERT_EQ(timers.size(), 1u);
  const size_t before = said.size();
  settings->stop();
  fire();
  EXPECT_EQ(reads, 1u) << "a retry read after stop";
  EXPECT_EQ(said.size(), before);
}

}  // namespace
}  // namespace ilmarinen::node
