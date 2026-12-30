//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A node's stop ends its services before the store they depend on
// (node/last_holder.h), each interleaving forced and none by time:
// - What is still held is named, however long the wait; once the last copy of
//   its token goes, on any thread, the wait ends.
// - The bound is the TimeSource's it was given, not the real clock's: a
//   wait ends when that time has passed, and the stepped clock here moves
//   only when a test moves it, so no wait below ends by real time.
// - The store is stopped after the services have gone.
// - A service that only the store's stop lets go of is waited for again after
//   it; one held even then is named, and the store has been stopped.

#include <gtest/gtest.h>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/node/last_holder.h"

namespace ilmarinen::node {
namespace {

using Names = std::vector<std::string>;

constexpr std::chrono::milliseconds at_once{0};
// Never passes: the stepped clock is not moved, so the end of what is held comes first.
constexpr std::chrono::milliseconds long_enough{30000};

// A stepped time that says when a wait has begun watching it: the one event a
// test moving the clock waits on, so the move cannot come before the watch.
class WatchedTime final : public dannan::contract::TimeSource {
 public:
  dannan::contract::TimePoint now() const noexcept override { return _stepped.now(); }
  std::chrono::milliseconds wake_within(std::chrono::milliseconds remaining) const noexcept override { return _stepped.wake_within(remaining); }
  uint64_t watch(std::function<void()> moved) const override {
    const auto id = _stepped.watch(std::move(moved));
    std::call_once(_told, [this] { _watched.set_value(); });
    return id;
  }
  void unwatch(uint64_t id) const noexcept override { _stepped.unwatch(id); }

  // Once the first watch is armed, moves the clock on.
  void advance_once_watched(dannan::contract::Clock::duration by) {
    _watched_future.wait();
    _stepped.advance(by);
  }

 private:
  dannan::test::SteppedTime _stepped;
  mutable std::once_flag _told;
  mutable std::promise<void> _watched;
  std::future<void> _watched_future = _watched.get_future();
};

// The time the waits are measured on, and the executor their bounds are
// posted to, run on a thread of its own as the daemon's io threads are while
// its stop waits.
class NodeLastHolder : public ::testing::Test {
 protected:
  ~NodeLastHolder() override {
    work.reset();
    runner.join();
  }

  WatchedTime time;
  boost::asio::io_context io;
  boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work = boost::asio::make_work_guard(io);
  std::thread runner{[this] { io.run(); }};
  LastHolder services{time};
};

TEST_F(NodeLastHolder, WhatIsStillHeldIsNamed) {
  EXPECT_EQ(services.wait(at_once, io.get_executor()), Names{});
  auto git = services.hold("git");
  auto api = services.hold("api");
  EXPECT_EQ(services.wait(at_once, io.get_executor()), (Names{"api", "git"}));
  api.reset();
  EXPECT_EQ(services.wait(at_once, io.get_executor()), Names{"git"});
  auto copy = git;
  git.reset();
  EXPECT_EQ(services.wait(at_once, io.get_executor()), Names{"git"});
  copy.reset();
  EXPECT_EQ(services.wait(at_once, io.get_executor()), Names{});
}

TEST_F(NodeLastHolder, AWaitEndsWhenAnotherThreadLetsGo) {
  auto git = services.hold("git");
  std::thread request([held = std::move(git)]() mutable { held.reset(); });
  EXPECT_EQ(services.wait(long_enough, io.get_executor()), Names{});
  request.join();
}

// The bound is the given time's: it ends when the stepped clock is moved
// past it, the clock moved only once the wait is watching it.
TEST_F(NodeLastHolder, AWaitEndsWhenItsBoundHasPassedOnTheTimeGiven) {
  const auto git = services.hold("git");
  std::thread mover([this] { time.advance_once_watched(long_enough); });
  EXPECT_EQ(services.wait(long_enough, io.get_executor()), Names{"git"});
  mover.join();
}

TEST_F(NodeLastHolder, ATokenMayOutliveWhatGaveIt) {
  std::shared_ptr<void> token;
  {
    LastHolder gone(time);
    token = gone.hold("git");
  }
  token.reset();
}

TEST_F(NodeLastHolder, TheStoreIsStoppedOnceTheServicesHaveGone) {
  auto git = services.hold("git");
  const std::weak_ptr<void> held = git;
  bool gone_first = false;
  std::thread request([token = std::move(git)]() mutable { token.reset(); });
  const auto left =
      end_services(services, long_enough, at_once, io.get_executor(), [&] { gone_first = held.expired(); }, [](const Names&) { ADD_FAILURE() << "told late"; });
  request.join();
  EXPECT_TRUE(gone_first);
  EXPECT_EQ(left, Names{});
}

TEST_F(NodeLastHolder, AServiceThatOnlyTheStoresStopLetsGoIsWaitedForAgain) {
  auto git = services.hold("git");
  Names late;
  const auto left = end_services(services, at_once, long_enough, io.get_executor(), [&] { git.reset(); }, [&](const Names& names) { late = names; });
  EXPECT_EQ(late, Names{"git"});
  EXPECT_EQ(left, Names{});
}

TEST_F(NodeLastHolder, AServiceHeldPastBothIsNamedAndTheStoreIsStopped) {
  const auto git = services.hold("git");
  int stops = 0;
  EXPECT_EQ(end_services(services, at_once, at_once, io.get_executor(), [&] { ++stops; }, [](const Names&) {}), Names{"git"});
  EXPECT_EQ(stops, 1);
}

}  // namespace
}  // namespace ilmarinen::node
