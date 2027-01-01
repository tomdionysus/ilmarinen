//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/directory_watch.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <optional>
#include <stdexcept>
#include <utility>

namespace ilmarinen::node {

DirectoryWatch::DirectoryWatch(GateHeads& heads, dagda::heads::SpaceId space, Read read, const dannan::contract::TimeSource& time,
                               std::chrono::milliseconds deadline, After after, Retry retry, boost::asio::any_io_executor executor, Told told)
    : _heads(heads),
      _space(space),
      _read(std::move(read)),
      _time(time),
      _deadline(deadline),
      _after(std::move(after)),
      _retry(retry),
      _executor(std::move(executor)),
      _told(std::move(told)) {}

std::shared_ptr<DirectoryWatch> DirectoryWatch::start(const std::string& what, GateHeads& heads, dagda::heads::SpaceId space, Read read,
                                                      const dannan::contract::TimeSource& time, std::chrono::milliseconds deadline, After after, Retry retry,
                                                      boost::asio::any_io_executor executor, Told told) {
  if (retry.first.count() <= 0) throw std::invalid_argument(what + "'s first retry is not positive");
  if (retry.longest < retry.first) throw std::invalid_argument(what + "'s longest retry is shorter than its first");
  auto self = std::make_shared<DirectoryWatch>(heads, space, std::move(read), time, deadline, std::move(after), retry, std::move(executor), std::move(told));
  // The notices hold the watch weakly: once stopped and dropped, a notice
  // still posted finds nothing.
  const std::weak_ptr<DirectoryWatch> weak = self;
  const auto moved = heads.watch(space, self->_executor, [weak](dagda::heads::HeadMoved) {
    if (const auto held = weak.lock()) held->_barrier.run([&] { held->read(false); });
  });
  if (!moved.watching) throw std::runtime_error("the directory's change notice could not be watched: " + moved.why);
  // Either way: behind, the peers' heads are taken; caught up again, the
  // head taken may be this node's first, which moves no head it had.
  const auto behind = heads.watch_caught_up(space, self->_executor, [weak](dagda::CaughtUp answer) {
    if (!answer.finished) return;
    if (const auto held = weak.lock()) held->_barrier.run([&] { held->read(true); });
  });
  if (!behind.watching) {
    heads.unwatch(space, moved.token);
    // A notice may have begun a read already: nothing of it outlives the throw.
    self->stop();
    throw std::runtime_error("the directory's caught-up notice could not be watched: " + behind.why);
  }
  bool over = false;
  {
    dannan::contract::Lock lock(self->_mutex);
    over = self->_over;
    self->_watching = !over;
    self->_token = moved.token;
    self->_caught_up_token = behind.token;
  }
  // Over before its watches were kept: nothing else will withdraw them.
  if (over)
    self->unwatch(moved.token, behind.token);
  else
    self->read(false);
  return self;
}

void DirectoryWatch::stop() {
  _barrier.close();
  bool placed = false;
  uint64_t moved = 0;
  uint64_t caught_up = 0;
  {
    dannan::contract::Lock lock(_mutex);
    placed = end();
    moved = _token;
    caught_up = _caught_up_token;
  }
  if (placed) unwatch(moved, caught_up);
  _barrier.wait();
}

bool DirectoryWatch::end() {
  _over = true;
  return std::exchange(_watching, false);
}

void DirectoryWatch::unwatch(uint64_t moved, uint64_t caught_up) {
  _heads.unwatch(_space, moved);
  _heads.unwatch_caught_up(_space, caught_up);
}

void DirectoryWatch::read(bool converge) {
  {
    dannan::contract::Lock lock(_mutex);
    if (_over) return;
    if (_reading) {
      _again = true;
      _again_converge = _again_converge || converge;
      return;
    }
    _reading = true;
    _again = false;
    _again_converge = false;
  }
  // One limit over the peers' heads and the read.
  const limit::CallLimit limit(_time, _deadline);
  const auto left = converge ? limit.left() : std::nullopt;
  if (!left) return run_read(limit);
  // The peers' heads taken first; whatever it found, the register is read after.
  _heads.read(_space, dagda::HeadRead::converged, *left, _executor,
              [self = shared_from_this(), limit](dagda::HeadReadEvidence) { self->_barrier.run([&] { self->run_read(limit); }); });
}

void DirectoryWatch::run_read(limit::CallLimit limit) {
  auto answered = [self = shared_from_this()](Outcome got) { self->_barrier.run([&] { self->answered(got); }); };
  if (const auto left = limit.left()) return _read(*left, _executor, std::move(answered));
  Outcome late;
  late.why = "past its deadline";
  boost::asio::post(_executor, [answered = std::move(answered), late = std::move(late)]() mutable { answered(std::move(late)); });
}

void DirectoryWatch::answered(const Outcome& got) {
  const bool over = got.finished && got.over;
  bool placed = false;
  uint64_t moved = 0;
  uint64_t caught_up = 0;
  bool again = false;
  bool again_converge = false;
  bool retry = false;
  uint32_t attempt = 0;
  std::chrono::milliseconds next{0};
  {
    dannan::contract::Lock lock(_mutex);
    _reading = false;
    if (_over) return;
    if (over) {
      placed = end();
      moved = _token;
      caught_up = _caught_up_token;
    } else {
      again = _again;
      again_converge = _again_converge;
      if (got.finished) {
        // The next change moves the head, a notice.
        _failures = 0;
        _pause = std::chrono::milliseconds(0);
      } else {
        // The first wait, then doubling, never past the longest (the header).
        attempt = ++_failures;
        _pause = attempt == 1 ? _retry.first : std::min(_pause * 2, _retry.longest);
        const auto now = _time.now();
        if (!_retrying) {
          _retrying = true;
          _retry_at = now + _pause;
          retry = true;
        }
        next = std::max(std::chrono::milliseconds(0), std::chrono::ceil<std::chrono::milliseconds>(_retry_at - now));
      }
    }
  }
  if (placed) unwatch(moved, caught_up);
  _told(got, attempt, next);
  if (over) return;
  if (retry) {
    const std::weak_ptr<DirectoryWatch> weak = weak_from_this();
    _after(next, [weak] {
      if (const auto held = weak.lock()) held->_barrier.run([&] { held->retried(); });
    });
  }
  if (again) read(again_converge);
}

void DirectoryWatch::retried() {
  {
    dannan::contract::Lock lock(_mutex);
    _retrying = false;
  }
  read(false);
}

}  // namespace ilmarinen::node
