//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// What makes a component's stop a barrier: once it returns, nothing the
// component was handed is called again, so whoever built those things may
// destroy them. Every body of the component that something else calls (a
// notice, a timer, a completion) goes through run(). close() refuses each
// body that has not begun; wait() returns once those that had begun have
// returned. Between the two a component withdraws its watches, holding no
// lock a body takes: the store's own withdrawal waits for a notice in flight.
//
// Contract. Thread-safe; its mutex is never held while a body runs. run() and
// close() wait on nothing. wait() waits for the bodies in flight on other
// threads, each bounded by its own contract (no body waits), and for none when
// called from inside a body: that body is the one stopping, and it returns
// after. close() comes before wait(); both may be called again.

#include <algorithm>
#include <condition_variable>
#include <thread>
#include <utility>
#include <vector>

#include "dannan/contract/thread_safety.h"

namespace ilmarinen::node {

class StopBarrier {
 public:
  // Runs `body` unless closed; whether it ran.
  template <class F>
  bool run(F&& body) DANNAN_EXCLUDES(_mutex) {
    {
      dannan::contract::Lock lock(_mutex);
      if (_closed) return false;
      _running.push_back(std::this_thread::get_id());
    }
    struct Leave {
      StopBarrier& barrier;
      ~Leave() { barrier.leave(); }
    } leave{*this};
    std::forward<F>(body)();
    return true;
  }

  void close() DANNAN_EXCLUDES(_mutex) {
    dannan::contract::Lock lock(_mutex);
    _closed = true;
  }

  void wait() DANNAN_EXCLUDES(_mutex) {
    dannan::contract::Lock lock(_mutex);
    if (std::find(_running.begin(), _running.end(), std::this_thread::get_id()) != _running.end()) return;
    ++_waiting;
    _left.wait(lock.native(), [&]() DANNAN_REQUIRES(_mutex) { return _running.empty(); });
    --_waiting;
  }

  // Whether a wait() is waiting for a body now.
  bool waiting() const DANNAN_EXCLUDES(_mutex) {
    dannan::contract::Lock lock(_mutex);
    return _waiting > 0;
  }

 private:
  void leave() DANNAN_EXCLUDES(_mutex) {
    // Notified under the mutex: a waiter let go may destroy the barrier.
    dannan::contract::Lock lock(_mutex);
    _running.erase(std::find(_running.begin(), _running.end(), std::this_thread::get_id()));
    if (_running.empty()) _left.notify_all();
  }

  mutable dannan::contract::Mutex _mutex;
  std::condition_variable _left;
  bool _closed DANNAN_GUARDED_BY(_mutex) = false;
  size_t _waiting DANNAN_GUARDED_BY(_mutex) = 0;
  // The thread of each body in flight.
  std::vector<std::thread::id> _running DANNAN_GUARDED_BY(_mutex);
};

}  // namespace ilmarinen::node
