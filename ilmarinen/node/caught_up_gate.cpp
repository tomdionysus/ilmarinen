//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/caught_up_gate.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <stdexcept>
#include <utility>

#include "dannan/identity/node_id.h"

namespace ilmarinen::node {

namespace {

// One caught-up answer, as the gate notes it.
std::string describe(const dagda::CaughtUp& answer) {
  std::string line = "caught_up=" + std::string(answer.caught_up ? "true" : "false") + " finished=" + (answer.finished ? "true" : "false") +
                     " peers_compared=" + std::to_string(answer.peers_compared) + " generation=" + std::to_string(answer.at.generation) + " behind=[";
  for (size_t at = 0; at < answer.behind.size(); ++at) {
    if (at) line += " ";
    line += dannan::identity::to_string(answer.behind[at].peer) + "@" + std::to_string(answer.behind[at].head.generation);
  }
  line += "] unheard=[";
  for (size_t at = 0; at < answer.unheard.size(); ++at) {
    if (at) line += " ";
    line += dannan::identity::to_string(answer.unheard[at]);
  }
  line += "]";
  if (!answer.why.empty()) line += " why=" + answer.why;
  return line;
}

}  // namespace

dagda::HeadWatch DagdaGateHeads::watch(const dagda::heads::SpaceId& space, boost::asio::any_io_executor executor,
                                       std::function<void(dagda::heads::HeadMoved)> notice) {
  return _context.heads().watch(space, std::move(executor), std::move(notice));
}

void DagdaGateHeads::unwatch(const dagda::heads::SpaceId& space, uint64_t token) { _context.heads().unwatch(space, token); }

dagda::CaughtUpWatch DagdaGateHeads::watch_caught_up(const dagda::heads::SpaceId& space, boost::asio::any_io_executor executor,
                                                     std::function<void(dagda::CaughtUp)> notice) {
  return _context.heads().watch_caught_up(space, std::move(executor), std::move(notice));
}

void DagdaGateHeads::unwatch_caught_up(const dagda::heads::SpaceId& space, uint64_t token) { _context.heads().unwatch_caught_up(space, token); }

void DagdaGateHeads::caught_up(const dagda::heads::SpaceId& space, dagda::heads::Freshness freshness, std::chrono::milliseconds deadline,
                               boost::asio::any_io_executor executor, std::function<void(dagda::CaughtUp)> done) {
  _context.heads().caught_up(space, freshness, deadline, std::move(executor), std::move(done));
}

void DagdaGateHeads::read(const dagda::heads::SpaceId& space, dagda::HeadRead how, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                          std::function<void(dagda::HeadReadEvidence)> done) {
  _context.heads().read(space, how, deadline, std::move(executor), std::move(done));
}

CaughtUpGate::CaughtUpGate(GateHeads& heads, std::vector<dagda::heads::SpaceId> spaces, std::vector<std::string> names, std::chrono::milliseconds deadline,
                           After after, Now now, std::chrono::milliseconds report, std::chrono::milliseconds backoff_most,
                           boost::asio::any_io_executor executor, Waiting waiting, Note note, Ready ready)
    : _heads(heads),
      _ids(std::move(spaces)),
      _names(std::move(names)),
      _deadline(deadline),
      _after(std::move(after)),
      _now(std::move(now)),
      _report(report),
      _backoff_most(backoff_most),
      _executor(std::move(executor)),
      _waiting(std::move(waiting)),
      _note(std::move(note)),
      _ready(std::move(ready)),
      _spaces(_ids.size()) {}

std::shared_ptr<CaughtUpGate> CaughtUpGate::start(GateHeads& heads, std::vector<dagda::heads::SpaceId> spaces, std::vector<std::string> names,
                                                  std::chrono::milliseconds deadline, After after, Now now, std::chrono::milliseconds report,
                                                  std::chrono::milliseconds backoff_most, boost::asio::any_io_executor executor, Waiting waiting, Note note,
                                                  Ready ready) {
  if (spaces.empty()) throw std::invalid_argument("the caught-up gate needs at least one space");
  if (names.size() != spaces.size()) throw std::invalid_argument("the caught-up gate needs one name for each space");
  if (report.count() <= 0) throw std::invalid_argument("the caught-up gate's report time is not positive");
  if (backoff_most.count() <= 0) throw std::invalid_argument("the caught-up gate's back-off time is not positive");
  auto self = std::make_shared<CaughtUpGate>(heads, std::move(spaces), std::move(names), deadline, std::move(after), std::move(now), report, backoff_most,
                                             std::move(executor), std::move(waiting), std::move(note), std::move(ready));
  // The notices hold the gate weakly: once stopped and dropped, a notice
  // still posted finds nothing.
  const std::weak_ptr<CaughtUpGate> weak = self;
  for (size_t at = 0; at < self->_ids.size(); ++at) {
    const auto moved = heads.watch(self->_ids[at], self->_executor, [weak, at](dagda::heads::HeadMoved) {
      if (const auto held = weak.lock()) held->_barrier.run([&] { held->read(at); });
    });
    if (!moved.watching) {
      self->stop();
      throw std::runtime_error("a space's change notice could not be watched: " + moved.why);
    }
    self->keep({at, false, moved.token});
    const auto caught_up = heads.watch_caught_up(self->_ids[at], self->_executor, [weak, at](dagda::CaughtUp answer) {
      if (const auto held = weak.lock()) held->_barrier.run([&] { held->noticed(at, answer); });
    });
    if (!caught_up.watching) {
      self->stop();
      throw std::runtime_error("a space's caught-up notice could not be watched: " + caught_up.why);
    }
    self->keep({at, true, caught_up.token});
  }
  self->arm_report();
  return self;
}

void CaughtUpGate::arm_report() {
  // The timer holds the gate weakly and posts to the gate's executor, so the
  // report is told there, never on the time source's thread.
  const std::weak_ptr<CaughtUpGate> weak = weak_from_this();
  _after(_report, [weak, executor = _executor] {
    boost::asio::post(executor, [weak] {
      if (const auto held = weak.lock()) held->_barrier.run([&] { held->report(); });
    });
  });
}

void CaughtUpGate::report() {
  std::string line;
  const auto now = _now();
  {
    dannan::contract::Lock lock(_mutex);
    if (_over) return;
    ++_reports;
    std::string spaces;
    size_t short_count = 0;
    for (size_t at = 0; at < _spaces.size(); ++at) {
      const auto& space = _spaces[at];
      if (space.counted) continue;
      ++short_count;
      if (!spaces.empty()) spaces += "; ";
      spaces += _names[at];
      if (space.noticed)
        spaces += " (generation " + std::to_string(space.generation) + ", " + std::to_string(space.notices) + " notices, the last " +
                  std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(now - space.last_notice).count()) + " ms ago)";
      spaces += ": ";
      if (!space.noticed)
        spaces += "no caught-up notice yet";
      else if (!space.notice_finished)
        spaces += "could not be asked: " + space.why;
      else if (!space.counts)
        spaces += "behind " + std::to_string(space.behind) + " heads of " + std::to_string(space.peers_compared) + " peers compared, " +
                  std::to_string(space.unheard) + " unheard";
      else if (space.reading)
        spaces += "caught up, taking its peers' heads";
      else if (space.asking)
        spaces += "caught up, its peers' heads not taken " + std::to_string(space.failures) + " times in a row, asking again within " +
                  std::to_string(space.pause.count()) + " ms: " + space.read_why;
      else
        spaces += "caught up, its peers' heads not taken: " + space.read_why;
    }
    line = "after " + std::to_string(_reports * static_cast<uint64_t>(_report.count())) + " ms, " + std::to_string(short_count) + " of " +
           std::to_string(_spaces.size()) + " spaces short: " + spaces;
  }
  _waiting(line);
  arm_report();
}

