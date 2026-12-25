//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// When this node maintains which repository (TODO/2026-12-25-owed-maintenance.md);
// repo/maintenance.h is how. Maintenance owed is never lost: the repositories'
// own records say what is owed (Maintenance::owed), so besides what a push or a
// fetch asks for, every repository is walked and tested, and one found owed is
// maintained.
//
// It walks when started, which is once this node has its peers' heads
// (node/caught_up_gate.h); as soon as it can after more repositories were asked
// for than may wait; and within `daily` of its last walk's end, which is how
// work left by a node that stopped for good is found. A walk begins at this
// node's own place in the order of ids and wraps round, so nodes started
// together do not all ask for the same leases. A page that cannot be read is
// tried again after a wait that doubles from `page_first` to `page_most`.
//
// A run that ended short, one that found the lease held by another node and
// one that wanted spool space are tried again after `first`, doubling, `tries`
// runs in all; each such try first tests whether anything is still owed. Then
// the repository is parked: named with its reason (standing()) and left to the
// next walk. A push asks at once and forgets what failed before it; a fetch
// changes nothing for one that waits to be tried again or is parked.
//
// This is speculative work (docs/principles-and-laws.md, "The classes of
// work"): one repository at a time on this node, those asked for and the walk
// taking turns, so neither keeps the other from running (law 2). What it holds
// is bounded: `waiting` repositories asked for, as many to be tried again,
// `parked` parked and one page of the walk; past a bound, the walk finds the
// rest (discipline 5).
//
// Contract. Every call but stop() returns at once; stop() is a barrier.
// Everything runs on one strand of the executor given, where all its state is
// but what standing() reads. Thread-safe; work in flight keeps it alive, and a
// timer does not.

#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/strand.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "dannan/sched/work.h"
#include "dannan/status/log.h"
#include "ilmarinen/node/stop_barrier.h"
#include "ilmarinen/repo/maintenance.h"
#include "ilmarinen/repo/records.h"

namespace ilmarinen::repo {

struct MaintenanceScheduleOptions {
  // Repositories asked for and waiting; as many again may wait to be tried
  // again. Past it a walk is made instead.
  size_t waiting = 1024;
  // Parked repositories named; more are only logged.
  size_t parked = 1024;
  // Runs before a repository is parked, and the wait after the first.
  size_t tries = 5;
  std::chrono::milliseconds first{std::chrono::minutes(1)};
  // The longest from one walk's end to the next walk, as git's own scheduled
  // maintenance has a daily run.
  std::chrono::milliseconds daily{std::chrono::hours(24)};
  // The waits after a page that could not be read.
  std::chrono::milliseconds page_first{1000};
  std::chrono::milliseconds page_most{60000};
};

// One page of repositories' ids, in order.
struct RepoPage {
  bool finished = false;
  std::vector<RepoId> repos;
  // Whether it reached the last; when not, where the next begins.
  bool complete = false;
  std::optional<RepoId> next;
  std::string why;
};

// A repository no longer tried but by a walk or a push, and its last reason.
struct Parked {
  RepoId repo;
  std::string why;
};

struct MaintenanceStanding {
  // Repositories waiting to be tried again.
  size_t retrying = 0;
  std::vector<Parked> parked;
};

class MaintenanceSchedule : public std::enable_shared_from_this<MaintenanceSchedule> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  // Each answers once, on `executor`, never inline. Maintenance::maintain and
  // Maintenance::owed on this node's repositories, and a page of the
  // repositories after `after`.
  using Run = std::function<void(const RepoId& repo, boost::asio::any_io_executor executor, std::function<void(Maintained)> done)>;
  using Test = std::function<void(const RepoId& repo, boost::asio::any_io_executor executor, std::function<void(MaintenanceOwed)> done)>;
  using Page = std::function<void(std::optional<RepoId> after, boost::asio::any_io_executor executor, std::function<void(RepoPage)> done)>;
  // The time source's one-shot timer: runs `fn` once `delay` has passed.
  using After = std::function<void(std::chrono::milliseconds delay, std::function<void()> fn)>;

  // `place` is where this node's walks begin. Throws std::invalid_argument for
  // no room to wait or to park, no tries, a wait that is not positive, or a
  // longest page wait shorter than the first.
  MaintenanceSchedule(Run run, Test test, Page page, After after, const RepoId& place, boost::asio::any_io_executor executor, dannan::status::ScopedLogger log,
                      MaintenanceScheduleOptions options = {});

  // Called once, when this node has its peers' heads: the first walk.
  void start();
  // A push to `repo` was committed.
  void after_push(const RepoId& repo);
  // A fetch found `repo`'s indexes behind its packs.
  void after_fetch(const RepoId& repo);
  // Before Maintenance is drained or stopped, so that a run it ends is not
  // taken for one that failed. A barrier (node/stop_barrier.h): nothing more is
  // begun once it returns, and what this was given may be destroyed. Waits for
  // a body in flight on another thread, which waits on nothing; called with no
  // lock held that a body takes.
  void stop() {
    _barrier.close();
    _barrier.wait();
  }
  // Whether stop() is waiting for a body now: a test's seam.
  bool stop_waits() const { return _barrier.waiting(); }

  // What waits to be tried again and what is parked, as last known; waits on
  // nothing.
  MaintenanceStanding standing() const;

 private:
  struct Failing {
    // Runs that failed since the last that did not, or the last push.
    size_t tries = 0;
    bool parked = false;
    std::string why;
    // Which wait this is: a timer of an earlier one does nothing.
    uint64_t wait = 0;
  };

  // Runs `body` on the strand, unless stopped.
  void arrive(std::function<void()> body);
  // Asked for by a client; past the bound, a walk is owed instead.
  void ask(const RepoId& repo);
  void next();
  void step_walk();
  void read_page();
  void paged(RepoPage page);
  void end_walk();
  void test(const RepoId& repo);
  void run(const RepoId& repo);
  void ran(const RepoId& repo, const Maintained& maintained);
  void fell_short(const RepoId& repo, const std::string& why);
  void park(const RepoId& repo, Failing& failing);
  void forget(const RepoId& repo);
  // What standing() reads, brought up to `_failing`.
  void publish();

  const Run _run;
  const Test _test;
  const Page _page;
  const After _later;
  const RepoId _place;
  const boost::asio::strand<boost::asio::any_io_executor> _strand;
  const dannan::status::ScopedLogger _log;
  const MaintenanceScheduleOptions _options;

  node::StopBarrier _barrier;

  mutable dannan::contract::Mutex _mutex;
  MaintenanceStanding _standing DANNAN_GUARDED_BY(_mutex);

  // All below is the strand's alone. One repository, or one page, is in hand.
  bool _busy = false;
  // In the order asked for; `_queued` holds each once, and whether to test it
  // before it is run: a client's ask is not, a try again is.
  std::deque<RepoId> _order;
  std::map<RepoId, bool> _queued;
  std::map<RepoId, Failing> _failing;
  size_t _retrying = 0;
  size_t _parked = 0;
  uint64_t _waits = 0;

  bool _started = false;
  bool _walk_owed = false;
  bool _walking = false;
  // The walk is in its second half, from the first id to `_place`.
  bool _wrapped = false;
  // The page in hand was the last of its half.
  bool _half_read = false;
  std::deque<RepoId> _found;
  std::optional<RepoId> _after;
  // The wait before the last try of a page again, zero when it passed, and
  // whether one is waited out now.
  std::chrono::milliseconds _pause{0};
  bool _pausing = false;
  bool _daily_armed = false;
  // Whose turn it is when both have work.
  bool _walks_turn = false;
};

}  // namespace ilmarinen::repo
