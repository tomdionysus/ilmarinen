//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The pack store's completions (PackStore): each call's one answer, its
// deadline on the injected time source, and the store's stop. Its own header
// so that the deadline's rules are tested on a stepped clock without a store.

#include <algorithm>
#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/post.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <utility>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/contract/time_wait.h"

namespace ilmarinen::repo {

inline constexpr const char* stopping_why = "the node is stopping";

// An operation's one completion: the first finish() posts `done` to the
// caller's executor, every later one does nothing, and the deadline, as the
// time source measures it, or the store's stop, finishes it unfinished when
// nothing has before.
// The deadline is waited for by Dannan's TimeWait on the same time source: no
// timer of its own, and none at all on a stepped clock, which says when it
// moves. Paced (EachPiece), it is a bound on the store's progress: it stands
// only while a write to the store is out, each acknowledged write moves it a
// budget on, and while none is out (the pieces waiting for a blocking thread,
// or reading the spool) no time counts. The wait is not remade as it moves,
// only when it fires before the deadline it finds, so one wait is out at a
// time however many pieces move it.
template <class T>
class Completion : public std::enable_shared_from_this<Completion<T>> {
 public:
  Completion(const dannan::contract::TimeSource& time, boost::asio::any_io_executor executor, std::function<void(T)> done, std::chrono::milliseconds deadline)
      : _time(time), _executor(std::move(executor)), _done(std::move(done)), _until(time.now() + deadline) {}

  // Arms the stop and the deadline's wait: before any work that may finish it
  // starts. A stop asked for already finishes it here.
  void arm(std::string what, std::stop_token stopping) {
    _what = std::move(what);
    {
      dannan::contract::Lock lock(_wait_mutex);
      _late = _pace ? _what + ": " + _stalled + " in " + std::to_string(_pace->count()) + " ms" : _what + ": past its deadline";
    }
    _on_stop.emplace(std::move(stopping), [weak = this->weak_from_this()] {
      if (const auto self = weak.lock()) self->end_unfinished(stopping_why);
    });
    if (_ended.load()) return;
    {
      dannan::contract::Lock lock(_wait_mutex);
      if (_pace) return;
    }
    wait_for_deadline();
  }

  // Paced: no deadline stands until a write is out, and then each is
  // `budget`; past it, the answer says `stalled` ("no piece written").
  // Called by completion(), before arm().
  void pace(std::chrono::milliseconds budget, std::string stalled) {
    dannan::contract::Lock lock(_wait_mutex);
    _pace = budget;
    _stalled = std::move(stalled);
  }
  // A write to the store goes out: with none out before, the deadline starts
  // now, and a wait for it is made if none is out. Returns what the write is
  // given: the whole budget, however long another write has been out.
  std::chrono::milliseconds write_out() {
    bool wait = false;
    {
      dannan::contract::Lock lock(_wait_mutex);
      if (_out++ == 0) _until = _time.now() + *_pace;
      wait = !_waiting;
      _waiting = true;
    }
    if (wait) wait_for_deadline();
    dannan::contract::Lock lock(_wait_mutex);
    return *_pace;
  }
  // A write acknowledged: progress, so the deadline moves a budget on.
  void acknowledged() {
    dannan::contract::Lock lock(_wait_mutex);
    --_out;
    _until = _time.now() + *_pace;
  }

  void finish(T value) {
    if (_ended.exchange(true)) return;
    {
      dannan::contract::Lock lock(_wait_mutex);
      if (_wait) _wait->cancel();
      _wait.reset();
    }
    boost::asio::post(_executor, [done = std::move(_done), value = std::move(value)]() mutable { done(std::move(value)); });
  }

  // Answered already, or past its deadline as the time source measures it,
  // which answers it now: the deadline is the time source's, and the wait
  // is only what makes it look.
  bool ended() {
    if (_ended.load()) return true;
    std::string late;
    {
      dannan::contract::Lock lock(_wait_mutex);
      if (_pace && _out == 0) return false;
      if (_time.now() < _until) return false;
      late = _late;
    }
    end_unfinished(std::move(late));
    return true;
  }
  // What is left of the deadline, at least a millisecond: what each call to
  // the store is given.
  std::chrono::milliseconds left() const {
    dannan::contract::Lock lock(_wait_mutex);
    const auto rest = std::chrono::duration_cast<std::chrono::milliseconds>(_until - _time.now());
    return std::max(rest, std::chrono::milliseconds(1));
  }
  const boost::asio::any_io_executor& executor() const noexcept { return _executor; }

 private:
  // Waits for the deadline as it stands; a wait that fires before the
  // deadline, moved on meanwhile, waits again for the one it finds.
  void wait_for_deadline() {
    dannan::contract::TimePoint until;
    {
      dannan::contract::Lock lock(_wait_mutex);
      until = _until;
    }
    auto wait = dannan::contract::TimeWait::start(_executor, _time, until, [weak = this->weak_from_this()] {
      const auto self = weak.lock();
      if (!self || self->ended()) return;
      {
        dannan::contract::Lock lock(self->_wait_mutex);
        if (self->_pace && self->_out == 0) {
          self->_waiting = false;
          return self->_wait.reset();
        }
      }
      self->wait_for_deadline();
    });
    dannan::contract::Lock lock(_wait_mutex);
    // Answered meanwhile: the wait is let go here, as finish() would have.
    if (_ended.load()) return wait->cancel();
    _wait = std::move(wait);
  }

  void end_unfinished(std::string why) {
    T out;
    out.why = std::move(why);
    finish(std::move(out));
  }

  const dannan::contract::TimeSource& _time;
  boost::asio::any_io_executor _executor;
  std::function<void(T)> _done;
  std::string _what;
  // finish() may run on any thread while arm() sets the wait, and
  // write_out() and acknowledged() on any store completion's while another
  // reads the deadline.
  mutable dannan::contract::Mutex _wait_mutex;
  dannan::contract::TimePoint _until DANNAN_GUARDED_BY(_wait_mutex);
  std::string _late DANNAN_GUARDED_BY(_wait_mutex);
  std::shared_ptr<dannan::contract::TimeWait> _wait DANNAN_GUARDED_BY(_wait_mutex);
  // Paced: each write's budget, and the writes out.
  std::optional<std::chrono::milliseconds> _pace DANNAN_GUARDED_BY(_wait_mutex);
  std::string _stalled DANNAN_GUARDED_BY(_wait_mutex);
  uint64_t _out DANNAN_GUARDED_BY(_wait_mutex) = 0;
  bool _waiting DANNAN_GUARDED_BY(_wait_mutex) = false;
  std::atomic<bool> _ended{false};
  // Last, so it is gone before anything its callback reaches.
  std::optional<std::stop_callback<std::function<void()>>> _on_stop;
};

template <class T>
std::shared_ptr<Completion<T>> completion(const dannan::contract::TimeSource& time, boost::asio::any_io_executor executor, std::function<void(T)> done,
                                          std::chrono::milliseconds deadline, std::string what, std::stop_token stopping, bool paced = false,
                                          std::string stalled = "no piece written") {
  if (deadline.count() <= 0) throw std::invalid_argument("pack store: a deadline that is not positive");
  if (!done) throw std::invalid_argument("pack store: no completion");
  auto out = std::make_shared<Completion<T>>(time, std::move(executor), std::move(done), deadline);
  if (paced) out->pace(deadline, std::move(stalled));
  out->arm(std::move(what), std::move(stopping));
  return out;
}

}  // namespace ilmarinen::repo
