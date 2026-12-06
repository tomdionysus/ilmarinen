//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A stopping node's way out of service (node/service_drain.h; the restart 503,
// 2026-12-06): readiness falls before the listener stops accepting, and the
// listener closes only once the grace has passed on the injected clock, stepped
// here; the drain is done only once the requests in flight have ended.

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/node/service_drain.h"

namespace ilmarinen::node {
namespace {

using namespace std::chrono_literals;

// The node's timer on a stepped clock: a call is due at its time, and runs when
// a step reaches it.
struct Rig {
  dannan::test::SteppedTime time;
  std::vector<std::pair<dannan::contract::TimePoint, std::function<void()>>> due;
  std::vector<std::string> events;
  std::function<void()> stopped;

  ServiceDrain::After after() {
    return [this](std::chrono::milliseconds delay, std::function<void()> fn) { due.emplace_back(time.now() + delay, std::move(fn)); };
  }
  void step(std::chrono::milliseconds by) {
    time.advance(by);
    std::vector<std::function<void()>> run;
    for (auto at = due.begin(); at != due.end();) {
      if (at->first <= time.now()) {
        run.push_back(std::move(at->second));
        at = due.erase(at);
      } else {
        ++at;
      }
    }
    for (auto& fn : run) fn();
  }
  ServiceDrain drain(std::chrono::milliseconds grace) {
    return ServiceDrain(
        after(), grace, [this] { events.push_back("not ready"); },
        [this](std::function<void()> done) {
          events.push_back("listener closed");
          stopped = std::move(done);
        });
  }
};

TEST(NodeServiceDrain, ReadinessFallsFirstAndTheListenerClosesOnlyAfterTheGrace) {
  Rig rig;
  auto drain = rig.drain(15s);
  bool done = false;
  drain.drain([&] { done = true; });
  EXPECT_EQ(rig.events, std::vector<std::string>{"not ready"});

  rig.step(14999ms);
  EXPECT_EQ(rig.events, std::vector<std::string>{"not ready"}) << "the listener closed before the grace had passed";

  rig.step(1ms);
  EXPECT_EQ(rig.events, (std::vector<std::string>{"not ready", "listener closed"}));
  EXPECT_FALSE(done) << "done before the requests in flight ended";
  ASSERT_TRUE(rig.stopped);
  rig.stopped();
  EXPECT_TRUE(done);
}

TEST(NodeServiceDrain, NoGraceClosesTheListenerAtTheNextTickStillAfterReadinessFalls) {
  Rig rig;
  auto drain = rig.drain(0ms);
  drain.drain([] {});
  EXPECT_EQ(rig.events, std::vector<std::string>{"not ready"});
  rig.step(0ms);
  EXPECT_EQ(rig.events, (std::vector<std::string>{"not ready", "listener closed"}));
}

}  // namespace
}  // namespace ilmarinen::node
