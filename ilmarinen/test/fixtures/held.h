//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A seam that shows whether a component's stop() is a barrier
// (node/stop_barrier.h), with no time in it: a body of the component, run on
// the test's thread, is held where the test put the seam until stop(), called
// on another, has returned, which is the fault, or is seen waiting for that
// body. The bodies run on the test's thread because a simulated world is
// stepped by the thread that made it and no other (Dagda's sim_nodes.h).

#include <gtest/gtest.h>

#include <atomic>
#include <boost/asio/io_context.hpp>
#include <functional>
#include <thread>
#include <utility>

namespace ilmarinen::testing {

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

  // Runs `io` on this thread; `stop` on another, once a body is held.
  ::testing::AssertionResult stop_is_a_barrier(boost::asio::io_context& io, const std::function<void()>& stop) {
    io.restart();
    return stop_is_a_barrier([&io] { io.run(); }, stop);
  }
  // As above, where `run` runs what there is to run.
  ::testing::AssertionResult stop_is_a_barrier(const std::function<void()>& run, const std::function<void()>& stop) {
    std::atomic<bool> missed{false};
    std::thread stopper([&] {
      _entered.wait(false);
      stop();
      _stopped = true;
    });
    run();
    if (!_entered.exchange(true)) {
      missed = true;
      _entered.notify_all();
    }
    stopper.join();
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

}  // namespace ilmarinen::testing
