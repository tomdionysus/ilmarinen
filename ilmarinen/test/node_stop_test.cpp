//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The order in which a node's waits stop (the gate into service,
// node/caught_up_gate.h, and the wait for the shard count,
// node/await_shards.h), each interleaving forced by a seam and none by time:
// - Dagda's unwatch waits for a notice in flight on another thread, so no
//   watch is withdrawn while a lock the notice takes is held: not by stop(),
//   nor by the completion that ends the wait.
// - stop() is a barrier: it does not return while a notice, a timer or a
//   completion is still running, so what they call may be destroyed after it.
// - What fires after that, the wait dropped and its port destroyed, calls
//   nothing.
// - A wait that ends while start() is still placing its watches leaves none
//   placed.
// - The shard spaces' opening (node/shard_opening.h) gives its answer to
//   nothing the stop has reset or is resetting.

#include <gtest/gtest.h>

#include <atomic>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "ilmarinen/node/await_shards.h"
#include "ilmarinen/node/caught_up_gate.h"
#include "ilmarinen/node/shard_opening.h"
#include "ilmarinen/node/stop_barrier.h"

namespace ilmarinen::node {
namespace {

constexpr std::chrono::milliseconds deadline{10000};
constexpr std::chrono::milliseconds backoff_most{20};
// How long a withdrawal that can never end is given before it is called one.
constexpr std::chrono::seconds stuck{5};

dagda::CaughtUp caught_up_answer() {
  dagda::CaughtUp answer;
  answer.finished = true;
  answer.caught_up = true;
  answer.peers_compared = 2;
  return answer;
}

// One space's heads, by hand. With `fenced`, a withdrawal finds the watch's
// notice just begun on another thread and waits for it, as Dagda's does.
class FencedHeads final : public GateHeads {
 public:
  explicit FencedHeads(boost::asio::io_context& io) : _io(io) {}

  bool fenced = false;
  bool reads_finish = true;
  // Keeps each read's completion in `held` instead of posting it.
  bool hold_reads = false;
  std::vector<std::function<void()>> held;
  std::function<void()> on_read = [] {};
  std::function<void()> on_query = [] {};
  // Called as the last watch is placed, before its token is given.
  std::function<void()> on_watched = [] {};
  dagda::CaughtUp fresh = caught_up_answer();

  std::atomic<int> watching{0};
  std::atomic<bool> deadlocked{false};

  void notify() {
    boost::asio::post(_io, [notice = _caught_up] { notice(caught_up_answer()); });
  }

  dagda::HeadWatch watch(const dagda::heads::SpaceId&, boost::asio::any_io_executor, std::function<void(dagda::heads::HeadMoved)> notice) override {
    _moved = std::move(notice);
    ++watching;
    return {true, 1, ""};
  }
  void unwatch(const dagda::heads::SpaceId&, uint64_t) override {
    --watching;
    fence([notice = _moved] { notice(dagda::heads::HeadMoved{}); });
  }
  dagda::CaughtUpWatch watch_caught_up(const dagda::heads::SpaceId&, boost::asio::any_io_executor, std::function<void(dagda::CaughtUp)> notice) override {
    _caught_up = std::move(notice);
    ++watching;
    on_watched();
    return {true, 2, ""};
  }
  void unwatch_caught_up(const dagda::heads::SpaceId&, uint64_t) override {
    --watching;
    fence([notice = _caught_up] { notice(caught_up_answer()); });
  }
  void caught_up(const dagda::heads::SpaceId&, dagda::heads::Freshness, std::chrono::milliseconds, boost::asio::any_io_executor,
                 std::function<void(dagda::CaughtUp)> done) override {
    on_query();
    boost::asio::post(_io, [done = std::move(done), answer = fresh] { done(answer); });
  }
  void read(const dagda::heads::SpaceId&, dagda::HeadRead, std::chrono::milliseconds, boost::asio::any_io_executor,
            std::function<void(dagda::HeadReadEvidence)> done) override {
    on_read();
    dagda::HeadReadEvidence got;
    got.finished = reads_finish;
    if (!got.finished) got.why = "the deadline passed";
    auto completion = [done = std::move(done), got] { done(got); };
    if (hold_reads)
      held.push_back(std::move(completion));
    else
      boost::asio::post(_io, std::move(completion));
  }

 private:
  void fence(std::function<void()> notice) {
    if (!fenced || deadlocked) return;
    auto running = std::async(std::launch::async, std::move(notice));
    if (running.wait_for(stuck) != std::future_status::ready) deadlocked = true;
    // Joined with the fake, once whoever withdrew has let its lock go.
    _notices.push_back(std::move(running));
  }

