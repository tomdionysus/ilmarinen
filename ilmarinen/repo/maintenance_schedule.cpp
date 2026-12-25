//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/maintenance_schedule.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <stdexcept>
#include <utility>

namespace ilmarinen::repo {

MaintenanceSchedule::MaintenanceSchedule(Run run, Test test, Page page, After after, const RepoId& place, boost::asio::any_io_executor executor,
                                         dannan::status::ScopedLogger log, MaintenanceScheduleOptions options)
    : _run(std::move(run)),
      _test(std::move(test)),
      _page(std::move(page)),
      _later(std::move(after)),
      _place(place),
      _strand(std::move(executor)),
      _log(std::move(log)),
      _options(options) {
  constexpr auto none = std::chrono::milliseconds::zero();
  if (_options.waiting == 0 || _options.parked == 0) throw std::invalid_argument("maintenance: no room to wait or to park");
  if (_options.tries == 0) throw std::invalid_argument("maintenance: no tries");
  if (_options.first <= none || _options.daily <= none || _options.page_first <= none) throw std::invalid_argument("maintenance: a wait that is not positive");
  if (_options.page_most < _options.page_first) throw std::invalid_argument("maintenance: the longest wait must be no shorter than the first");
}

void MaintenanceSchedule::arrive(std::function<void()> body) {
  boost::asio::post(_strand, [self = shared_from_this(), body = std::move(body)] {
    self->_barrier.run([&] {
      body();
      self->next();
    });
  });
}

void MaintenanceSchedule::start() {
  arrive([this] {
    _started = true;
    _walk_owed = true;
  });
}

void MaintenanceSchedule::after_push(const RepoId& repo) {
  arrive([this, repo] {
    forget(repo);
    ask(repo);
  });
}

void MaintenanceSchedule::after_fetch(const RepoId& repo) {
  arrive([this, repo] {
    if (!_failing.contains(repo)) ask(repo);
  });
}

void MaintenanceSchedule::ask(const RepoId& repo) {
  if (const auto queued = _queued.find(repo); queued != _queued.end()) {
    queued->second = false;
    return;
  }
  if (_order.size() >= _options.waiting) {
    if (!_walk_owed) _log.info("more repositories to maintain than may wait: every repository is looked at in its turn");
    _walk_owed = true;
    return;
  }
  _order.push_back(repo);
  _queued.emplace(repo, false);
}

void MaintenanceSchedule::next() {
  if (_busy) return;
  const bool walk = !_pausing && (_walking || (_started && _walk_owed));
  if (!_order.empty() && !(walk && _walks_turn)) {
    _walks_turn = true;
    const auto repo = _order.front();
    _order.pop_front();
    const auto queued = _queued.extract(repo);
    return queued.mapped() ? test(repo) : run(repo);
  }
  if (!walk) return;
  _walks_turn = false;
  step_walk();
}

// The next repository of the walk is tested, or its next page read.
void MaintenanceSchedule::step_walk() {
  if (!_walking) {
    _walking = true;
    _walk_owed = false;
    _wrapped = false;
    _half_read = false;
    _after = _place;
  }
  while (!_found.empty()) {
    const auto repo = _found.front();
    _found.pop_front();
    const auto failing = _failing.find(repo);
    if (_queued.contains(repo) || (failing != _failing.end() && !failing->second.parked)) continue;
    return test(repo);
  }
  if (_half_read) {
    if (_wrapped) return end_walk();
    _wrapped = true;
    _half_read = false;
    _after.reset();
  }
  read_page();
}

void MaintenanceSchedule::read_page() {
  _busy = true;
  _page(_after, _strand, [self = shared_from_this()](RepoPage page) {
    self->_barrier.run([&] {
      self->_busy = false;
      self->paged(std::move(page));
      self->next();
    });
  });
}

void MaintenanceSchedule::paged(RepoPage page) {
  // One that stopped short with no way on is a page that failed.
  if (page.finished && !page.complete && (!page.next || (_after && *page.next <= *_after))) {
    page.finished = false;
    page.why = "a page stopped with no way on";
  }
  if (!page.finished) {
    _pause = _pause.count() == 0 ? _options.page_first : std::min(_pause * 2, _options.page_most);
    _pausing = true;
    _log.warn("the repositories could not be listed to maintain them: " + page.why + "; trying again in " + std::to_string(_pause.count()) + " ms");
    return _later(_pause, [weak = weak_from_this()] {
      if (const auto self = weak.lock()) self->arrive([held = self.get()] { held->_pausing = false; });
    });
  }
  _pause = std::chrono::milliseconds(0);
  _half_read = page.complete;
  for (const auto& repo : page.repos) {
    // The first half walked from here on.
    if (_wrapped && _place < repo) {
      _half_read = true;
      break;
    }
    _found.push_back(repo);
  }
  _after = page.next;
}

void MaintenanceSchedule::end_walk() {
  _walking = false;
  // One timer at most, however many walks an overflow makes.
  if (!_daily_armed) {
    _daily_armed = true;
    _later(_options.daily, [weak = weak_from_this()] {
      if (const auto self = weak.lock())
        self->arrive([held = self.get()] {
          held->_daily_armed = false;
          held->_walk_owed = true;
        });
    });
  }
  next();
}

void MaintenanceSchedule::test(const RepoId& repo) {
  _busy = true;
  _test(repo, _strand, [self = shared_from_this(), repo](MaintenanceOwed owed) {
    self->_barrier.run([&] {
      self->_busy = false;
      if (!owed.finished) {
        self->fell_short(repo, owed.why);
      } else if (owed.owed) {
        return self->run(repo);
      } else {
        self->forget(repo);
      }
      self->next();
    });
  });
}

void MaintenanceSchedule::run(const RepoId& repo) {
  _busy = true;
  _run(repo, _strand, [self = shared_from_this(), repo](Maintained maintained) {
    self->_barrier.run([&] {
      self->_busy = false;
      self->ran(repo, maintained);
      self->next();
    });
  });
}

void MaintenanceSchedule::ran(const RepoId& repo, const Maintained& maintained) {
  if (maintained.built > 0) _log.info("maintenance of " + repo_prefix(repo) + ": " + std::to_string(maintained.built) + " builds of its indexes");
  if (!maintained.finished || maintained.held_elsewhere || maintained.left == RepackLeft::no_space) return fell_short(repo, maintained.why);
  forget(repo);
  // Only after one that rolled some, or a bound too small for any would be
  // asked for without end.
  if (maintained.left == RepackLeft::remainder && maintained.repacked > 0 && !_queued.contains(repo)) {
    _order.push_back(repo);
    _queued.emplace(repo, true);
  }
}

void MaintenanceSchedule::fell_short(const RepoId& repo, const std::string& why) {
  // Asked for again while it ran: that ask is its next try.
  if (_queued.contains(repo)) return;
  const auto name = "maintenance of " + repo_prefix(repo);
  auto found = _failing.find(repo);
  if (found == _failing.end()) {
    if (_retrying >= _options.waiting) return _log.warn(name + " ended short: " + why + "; left to the next walk of every repository");
    found = _failing.emplace(repo, Failing{}).first;
    ++_retrying;
  }
  auto& failing = found->second;
  failing.why = why;
  if (failing.parked) {
    _log.warn(name + " ended short again: " + why);
    return publish();
  }
  if (++failing.tries >= _options.tries) return park(repo, failing);
  const auto delay = _options.first * (int64_t{1} << std::min<size_t>(failing.tries - 1, 20));
  failing.wait = ++_waits;
  _log.warn(name + " ended short: " + why + "; trying again in " + std::to_string(delay.count()) + " ms");
  publish();
  _later(delay, [weak = weak_from_this(), repo, wait = failing.wait] {
    const auto self = weak.lock();
    if (!self) return;
    self->arrive([held = self.get(), repo, wait] {
      const auto due = held->_failing.find(repo);
      if (due == held->_failing.end() || due->second.parked || due->second.wait != wait || held->_queued.contains(repo)) return;
      // Bounded by what may wait to be tried again, not by what is asked for.
      held->_order.push_back(repo);
      held->_queued.emplace(repo, true);
    });
  });
}

void MaintenanceSchedule::park(const RepoId& repo, Failing& failing) {
  _log.warn("maintenance of " + repo_prefix(repo) + " ended short " + std::to_string(failing.tries) + " times: " + failing.why +
            "; left until a push to it or the next walk of every repository");
  if (_parked >= _options.parked) return forget(repo);
  failing.parked = true;
  --_retrying;
  ++_parked;
  publish();
}

void MaintenanceSchedule::forget(const RepoId& repo) {
  const auto failing = _failing.find(repo);
  if (failing == _failing.end()) return;
  --(failing->second.parked ? _parked : _retrying);
  _failing.erase(failing);
  publish();
}

void MaintenanceSchedule::publish() {
  MaintenanceStanding now;
  now.retrying = _retrying;
  for (const auto& [repo, failing] : _failing)
    if (failing.parked) now.parked.push_back({repo, failing.why});
  dannan::contract::Lock lock(_mutex);
  _standing = std::move(now);
}

MaintenanceStanding MaintenanceSchedule::standing() const {
  dannan::contract::Lock lock(_mutex);
  return _standing;
}

}  // namespace ilmarinen::repo
