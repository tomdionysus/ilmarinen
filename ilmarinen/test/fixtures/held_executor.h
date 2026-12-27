//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// An executor that runs nothing itself: what is posted to it waits, counted,
// until the test runs it, one at a time, on the test's own thread. A test
// gives it where the product takes a pool, to hold work that is queued and
// not yet run. Copies share one queue. Thread-safe.

#include <boost/asio/execution.hpp>
#include <boost/asio/execution_context.hpp>
#include <deque>
#include <functional>
#include <memory>
#include <utility>

#include "dannan/contract/thread_safety.h"

namespace ilmarinen::testing {

class HeldExecutor {
 public:
  explicit HeldExecutor(boost::asio::execution_context& context) : _queue(std::make_shared<Queue>(context)) {}

  size_t size() const {
    dannan::contract::Lock lock(_queue->mutex);
    return _queue->work.size();
  }
  // Runs the oldest, if there is one.
  bool run_one() const {
    std::function<void()> next;
    {
      dannan::contract::Lock lock(_queue->mutex);
      if (_queue->work.empty()) return false;
      next = std::move(_queue->work.front());
      _queue->work.pop_front();
    }
    next();
    return true;
  }

  // What Asio asks of an executor.
  boost::asio::execution_context& query(boost::asio::execution::context_t) const noexcept { return _queue->context; }
  static constexpr boost::asio::execution::blocking_t query(boost::asio::execution::blocking_t) noexcept { return boost::asio::execution::blocking.never; }
  template <class Function>
  void execute(Function function) const {
    auto held = std::make_shared<Function>(std::move(function));
    dannan::contract::Lock lock(_queue->mutex);
    _queue->work.push_back([held] { std::move (*held)(); });
  }
  friend bool operator==(const HeldExecutor& a, const HeldExecutor& b) noexcept { return a._queue == b._queue; }
  friend bool operator!=(const HeldExecutor& a, const HeldExecutor& b) noexcept { return !(a == b); }

 private:
  struct Queue {
    explicit Queue(boost::asio::execution_context& context_) : context(context_) {}
    boost::asio::execution_context& context;
    mutable dannan::contract::Mutex mutex;
    std::deque<std::function<void()>> work DANNAN_GUARDED_BY(mutex);
  };
  std::shared_ptr<Queue> _queue;
};

}  // namespace ilmarinen::testing