void CaughtUpGate::stop() {
  _barrier.close();
  std::vector<Watch> watches;
  {
    dannan::contract::Lock lock(_mutex);
    _over = true;
    watches = take_watches();
  }
  unwatch(watches);
  _barrier.wait();
}

std::vector<CaughtUpGate::Watch> CaughtUpGate::take_watches() {
  std::vector<Watch> watches;
  for (size_t at = 0; at < _spaces.size(); ++at) {
    auto& space = _spaces[at];
    if (space.moved_watched) watches.push_back({at, false, space.moved_token});
    if (space.caught_up_watched) watches.push_back({at, true, space.caught_up_token});
    space.moved_watched = false;
    space.caught_up_watched = false;
  }
  return watches;
}

void CaughtUpGate::unwatch(const std::vector<Watch>& watches) {
  for (const auto& watch : watches) {
    if (watch.caught_up)
      _heads.unwatch_caught_up(_ids[watch.at], watch.token);
    else
      _heads.unwatch(_ids[watch.at], watch.token);
  }
}

void CaughtUpGate::keep(const Watch& watch) {
  {
    dannan::contract::Lock lock(_mutex);
    if (!_over) {
      auto& space = _spaces[watch.at];
      (watch.caught_up ? space.caught_up_watched : space.moved_watched) = true;
      (watch.caught_up ? space.caught_up_token : space.moved_token) = watch.token;
      return;
    }
  }
  // Ready before its last watch was placed: nothing else will withdraw it.
  unwatch({watch});
}

