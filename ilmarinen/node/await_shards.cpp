//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/await_shards.h"

#include <stdexcept>
#include <utility>

namespace ilmarinen::node {

AwaitShards::AwaitShards(GateHeads& heads, dagda::heads::SpaceId space, Count count, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                         Waiting waiting, Found found)
    : _heads(heads),
      _space(space),
      _count(std::move(count)),
      _deadline(deadline),
      _executor(std::move(executor)),
      _waiting(std::move(waiting)),
      _found(std::move(found)) {}

std::shared_ptr<AwaitShards> AwaitShards::start(GateHeads& heads, dagda::heads::SpaceId space, Count count, std::chrono::milliseconds deadline,
                                                boost::asio::any_io_executor executor, Waiting waiting, Found found) {
  auto self = std::make_shared<AwaitShards>(heads, space, std::move(count), deadline, std::move(executor), std::move(waiting), std::move(found));
  // The notices hold the wait weakly: once stopped and dropped, a notice
  // still posted finds nothing.
  const std::weak_ptr<AwaitShards> weak = self;
  const auto moved = heads.watch(space, self->_executor, [weak](dagda::heads::HeadMoved) {
    if (const auto held = weak.lock()) held->read(false);
  });
  if (!moved.watching) throw std::runtime_error("the directory's change notice could not be watched: " + moved.why);
  // Either way: behind, the peers' heads are taken; caught up again, the
  // head taken may be this node's first, which moves no head it had.
  const auto behind = heads.watch_caught_up(space, self->_executor, [weak](dagda::CaughtUp answer) {
    if (!answer.finished) return;
    if (const auto held = weak.lock()) held->read(true);
  });
  if (!behind.watching) {
    heads.unwatch(space, moved.token);
    throw std::runtime_error("the directory's caught-up notice could not be watched: " + behind.why);
  }
  {
    dannan::contract::Lock lock(self->_mutex);
    self->_watching = true;
    self->_token = moved.token;
    self->_caught_up_token = behind.token;
  }
  self->read(false);
  return self;
}

void AwaitShards::stop() {
  dannan::contract::Lock lock(_mutex);
  _over = true;
  unwatch();
}

void AwaitShards::unwatch() {
  if (!_watching) return;
  _watching = false;
  _heads.unwatch(_space, _token);
  _heads.unwatch_caught_up(_space, _caught_up_token);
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
  if (!converge) return count();
  // The peers' heads taken first; whatever it found, the count is read after.
  _heads.read(_space, dagda::HeadRead::converged, _deadline, _executor, [self = shared_from_this()](dagda::HeadReadEvidence) { self->count(); });
}

void AwaitShards::count() {
  _count(_deadline, _executor, [self = shared_from_this()](directory::Found<directory::Shards> got) {
    bool again = false;
    bool again_converge = false;
    {
      dannan::contract::Lock lock(self->_mutex);
      self->_reading = false;
      if (self->_over) return;
      if (got.finished && got.value) {
        self->_over = true;
        self->unwatch();
      } else {
        again = self->_again;
        again_converge = self->_again_converge;
      }
    }
    if (got.finished && got.value) return self->_found(got.value->count);
    self->_waiting(got.finished ? "the cluster is not initialised: run `ilmarinend init` on one node" : "the shard count could not be read: " + got.why);
    if (again) self->read(again_converge);
  });
}

}  // namespace ilmarinen::node
