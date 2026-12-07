//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/caught_up_gate.h"

#include <stdexcept>
#include <utility>

namespace ilmarinen::node {

CaughtUpGate::CaughtUpGate(dagda::Context& context, std::vector<dagda::heads::SpaceId> spaces, std::chrono::milliseconds deadline,
                           boost::asio::any_io_executor executor, Waiting waiting, Ready ready)
    : _context(context),
      _ids(std::move(spaces)),
      _deadline(deadline),
      _executor(std::move(executor)),
      _waiting(std::move(waiting)),
      _ready(std::move(ready)),
      _spaces(_ids.size()) {}

std::shared_ptr<CaughtUpGate> CaughtUpGate::start(dagda::Context& context, std::vector<dagda::heads::SpaceId> spaces, std::chrono::milliseconds deadline,
                                                  boost::asio::any_io_executor executor, Waiting waiting, Ready ready) {
  if (spaces.empty()) throw std::invalid_argument("the caught-up gate needs at least one space");
  auto self = std::make_shared<CaughtUpGate>(context, std::move(spaces), deadline, std::move(executor), std::move(waiting), std::move(ready));
  // The notices hold the gate weakly: once stopped and dropped, a notice
  // still posted finds nothing.
  const std::weak_ptr<CaughtUpGate> weak = self;
  for (size_t at = 0; at < self->_ids.size(); ++at) {
    const auto moved = context.heads().watch(self->_ids[at], self->_executor, [weak, at](dagda::heads::HeadMoved) {
      if (const auto held = weak.lock()) held->read(at);
    });
    if (!moved.watching) {
      self->stop();
      throw std::runtime_error("a space's change notice could not be watched: " + moved.why);
    }
    {
      dannan::contract::Lock lock(self->_mutex);
      self->_spaces[at].moved_watched = true;
      self->_spaces[at].moved_token = moved.token;
    }
    const auto caught_up = context.heads().watch_caught_up(self->_ids[at], self->_executor, [weak, at](dagda::CaughtUp answer) {
      if (const auto held = weak.lock()) held->noticed(at, answer);
    });
    if (!caught_up.watching) {
      self->stop();
      throw std::runtime_error("a space's caught-up notice could not be watched: " + caught_up.why);
    }
    dannan::contract::Lock lock(self->_mutex);
    self->_spaces[at].caught_up_watched = true;
    self->_spaces[at].caught_up_token = caught_up.token;
  }
  return self;
}

void CaughtUpGate::stop() {
  dannan::contract::Lock lock(_mutex);
  _over = true;
  unwatch();
}

void CaughtUpGate::unwatch() {
  for (size_t at = 0; at < _spaces.size(); ++at) {
    auto& space = _spaces[at];
    if (space.moved_watched) _context.heads().unwatch(_ids[at], space.moved_token);
    if (space.caught_up_watched) _context.heads().unwatch_caught_up(_ids[at], space.caught_up_token);
    space.moved_watched = false;
    space.caught_up_watched = false;
  }
}

void CaughtUpGate::noticed(size_t at, const dagda::CaughtUp& answer) {
  // Behind no peer it hears is caught up as far as this node can know: a
  // node alone, or cut off, serves what it has (design 4.4).
  const bool counts = answer.finished && (answer.caught_up || answer.behind.empty());
  {
    dannan::contract::Lock lock(_mutex);
    if (_over) return;
    _spaces[at].counts = counts;
  }
  if (!counts)
    _waiting(answer.finished ? "space " + std::to_string(at) + " is behind " + std::to_string(answer.behind.size()) + " of its peers' heads"
                             : "space " + std::to_string(at) + " could not be asked: " + answer.why);
  read(at);
}

void CaughtUpGate::read(size_t at) {
  bool counts = false;
  {
    dannan::contract::Lock lock(_mutex);
    auto& space = _spaces[at];
    if (_over || space.counted) return;
    if (space.reading) {
      space.again = true;
      return;
    }
    space.reading = true;
    space.again = false;
    counts = space.counts;
  }
  // The peers' heads taken and decoded here: what a fetch reads next.
  _context.heads().read(_ids[at], dagda::HeadRead::converged, _deadline, _executor, [self = shared_from_this(), at, counts](dagda::HeadReadEvidence got) {
    bool ready = false;
    bool again = false;
    {
      dannan::contract::Lock lock(self->_mutex);
      auto& space = self->_spaces[at];
      space.reading = false;
      if (self->_over) return;
      if (got.finished && counts) {
        space.counted = true;
        if (++self->_counted == self->_spaces.size()) {
          ready = true;
          self->_over = true;
          self->unwatch();
        }
      } else {
        again = space.again;
      }
    }
    if (ready) return self->_ready();
    if (!got.finished) self->_waiting("space " + std::to_string(at) + " could not take its peers' heads: " + got.why);
    if (again) self->read(at);
  });
}

}  // namespace ilmarinen::node
