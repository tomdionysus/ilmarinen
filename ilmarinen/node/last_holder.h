//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Whether what a node made is gone, told by the thing itself. A service is
// held by whoever made it and by every request still open on it, and a request
// ends on its own thread; so whoever made it may destroy what it stands on (a
// pool, the store) only once its last holder has let go. The service keeps the
// token hold() gives as its first member, which is destroyed after all others,
// and wait() returns once every token has gone.
//
// end_services() is a stop's use of it, in the reverse order of making: the
// services end before the store they depend on. A call one of them has out may
// be answered only by the store's own stop (a silent peer), so past the first
// bound the store is stopped all the same and the services are looked at again.
//
// Contract. Thread-safe; its mutex is never held while anything it was handed
// runs. hold() and a token's end wait on nothing. wait() waits at most
// `within` of the TimeSource it was given, on a thread no service needs to
// end and that is not the executor's it is passed, which must run while it
// waits: the bound's end is a TimeWait posted there, so the wait itself names
// no clock. A token may outlive the LastHolder; the TimeSource must not.

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/contract/time_wait.h"

namespace ilmarinen::node {

class LastHolder {
 public:
  explicit LastHolder(const dannan::contract::TimeSource& time) : _time(time) {}

  // Held by `name` until the token's last copy goes.
  std::shared_ptr<void> hold(std::string name) {
    {
      dannan::contract::Lock lock(_state->mutex);
      _state->held.insert(name);
    }
    return std::shared_ptr<void>(nullptr, [state = _state, name = std::move(name)](void*) {
      dannan::contract::Lock lock(state->mutex);
      state->held.erase(state->held.find(name));
      if (state->held.empty()) state->gone.notify_all();
    });
  }

  // The names still held once all have gone or `within` has passed: none when all have gone.
  // A zero bound, or nothing held, answers at once and posts nothing, so it may be asked on the
  // executor's own thread.
  std::vector<std::string> wait(std::chrono::milliseconds within, boost::asio::any_io_executor executor) {
    {
      dannan::contract::Lock lock(_state->mutex);
      if (within.count() <= 0 || _state->held.empty()) return {_state->held.begin(), _state->held.end()};
    }
    // Set under the mutex before the notice, so the waiter cannot miss it.
    auto passed = std::make_shared<std::atomic<bool>>(false);
    const auto bound = dannan::contract::TimeWait::start(std::move(executor), _time, _time.now() + within, [state = _state, passed] {
      dannan::contract::Lock lock(state->mutex);
      passed->store(true);
      state->gone.notify_all();
    });
    std::vector<std::string> out;
    {
      dannan::contract::Lock lock(_state->mutex);
      _state->gone.wait(lock.native(), [&]() DANNAN_REQUIRES(_state->mutex) { return _state->held.empty() || passed->load(); });
      out.assign(_state->held.begin(), _state->held.end());
    }
    bound->cancel();
    return out;
  }

 private:
  struct State {
    dannan::contract::Mutex mutex;
    std::condition_variable gone;
    std::multiset<std::string> held DANNAN_GUARDED_BY(mutex);
  };
  const dannan::contract::TimeSource& _time;
  const std::shared_ptr<State> _state = std::make_shared<State>();
};

// Waits for the services, stops the store, and looks at the services again when any was still
// held. The names held even then: what they stand on must not be destroyed. Each bound's end is
// posted to `executor`, as LastHolder::wait says.
inline std::vector<std::string> end_services(LastHolder& services, std::chrono::milliseconds within, std::chrono::milliseconds after_store,
                                             const boost::asio::any_io_executor& executor, const std::function<void()>& stop_store,
                                             const std::function<void(const std::vector<std::string>&)>& late) {
  auto held = services.wait(within, executor);
  if (!held.empty()) late(held);
  stop_store();
  return held.empty() ? held : services.wait(after_store, executor);
}

}  // namespace ilmarinen::node
