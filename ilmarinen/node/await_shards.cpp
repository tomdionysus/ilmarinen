//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/await_shards.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <optional>
#include <stdexcept>
#include <utility>

namespace ilmarinen::node {

AwaitShards::AwaitShards(GateHeads& heads, dagda::heads::SpaceId space, Count count, const dannan::contract::TimeSource& time,
                         std::chrono::milliseconds deadline, After after, Retry retry, boost::asio::any_io_executor executor, Waiting waiting, Found found)
    : _heads(heads),
      _space(space),
      _count(std::move(count)),
      _time(time),
      _deadline(deadline),
      _after(std::move(after)),
      _retry(retry),
      _executor(std::move(executor)),
      _waiting(std::move(waiting)),
      _found(std::move(found)) {}

std::shared_ptr<AwaitShards> AwaitShards::start(GateHeads& heads, dagda::heads::SpaceId space, Count count, const dannan::contract::TimeSource& time,
                                                std::chrono::milliseconds deadline, After after, Retry retry, boost::asio::any_io_executor executor,
                                                Waiting waiting, Found found) {
  if (retry.first.count() <= 0) throw std::invalid_argument("the shard count's first retry is not positive");
  if (retry.longest < retry.first) throw std::invalid_argument("the shard count's longest retry is shorter than its first");
  auto self = std::make_shared<AwaitShards>(heads, space, std::move(count), time, deadline, std::move(after), retry, std::move(executor), std::move(waiting),
                                            std::move(found));
  // The notices hold the wait weakly: once stopped and dropped, a notice
  // still posted finds nothing.
  const std::weak_ptr<AwaitShards> weak = self;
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
  // Found before its watches were kept: nothing else will withdraw them.
  if (over)
    self->unwatch(moved.token, behind.token);
  else
    self->read(false);
  return self;
}

void AwaitShards::stop() {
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

bool AwaitShards::end() {
  _over = true;
  return std::exchange(_watching, false);
}

void AwaitShards::unwatch(uint64_t moved, uint64_t caught_up) {
  _heads.unwatch(_space, moved);
  _heads.unwatch_caught_up(_space, caught_up);
}

void AwaitShards::read(bool converge) {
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
  // One limit over the peers' heads and the count.
  const limit::CallLimit limit(_time, _deadline);
  const auto left = converge ? limit.left() : std::nullopt;
  if (!left) return count(limit);
  // The peers' heads taken first; whatever it found, the count is read after.
  _heads.read(_space, dagda::HeadRead::converged, *left, _executor,
              [self = shared_from_this(), limit](dagda::HeadReadEvidence) { self->_barrier.run([&] { self->count(limit); }); });
}

void AwaitShards::count(limit::CallLimit limit) {
  auto counted = [self = shared_from_this()](directory::Found<directory::Shards> got) { self->_barrier.run([&] { self->counted(got); }); };
  if (const auto left = limit.left()) return _count(*left, _executor, std::move(counted));
  directory::Found<directory::Shards> late;
  late.why = "past its deadline";
  boost::asio::post(_executor, [counted = std::move(counted), late = std::move(late)]() mutable { counted(std::move(late)); });
}

void AwaitShards::counted(const directory::Found<directory::Shards>& got) {
  const bool found = got.finished && got.value;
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
    if (found) {
      placed = end();
      moved = _token;
      caught_up = _caught_up_token;
    } else {
      again = _again;
      again_converge = _again_converge;
      if (got.finished) {
        // Not initialised: init's write moves the head, a notice.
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
  if (found) return _found(got.value->count);
  if (got.finished)
    _waiting("the cluster is not initialised: run `ilmarinend init` on one node");
  else
    _waiting("the shard count could not be read: " + got.why + " (attempt " + std::to_string(attempt) + "; next in " + std::to_string(next.count()) + " ms)");
  if (retry) {
    const std::weak_ptr<AwaitShards> weak = weak_from_this();
    _after(next, [weak] {
      if (const auto held = weak.lock()) held->_barrier.run([&] { held->retried(); });
    });
  }
  if (again) read(again_converge);
}

void AwaitShards::retried() {
  {
    dannan::contract::Lock lock(_mutex);
    _retrying = false;
  }
  read(false);
}

}  // namespace ilmarinen::node