  boost::asio::io_context& _io;
  std::function<void(dagda::heads::HeadMoved)> _moved;
  std::function<void(dagda::CaughtUp)> _caught_up;
  std::vector<std::future<void>> _notices;
};

// Holds the first body to reach it until stop() has returned, which is the
// fault, or is seen waiting for that body.
class Held {
 public:
  explicit Held(std::function<bool()> stop_waits) : _stop_waits(std::move(stop_waits)) {}

  void hold() {
    if (_entered.exchange(true)) return;
    _entered.notify_all();
    while (!_stopped && !_stop_waits()) std::this_thread::yield();
    _outlived = _stopped.load();
  }

  // Runs `io` on another thread until a body is held, then `stop` on this one.
  ::testing::AssertionResult stop_is_a_barrier(boost::asio::io_context& io, const std::function<void()>& stop) {
    std::atomic<bool> missed{false};
    io.restart();
    std::thread runner([&] {
      io.run();
      if (_entered.exchange(true)) return;
      missed = true;
      _entered.notify_all();
    });
    _entered.wait(false);
    stop();
    _stopped = true;
    runner.join();
    if (missed) return ::testing::AssertionFailure() << "no body reached the seam";
    if (_outlived) return ::testing::AssertionFailure() << "stop() returned while a body still ran";
    return ::testing::AssertionSuccess();
  }

 private:
  const std::function<bool()> _stop_waits;
  std::atomic<bool> _entered{false};
  std::atomic<bool> _stopped{false};
  std::atomic<bool> _outlived{false};
};

class StopTest : public ::testing::Test {
 protected:
  void run() {
    io.restart();
    io.run();
  }

  boost::asio::io_context io;
  std::unique_ptr<FencedHeads> heads = std::make_unique<FencedHeads>(io);
  std::atomic<size_t> told{0};
  std::function<void(const std::string&)> on_told = [](const std::string&) {};

  // A seam in what the wait tells: the body that says `text` is held.
  std::function<void(const std::string&)> held_at(Held& held, std::string text) {
    return [&held, text = std::move(text)](const std::string& said) {
      if (said.find(text) != std::string::npos) held.hold();
    };
  }
};

class GateStopTest : public StopTest {
 protected:
  void start() {
    gate = CaughtUpGate::start(
        *heads, {dagda::heads::SpaceId{}}, {"shard"}, deadline,
        [this](std::chrono::milliseconds delay, std::function<void()> fn) { (delay == deadline ? reports : asks).push_back(std::move(fn)); },
        [this] {
          ++now_calls;
          return dannan::contract::TimePoint(std::chrono::milliseconds(1000));
        },
        deadline, backoff_most, io.get_executor(), [this](std::string why) { say(why); }, [this](CaughtUpGate::Level, std::string what) { say(what); },
        [this] { say("ready"); });
  }
  void say(const std::string& what) {
    ++told;
    if (what == "ready") ready = true;
    on_told(what);
  }
  static void fire(std::vector<std::function<void()>>& timers) {
    for (auto& timer : std::exchange(timers, {})) timer();
  }
  bool gate_waits() const { return gate->stop_waits(); }

