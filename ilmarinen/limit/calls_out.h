//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The calls a component has out in the store, which its stop ends. The store
// answers a directory or shard call by that call's own deadline, which is far
// longer than a stop may wait, and it has no way to be told that nobody wants
// the answer any more; what asked is held until then. Each call's completion
// is therefore wrapped here: the first of the store's answer and the stop has
// it, and the other finds nothing. So a request lets go of its service within
// the stop's own bound (law 4), with a peer that says nothing.
//
// Contract. out() gives the function to hand to the store in `done`'s place.
// The store's answer runs `done` where the store runs it, on the call's
// executor; a stop posts `done` to `executor` with the answer it was given for
// a cut, never inline, and lets go of `done` and of `executor`. An answer that
// comes after that touches only the wrapper's own state, which the store's
// copy of it keeps alive: nothing of the caller, the component, or the
// executor's context. A call made once stopped is answered as cut at once;
// call() makes one without reaching the store at all then.
//
// Thread-safe. stop() does not wait: what it ended is posted, not run.

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/post.hpp>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <utility>

namespace ilmarinen::limit {

class CallsOut {
 public:
  template <class T>
  std::function<void(T)> out(boost::asio::any_io_executor executor, std::function<void(T)> done, T cut) const {
    auto call = std::make_shared<Call<T>>(std::move(executor), std::move(done), std::move(cut));
    call->arm(_stopping.get_token());
    return [call = std::move(call)](T answer) { call->answered(std::move(answer)); };
  }

  // Gives `start` the function to hand to the store, or once stopped, answers
  // `done` as cut and starts nothing.
  template <class T, class Start>
  void call(boost::asio::any_io_executor executor, std::function<void(T)> done, T cut, Start start) const {
    if (_stopping.stop_requested()) {
      boost::asio::post(executor, [done = std::move(done), cut = std::move(cut)]() mutable { done(std::move(cut)); });
      return;
    }
    start(out<T>(std::move(executor), std::move(done), std::move(cut)));
  }

  // Ends every call out, and every later one. A second does nothing.
  void stop() { _stopping.request_stop(); }

 private:
  template <class T>
  class Call : public std::enable_shared_from_this<Call<T>> {
   public:
    Call(boost::asio::any_io_executor executor, std::function<void(T)> done, T cut)
        : _executor(std::move(executor)), _done(std::move(done)), _cut(std::move(cut)) {}

    void arm(std::stop_token stopping) {
      _on_stop.emplace(std::move(stopping), [weak = this->weak_from_this()] {
        if (const auto self = weak.lock()) self->cut();
      });
    }

    void answered(T answer) {
      if (_ended.exchange(true)) return;
      const auto executor = std::exchange(_executor, {});
      const auto done = std::exchange(_done, nullptr);
      done(std::move(answer));
    }

   private:
    void cut() {
      if (_ended.exchange(true)) return;
      const auto executor = std::exchange(_executor, {});
      // The handler holds the call, so that it never ends inside its own stop callback.
      boost::asio::post(executor, [self = this->shared_from_this(), done = std::exchange(_done, nullptr)]() mutable { done(std::move(self->_cut)); });
    }

    // Whoever sets it has the three below to itself.
    std::atomic<bool> _ended{false};
    boost::asio::any_io_executor _executor;
    std::function<void(T)> _done;
    T _cut;
    // Last, so it is gone before anything its callback reaches.
    std::optional<std::stop_callback<std::function<void()>>> _on_stop;
  };

  std::stop_source _stopping;
};

}  // namespace ilmarinen::limit
