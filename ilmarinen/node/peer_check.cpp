//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/peer_check.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <stdexcept>
#include <utility>

namespace ilmarinen::node {

namespace {

bool stands(const dagda::CaughtUp& answer, size_t peers) {
  return answer.finished && answer.caught_up && answer.peers_compared >= peers && answer.behind.empty() && answer.unheard.empty();
}

}  // namespace

// One check, all of it on the run's strand.
struct PeerCheck::Run : std::enable_shared_from_this<PeerCheck::Run> {
  std::shared_ptr<const PeerCheck> check;
  dannan::contract::TimePoint end;
  boost::asio::any_io_executor strand;
  boost::asio::any_io_executor caller;
  std::function<void(PeerReport)> done;
  PeerReport out;
  size_t next = 0;
  size_t answered = 0;

  void ask_one() {
    if (next == check->_spaces.size()) return;
    const size_t at = next++;
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - check->_time.now());
    if (left.count() <= 0) {
      dagda::CaughtUp never;
      never.why = "the deadline passed before this space was asked";
      // Posted: one space after another, never one call deeper for each.
      boost::asio::post(strand, [self = shared_from_this(), at, never = std::move(never)]() mutable { self->take(at, std::move(never)); });
      return;
    }
    check->_ask(check->_spaces[at].id, left, strand, [self = shared_from_this(), at](dagda::CaughtUp answer) { self->take(at, std::move(answer)); });
  }

  void take(size_t at, dagda::CaughtUp answer) {
    auto& space = out.spaces[at];
    space.stands = stands(answer, out.peers);
    space.answer = std::move(answer);
    if (++answered < out.spaces.size()) return ask_one();
    out.caught_up = std::all_of(out.spaces.begin(), out.spaces.end(), [](const SpaceStanding& one) { return one.stands; });
    boost::asio::post(caller, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
  }
};

PeerCheck::PeerCheck(std::vector<NamedSpace> spaces, FreshAsker ask, const dannan::contract::TimeSource& time, size_t at_once)
    : _spaces(std::move(spaces)), _ask(std::move(ask)), _time(time), _at_once(at_once) {
  if (_spaces.empty() || !_ask || _at_once == 0) throw std::invalid_argument("the peer check needs a space, an asker and at least 1 asked at once");
}

void PeerCheck::check(size_t peers, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(PeerReport)> done) const {
  if (peers == 0) throw std::invalid_argument("the peer check needs at least 1 peer expected");
  if (deadline.count() <= 0) throw std::invalid_argument("the peer check needs a deadline");
  auto run = std::make_shared<Run>();
  run->check = shared_from_this();
  run->end = _time.now() + deadline;
  run->strand = boost::asio::make_strand(executor);
  run->caller = std::move(executor);
  run->done = std::move(done);
  run->out.peers = peers;
  for (const auto& space : _spaces) run->out.spaces.push_back({space.name, false, {}});
  boost::asio::post(run->strand, [run, first = std::min(_at_once, _spaces.size())] {
    for (size_t i = 0; i < first; ++i) run->ask_one();
  });
}

}  // namespace ilmarinen::node