  std::vector<std::function<void()>> reports;
  std::vector<std::function<void()>> asks;
  std::atomic<size_t> now_calls{0};
  std::atomic<bool> ready{false};
  std::shared_ptr<CaughtUpGate> gate;
};

TEST_F(GateStopTest, StoppingWithANoticeInFlightOnAnotherThreadEnds) {
  start();
  heads->fenced = true;
  gate->stop();
  EXPECT_FALSE(heads->deadlocked) << "the watch was withdrawn holding a lock its notice waits for";
  EXPECT_EQ(heads->watching, 0);
}

TEST_F(GateStopTest, ComingReadyWithANoticeInFlightOnAnotherThreadEnds) {
  start();
  heads->fenced = true;
  heads->notify();
  run();
  EXPECT_TRUE(ready);
  EXPECT_FALSE(heads->deadlocked) << "the watch was withdrawn holding a lock its notice waits for";
  EXPECT_EQ(heads->watching, 0);
  gate->stop();
}

TEST_F(GateStopTest, StopWaitsForANoticeAskingTheStore) {
  start();
  Held held([this] { return gate_waits(); });
  heads->on_read = [&] { held.hold(); };
  heads->notify();
  EXPECT_TRUE(held.stop_is_a_barrier(io, [this] { gate->stop(); }));
}

TEST_F(GateStopTest, StopWaitsForAReadsCompletionPastItsCheck) {
  heads->reads_finish = false;
  start();
  Held held([this] { return gate_waits(); });
  on_told = held_at(held, "converged read");
  heads->notify();
  EXPECT_TRUE(held.stop_is_a_barrier(io, [this] { gate->stop(); }));
}

TEST_F(GateStopTest, StopWaitsForATimersFreshAsk) {
  heads->reads_finish = false;
  start();
  heads->notify();
  run();
  ASSERT_EQ(asks.size(), 1u);
  Held held([this] { return gate_waits(); });
  heads->on_query = [&] { held.hold(); };
  fire(asks);
  EXPECT_TRUE(held.stop_is_a_barrier(io, [this] { gate->stop(); }));
}

TEST_F(GateStopTest, StopWaitsForAFreshAsksAnswer) {
  heads->reads_finish = false;
  heads->fresh = dagda::CaughtUp{};
  start();
  heads->notify();
  run();
  ASSERT_EQ(asks.size(), 1u);
  Held held([this] { return gate_waits(); });
  on_told = held_at(held, "fresh query");
  fire(asks);
  EXPECT_TRUE(held.stop_is_a_barrier(io, [this] { gate->stop(); }));
}

TEST_F(GateStopTest, StopWaitsForTheReport) {
  start();
  Held held([this] { return gate_waits(); });
  on_told = held_at(held, "spaces short");
  fire(reports);
  EXPECT_TRUE(held.stop_is_a_barrier(io, [this] { gate->stop(); }));
}

TEST_F(GateStopTest, WhatFiresAfterStopWithTheGateDroppedAndItsPortDestroyedCallsNothing) {
  // An ask's timer armed, then a read whose completion the store still holds.
  heads->reads_finish = false;
  start();
  heads->notify();
  run();
  ASSERT_EQ(asks.size(), 1u);
  heads->hold_reads = true;
  heads->notify();
  run();
  ASSERT_EQ(heads->held.size(), 1u);
  ASSERT_EQ(reports.size(), 1u);

  gate->stop();
  gate.reset();
  auto completions = std::move(heads->held);
  heads.reset();
  now_calls = 0;
  told = 0;
  for (auto& completion : completions) completion();
  fire(asks);
  fire(reports);
  run();
  EXPECT_EQ(now_calls, 0u) << "the clock was asked after stop()";
  EXPECT_EQ(told, 0u);
  EXPECT_TRUE(asks.empty());
  EXPECT_TRUE(reports.empty()) << "a report was armed after stop()";
}

TEST_F(GateStopTest, AGateReadyWhileItsWatchesArePlacedLeavesNonePlaced) {
  heads->on_watched = [this] {
    heads->notify();
    run();
  };
  start();
  EXPECT_TRUE(ready);
  EXPECT_EQ(heads->watching, 0) << "a watch outlived the gate's need of it";
  gate->stop();
  EXPECT_EQ(heads->watching, 0);
}

class AwaitStopTest : public StopTest {
 protected:
  void start() {
    awaiting = AwaitShards::start(
        *heads, dagda::heads::SpaceId{},
        [this](std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(directory::Found<directory::Shards>)> done) {
          ++counts;
          directory::Found<directory::Shards> got;
          got.finished = true;
          if (counted) got.value = directory::Shards{4};
          boost::asio::post(io, [done = std::move(done), got] { done(got); });
        },
        deadline, io.get_executor(),
        [this](std::string why) {
          ++told;
          on_told(why);
        },
        [this](uint32_t) {
          ++told;
          found = true;
        });
  }

