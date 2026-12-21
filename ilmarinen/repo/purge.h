//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The purge of deleted repositories (TODO/2026-12-14-ilm.md, "Changing and
// deleting a repository"). Deleting a repository takes it out of the
// directory and leaves a marker; this removes what it held: its meta, every
// entry of its shard (refs, packs, indexes, Git LFS objects) and the access
// given to it. Dagda frees the bytes once nothing names them.
//
// A repository is purged only by its marker, read first: with none, nothing
// is touched, so no id given here can harm a repository that stands. The
// marker stays for `deletion_window_ns` after the deletion, since the other
// side of a split may bring back an entry, or the directory's own record,
// which the next purge then removes; past the window, a purge that finds
// nothing left forgets the marker.
//
// Every node runs its own and none holds a lease: each commit is a deletion,
// which two nodes may both make, and one that finds nothing to delete is
// refused with nothing written.
//
// This is speculative work (docs/principles-and-laws.md, "The classes of
// work"): nobody waits for it, and it runs one step at a time, one repository
// at a time, so it never delays a client (law 2). It is asked for after a
// deletion (ask) and when the node starts (start), never on a timer
// (discipline 2). Repositories asked for meanwhile wait, each once, at most
// `waiting`; past that, every marker is read instead, so none is lost and
// nothing grows (discipline 5). A purge that fails is logged and passed over,
// and the next ask reads every marker again.
//
// Contract. start() and ask() return at once, and stop() is a barrier; each
// step has the deadline `step`. Everything runs on one strand of the executor given, where
// all its state is, so it takes no lock; what it was given outlives its work.
// Thread-safe; kept alive by the work it starts.

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/strand.hpp>
#include <chrono>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>

#include "dannan/contract/time_source.h"
#include "dannan/sched/work.h"
#include "dannan/status/log.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/node/stop_barrier.h"
#include "ilmarinen/repo/repositories.h"

namespace ilmarinen::repo {

struct PurgeOptions {
  // Each read and each commit: a bound, not an expectation.
  std::chrono::milliseconds step{60000};
  // Markers, entries or accesses read, and deleted, at a time; at most
  // operations_max.
  size_t page = 1000;
  // Repositories waiting on this node.
  size_t waiting = 1024;
};

class Purge : public std::enable_shared_from_this<Purge> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  // `wall` outlives its work. Throws std::invalid_argument for a step that is
  // not positive, a page of none or past operations_max, or no room to wait.
  Purge(std::shared_ptr<const directory::Directory> directory, std::shared_ptr<const Repositories> repositories, const dannan::contract::WallClock& wall,
        boost::asio::any_io_executor executor, dannan::status::ScopedLogger log, PurgeOptions options = {});

  // Purges every repository marked deleted.
  void start();
  // Purges `repo`, if it is marked deleted.
  void ask(const RepoId& repo);
  // Before the store under it stops; a later ask does nothing.
  // A barrier (node/stop_barrier.h): nothing more is begun once it returns, and what it was
  // given may be destroyed. Waits for a body in flight on another thread, which
  // waits on nothing; called with no lock held that a body takes.
  void stop() {
    _barrier.close();
    _barrier.wait();
  }
  // Whether stop() is waiting for a body now: a test's seam.
  bool stop_waits() const { return _barrier.waiting(); }
  // Whether nothing asked for is left to do.
  bool idle() const noexcept { return _arriving == 0 && !_running; }

 private:
  // One repository's purge.
  struct One {
    RepoId repo;
    std::optional<directory::Entry<directory::DeletedRepo>> marker;
    // Something was there to remove.
    bool found = false;
    // A step could not happen that the others need not wait for.
    bool short_of = false;
  };
  using Work = std::shared_ptr<One>;

  // Runs `body`, a step's answer taken; stopped, the work ends there instead.
  template <class Body>
  void go_on(Body&& body) {
    if (!_barrier.run(std::forward<Body>(body))) _running = false;
  }
  // Runs `take` on the strand, then goes on if at rest.
  void arrive(std::function<void()> take);
  void next();
  void read_markers();
  void purge(const RepoId& repo);
  void converge(Work one);
  void record(Work one);
  void meta(Work one);
  void entries(Work one, std::optional<std::string> from);
  void accesses(Work one, std::optional<std::string> from);
  void forget(Work one);
  // Every marker is owed a reading at the next ask, and why is logged.
  void fell_short(const std::string& what, const std::string& why);
  void give_up(const Work& one, const std::string& why);

  const std::shared_ptr<const directory::Directory> _directory;
  const std::shared_ptr<const Repositories> _repositories;
  const dannan::contract::WallClock& _wall;
  const boost::asio::strand<boost::asio::any_io_executor> _strand;
  const dannan::status::ScopedLogger _log;
  const PurgeOptions _options;

  node::StopBarrier _barrier;
  // Asks not yet on the strand, and whether it is at work: set before an ask
  // is counted off, so idle() never misses one.
  std::atomic<size_t> _arriving = 0;
  std::atomic<bool> _running = false;

  // All below is the strand's alone. In the order asked for; `_queued` holds
  // each once.
  std::deque<RepoId> _order;
  std::set<RepoId> _queued;
  // A reading of every marker: the page in hand, and where the next begins.
  bool _reading = false;
  std::deque<RepoId> _page;
  std::optional<std::string> _after;
  // A reading owed, and one owed at the next ask.
  bool _all = false;
  bool _short = false;
};

}  // namespace ilmarinen::repo
