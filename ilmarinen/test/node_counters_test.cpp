//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The node's counters line (node/counters.h), asked for by Dannan to tell its
// silent closes apart: the retained-memory ledger's figures and the client's
// dial and session counts, with Dannan 0.14's paused readers (the holders
// waiting on a release, and such waits begun), written once a period, the
// first a period after start, none after stop; and the requests that ended
// on a fault (http/git_service.h), so damage is visible to an operator.

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/node/counters.h"

namespace ilmarinen::node {
namespace {

using namespace std::chrono_literals;

struct Scheduled {
  std::chrono::milliseconds delay;
  std::function<void()> fn;
};

struct Rig {
  std::vector<Scheduled> scheduled;
  std::vector<std::string> written;
  dannan::sched::RetainedMemoryStats memory;
  std::optional<dannan::net::ClientStats> client;
  uint64_t faults = 0;
  uint64_t damage = 0;
  StoresFill stores;
  std::vector<StoresFill> seen;

  CountersLog::Sources sources() {
    return {[this] { return memory; }, [this] { return client; }, [this] { return faults; }, [this] { return damage; }, [this] { return stores; }};
  }
  CountersLog::After after() {
    return [this](std::chrono::milliseconds delay, std::function<void()> fn) { scheduled.push_back({delay, std::move(fn)}); };
  }
  CountersLog::Write write() {
    return [this](std::string line) { written.push_back(std::move(line)); };
  }
  CountersLog::Seen saw() {
    return [this](const StoresFill& fill) { seen.push_back(fill); };
  }
  // Runs the one pending call, as the node's timer would.
  void fire() {
    ASSERT_EQ(scheduled.size(), 1u);
    auto next = std::move(scheduled.front());
    scheduled.clear();
    next.fn();
  }
};

TEST(NodeCounters, LineNamesEveryFigureDannanAskedFor) {
  dannan::sched::RetainedMemoryStats memory;
  memory.capacity_bytes = 1000;
  memory.used_bytes = 10;
  memory.peak_used_bytes = 900;
  memory.reclaimable_bytes = 7;
  memory.shed_requests = 3;
  memory.cancelled_waits = 2;
  memory.waits = {1, 4, 5, 6};
  memory.release_waiters = 2;
  memory.release_waits = 9;
  dannan::net::ClientStats client;
  client.dials = 16;
  client.connections_created = 15;
  client.canonical_connections = 4;
  client.retired = 12;
  client.dial_failures = 1;
  const auto line = counters_line(memory, client, 2, 5, {{31, 40}, {52, 60}});
  for (const char* part : {"faults=2", "damage=5", "control used=31 limit=40", "data used=52 limit=60", "used=10", "peak=900", "capacity=1000", "reclaimable=7",
                           "shed=3", "cancelled=2", "waits=1/4/5/6", "release_waiters=2", "release_waits=9", "dials=16", "connections_created=15",
                           "canonical=4", "retired=12", "dial_failures=1"})
    EXPECT_NE(line.find(part), std::string::npos) << part << " in " << line;
}

TEST(NodeCounters, LineSaysWhenTheNodeHasNoClient) {
  const auto line = counters_line({}, std::nullopt, 0, 0, {});
  EXPECT_NE(line.find("client none"), std::string::npos) << line;
  EXPECT_NE(line.find("faults=0"), std::string::npos) << line;
  EXPECT_NE(line.find("damage=0"), std::string::npos) << line;
}

TEST(NodeCounters, LineSaysWhichOfAStoresFiguresAreNotKnown) {
  const auto line = counters_line({}, std::nullopt, 0, 0, {{std::nullopt, 40}, {}});
  EXPECT_NE(line.find("control used=unknown limit=40"), std::string::npos) << line;
  EXPECT_NE(line.find("data used=unknown limit=unknown"), std::string::npos) << line;
}

TEST(NodeCounters, TheStoresFiguresWrittenAreTheOnesLookedAt) {
  Rig rig;
  rig.stores = {{3, 4}, {5, 6}};
  CountersLog log(rig.after(), 60s, rig.sources(), rig.write(), rig.saw());
  log.start();
  EXPECT_TRUE(rig.seen.empty());
  rig.fire();
  ASSERT_EQ(rig.seen.size(), 1u);
  EXPECT_EQ(rig.seen.front().control.used, 3u);
  EXPECT_EQ(rig.seen.front().data.limit, 6u);
  EXPECT_NE(rig.written.back().find("control used=3 limit=4"), std::string::npos) << rig.written.back();
}

TEST(NodeCounters, WritesOncePerPeriodFromAPeriodAfterStart) {
  Rig rig;
  CountersLog log(rig.after(), 60s, rig.sources(), rig.write(), rig.saw());
  log.start();
  ASSERT_EQ(rig.scheduled.size(), 1u);
  EXPECT_EQ(rig.scheduled.front().delay, 60s);
  EXPECT_TRUE(rig.written.empty());

  rig.client = dannan::net::ClientStats{};
  rig.client->retired = 5;
  rig.faults = 3;
  rig.damage = 4;
  rig.fire();
  ASSERT_EQ(rig.written.size(), 1u);
  EXPECT_NE(rig.written.back().find("retired=5"), std::string::npos);
  EXPECT_NE(rig.written.back().find("faults=3"), std::string::npos);
  EXPECT_NE(rig.written.back().find("damage=4"), std::string::npos);
  ASSERT_EQ(rig.scheduled.size(), 1u);
  EXPECT_EQ(rig.scheduled.front().delay, 60s);

  rig.client->retired = 9;
  rig.fire();
  ASSERT_EQ(rig.written.size(), 2u);
  EXPECT_NE(rig.written.back().find("retired=9"), std::string::npos);
}

TEST(NodeCounters, StopEndsTheLines) {
  Rig rig;
  CountersLog log(rig.after(), 60s, rig.sources(), rig.write(), rig.saw());
  log.start();
  log.stop();
  rig.fire();
  EXPECT_TRUE(rig.written.empty());
  EXPECT_TRUE(rig.scheduled.empty());
}

TEST(NodeCounters, APendingCallOutlivesTheLogHarmlessly) {
  Rig rig;
  {
    CountersLog log(rig.after(), 60s, rig.sources(), rig.write(), rig.saw());
    log.start();
  }
  rig.fire();
  EXPECT_TRUE(rig.written.empty());
  EXPECT_TRUE(rig.scheduled.empty());
}

TEST(NodeCounters, RefusesAPeriodOfZero) {
  Rig rig;
  EXPECT_THROW(CountersLog(rig.after(), 0ms, rig.sources(), rig.write(), rig.saw()), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::node