  bool counted = false;
  std::atomic<size_t> counts{0};
  std::atomic<bool> found{false};
  std::shared_ptr<AwaitShards> awaiting;
};

TEST_F(AwaitStopTest, StoppingWithANoticeInFlightOnAnotherThreadEnds) {
  start();
  run();
  heads->fenced = true;
  awaiting->stop();
  EXPECT_FALSE(heads->deadlocked) << "the watch was withdrawn holding a lock its notice waits for";
  EXPECT_EQ(heads->watching, 0);
}

TEST_F(AwaitStopTest, FindingTheCountWithANoticeInFlightOnAnotherThreadEnds) {
  counted = true;
  start();
  heads->fenced = true;
  run();
  EXPECT_TRUE(found);
  EXPECT_FALSE(heads->deadlocked) << "the watch was withdrawn holding a lock its notice waits for";
  EXPECT_EQ(heads->watching, 0);
  awaiting->stop();
}

TEST_F(AwaitStopTest, StopWaitsForANoticeAskingTheStore) {
  start();
  run();
  Held held([this] { return awaiting->stop_waits(); });
  heads->on_read = [&] { held.hold(); };
  heads->notify();
  EXPECT_TRUE(held.stop_is_a_barrier(io, [this] { awaiting->stop(); }));
}

TEST_F(AwaitStopTest, StopWaitsForACountsCompletionPastItsCheck) {
  start();
  Held held([this] { return awaiting->stop_waits(); });
  on_told = held_at(held, "not initialised");
  EXPECT_TRUE(held.stop_is_a_barrier(io, [this] { awaiting->stop(); }));
}

TEST_F(AwaitStopTest, WhatCompletesAfterStopWithTheWaitDroppedAndItsPortDestroyedCallsNothing) {
  start();
  run();
  heads->hold_reads = true;
  heads->notify();
  run();
  ASSERT_EQ(heads->held.size(), 1u);
  awaiting->stop();
  awaiting.reset();
  auto completions = std::move(heads->held);
  heads.reset();
  counts = 0;
  told = 0;
  for (auto& completion : completions) completion();
  run();
  EXPECT_EQ(counts, 0u) << "the directory was read after stop()";
  EXPECT_EQ(told, 0u);
}

TEST_F(AwaitStopTest, ACountFoundWhileTheWatchesArePlacedLeavesNonePlaced) {
  counted = true;
  heads->on_watched = [this] {
    heads->notify();
    run();
  };
  start();
  run();
  EXPECT_TRUE(found);
  EXPECT_EQ(heads->watching, 0) << "a watch outlived the wait's need of it";
  awaiting->stop();
}

class ShardOpeningTest : public StopTest {
 protected:
  ShardOpeningTest() {
    opening = std::make_shared<ShardOpening>([this](uint32_t, ShardOpening::Opened done) { opened.push_back(std::move(done)); },
                                             [this](uint32_t, std::shared_ptr<const repo::Repositories>, std::string) {
                                               ++answers;
                                               on_answer();
                                               if (reset) touched_reset = true;
                                             });
  }
  void stop() {
    // As the root does: the opening stopped, then what its answer reaches reset.
    opening->stop();
    reset = true;
  }

  std::vector<ShardOpening::Opened> opened;
  std::function<void()> on_answer = [] {};
  std::atomic<size_t> answers{0};
  std::atomic<bool> reset{false};
  std::atomic<bool> touched_reset{false};
  std::shared_ptr<ShardOpening> opening;
};

TEST_F(ShardOpeningTest, TheAnswerIsGiven) {
  opening->open(4);
  ASSERT_EQ(opened.size(), 1u);
  opened[0](nullptr, "why");
  EXPECT_EQ(answers, 1u);
  stop();
  EXPECT_TRUE(reset);
}

TEST_F(ShardOpeningTest, AnAnswerHeldAcrossTheStopTouchesNothingReset) {
  opening->open(4);
  ASSERT_EQ(opened.size(), 1u);
  stop();
  ASSERT_TRUE(reset);
  opened[0](nullptr, "the store stopped");
  EXPECT_EQ(answers, 0u);
  EXPECT_FALSE(touched_reset) << "the answer reached what the stop had reset";
}

TEST_F(ShardOpeningTest, NothingIsResetWhileTheAnswerIsBeingGiven) {
  opening->open(4);
  ASSERT_EQ(opened.size(), 1u);
  Held held([this] { return opening->stop_waits(); });
  on_answer = [&] { held.hold(); };
  boost::asio::post(io, [this] { opened[0](nullptr, "why"); });
  EXPECT_TRUE(held.stop_is_a_barrier(io, [this] { stop(); }));
  EXPECT_FALSE(touched_reset) << "reset while the answer was being given";
  EXPECT_TRUE(reset);
}

TEST_F(ShardOpeningTest, ACountFoundAfterTheStopOpensNothing) {
  stop();
  opening->open(4);
  EXPECT_TRUE(opened.empty());
}

TEST(StopBarrier, AClosedBarrierRunsNoBody) {
  StopBarrier barrier;
  size_t ran = 0;
  EXPECT_TRUE(barrier.run([&] { ++ran; }));
  barrier.close();
  EXPECT_FALSE(barrier.run([&] { ++ran; }));
  EXPECT_EQ(ran, 1u);
  barrier.wait();
  barrier.wait();
}

TEST(StopBarrier, WaitReturnsOnlyOnceABodyOnAnotherThreadHas) {
  StopBarrier barrier;
  std::atomic<bool> entered{false};
  std::atomic<bool> returned{false};
  std::atomic<bool> outlived{false};
  std::thread body([&] {
    barrier.run([&] {
      entered = true;
      entered.notify_all();
      while (!returned && !barrier.waiting()) std::this_thread::yield();
      outlived = returned.load();
    });
  });
  entered.wait(false);
  barrier.close();
  barrier.wait();
  returned = true;
  body.join();
  EXPECT_FALSE(outlived);
}

TEST(StopBarrier, ABodyMayStopItsOwnComponent) {
  StopBarrier barrier;
  bool returned = false;
  barrier.run([&] {
    barrier.close();
    barrier.wait();
    returned = true;
  });
  EXPECT_TRUE(returned);
  barrier.wait();
}

}  // namespace
}  // namespace ilmarinen::node