void CaughtUpGate::noticed(size_t at, const dagda::CaughtUp& answer) {
  // Behind no peer it hears is caught up as far as this node can know: a
  // node alone, or cut off, serves what it has (design 4.4).
  const bool counts = answer.finished && (answer.caught_up || answer.behind.empty());
  const auto now = _now();
  uint64_t notices = 0;
  {
    dannan::contract::Lock lock(_mutex);
    if (_over) return;
    auto& space = _spaces[at];
    notices = ++space.notices;
    space.last_notice = now;
    space.counts = counts;
    space.noticed = true;
    space.notice_finished = answer.finished;
    space.generation = answer.at.generation;
    space.peers_compared = answer.peers_compared;
    space.behind = answer.behind.size();
    space.unheard = answer.unheard.size();
    space.why = answer.why;
  }
  _note(Level::info, _names[at] + " notice " + std::to_string(notices) + ": " + describe(answer));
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
  const auto began = _now();
  // The peers' heads taken and decoded here: what a fetch reads next.
  _heads.read(_ids[at], dagda::HeadRead::converged, _deadline, _executor, [self = shared_from_this(), at, counts, began](dagda::HeadReadEvidence got) {
    self->_barrier.run([&] { self->read_done(at, counts, began, got); });
  });
}

void CaughtUpGate::read_done(size_t at, bool counts, dannan::contract::TimePoint began, const dagda::HeadReadEvidence& got) {
  const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(_now() - began);
  bool ready = false;
  std::vector<Watch> watches;
  bool again = false;
  bool ask = false;
  uint64_t failures = 0;
  std::chrono::milliseconds wait{0};
  {
    dannan::contract::Lock lock(_mutex);
    auto& space = _spaces[at];
    space.reading = false;
    space.read_why = got.finished ? std::string() : got.why;
    if (got.finished) {
      space.failures = 0;
      space.pause = std::chrono::milliseconds(0);
    } else {
      failures = ++space.failures;
    }
    if (_over) return;
    if (got.finished && counts) {
      space.counted = true;
      if (++_counted == _spaces.size()) {
        ready = true;
        _over = true;
        watches = take_watches();
      }
    } else {
      again = space.again;
      // After a notice that counts, nothing else may come to try again:
      // ask afresh (the header). One that does not count is followed by
      // the notice of its flip.
      ask = counts && !again && !got.finished && !space.asking;
      if (ask) {
        // One round trip, then doubling, never past the most (the header).
        space.pause = failures == 1 || space.pause.count() == 0 ? std::max(took, std::chrono::milliseconds(1)) : space.pause * 2;
        space.pause = std::min(std::max(space.pause, std::chrono::milliseconds(1)), _backoff_most);
        wait = space.pause;
        space.asking = true;
      }
    }
  }
  unwatch(watches);
  std::string line = _names[at] + " converged read: " + (got.finished ? "finished" : "not finished: " + got.why);
  if (got.finished)
    line += counts ? " (counts)" : "";
  else
    line += " (" + std::string(counts ? "counts, " : "") + std::to_string(failures) + " in a row)";
  if (ask) line += "; asking afresh in " + std::to_string(wait.count()) + " ms";
  _note(!got.finished && failures >= 3 ? Level::warn : Level::info, line);
  if (ready) return _ready();
  if (!got.finished) _waiting("space " + std::to_string(at) + " could not take its peers' heads: " + got.why);
  if (again) read(at);
  if (ask) arm_ask(at, wait);
}

void CaughtUpGate::arm_ask(size_t at, std::chrono::milliseconds wait) {
  // As the report's timer: held weakly, told on the gate's executor.
  const std::weak_ptr<CaughtUpGate> weak = weak_from_this();
  _after(wait, [weak, executor = _executor, at] {
    boost::asio::post(executor, [weak, at] {
      if (const auto held = weak.lock()) held->_barrier.run([&] { held->ask(at); });
    });
  });
}

void CaughtUpGate::ask(size_t at) {
  {
    dannan::contract::Lock lock(_mutex);
    if (_over || _spaces[at].counted) {
      _spaces[at].asking = false;
      return;
    }
  }
  _heads.caught_up(_ids[at], dagda::heads::Freshness::fresh, _deadline, _executor,
                   [self = shared_from_this(), at](dagda::CaughtUp answer) { self->_barrier.run([&] { self->asked(at, answer); }); });
}

void CaughtUpGate::asked(size_t at, const dagda::CaughtUp& answer) {
  {
    dannan::contract::Lock lock(_mutex);
    _spaces[at].asking = false;
    if (_over || _spaces[at].counted) return;
  }
  // An answer is taken as a notice, which reads after; none ends the asking
  // until the space's next notice or moved head.
  if (answer.finished) return noticed(at, answer);
  _note(Level::info, _names[at] + " fresh query: " + describe(answer));
  _waiting("space " + std::to_string(at) + " could not be asked afresh: " + answer.why);
}

}  // namespace ilmarinen::node
