//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A node's gate into service (design 4.5): the load balancer is told this
// node is ready only once it can serve every repository as its peers would.
// A space open here may not have caught up with its peers, or decoded the
// head it caught up to, so a fetch answered at once could be refused. The
// gate waits, per space, on Dagda's caught-up notice (Heads::watch_caught_up),
// which is posted once the space's holders have been asked and again each
// time the answer changes. On each notice it takes the peers' heads (a
// converged read, which also decodes the head reached). A space counts once
// such a read finishes after a notice that is caught up, or that is behind no
// peer it hears: a node alone, or cut off from its peers, serves what it has
// (design 4.4, 4.5; no node is special), and a space no peer holds is caught
// up. Once every space counts, `ready` is told, once, and the watches are
// withdrawn: falling behind later is a load's own question (repo/snapshot.h),
// never a reason to leave service.
//
// No retry timer: a read that could not happen is tried again on the space's
// next notice, caught-up or a head moved (Heads::watch), with the newest
// caught-up answer. `waiting` is told why after each notice or read that
// leaves a space short. A gate whose spaces neither notice nor read would
// otherwise wait in silence, so it reports: each `report` while short,
// `waiting` is told how many spaces are short and, for each by its name,
// where it stands (no notice yet, behind, not askable, or taking its peers'
// heads), with the generation and peer counts its last notice gave. The
// report only says; it retries nothing and changes no answer. Readiness is
// control (law 1): a node kept out of service says why, by its report time.
//
// Contract. Every callback is posted to `executor`, never called inline.
// stop() withdraws the watches; after it nothing more is told. Thread-safe.
// Waits: each read as Heads::read with HeadRead::converged does, bounded by
// `deadline`.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "dagda/context.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/sched/work.h"

namespace ilmarinen::node {

class CaughtUpGate : public std::enable_shared_from_this<CaughtUpGate> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  using Waiting = std::function<void(std::string why)>;
  using Ready = std::function<void()>;
  // The time source's one-shot timer: runs `fn` once `delay` has passed.
  using After = std::function<void(std::chrono::milliseconds delay, std::function<void()> fn)>;

  // Starts the gate over `spaces`, each open on this node and named by the
  // same place in `names`; each read is bounded by `deadline`, and a gate
  // still short reports each `report`. `context` outlives it, and `executor`
  // and `after`'s timers outlive the watches. Throws std::runtime_error when
  // Dagda refuses a watch, and std::invalid_argument for no spaces, a name
  // count that is not the space count, or a report time that is not positive.
  static std::shared_ptr<CaughtUpGate> start(dagda::Context& context, std::vector<dagda::heads::SpaceId> spaces, std::vector<std::string> names,
                                             std::chrono::milliseconds deadline, After after, std::chrono::milliseconds report,
                                             boost::asio::any_io_executor executor, Waiting waiting, Ready ready);

  void stop();

  // Use start().
  CaughtUpGate(dagda::Context& context, std::vector<dagda::heads::SpaceId> spaces, std::vector<std::string> names, std::chrono::milliseconds deadline,
               After after, std::chrono::milliseconds report, boost::asio::any_io_executor executor, Waiting waiting, Ready ready);

 private:
  struct Space {
    bool moved_watched = false;
    uint64_t moved_token = 0;
    bool caught_up_watched = false;
    uint64_t caught_up_token = 0;
    // The newest caught-up notice: a read after it counts.
    bool counts = false;
    bool counted = false;
    bool reading = false;
    // A notice came during a read: read again after it.
    bool again = false;
    // What the newest notice said, for the report.
    bool noticed = false;
    bool notice_finished = false;
    uint64_t generation = 0;
    size_t peers_compared = 0;
    size_t behind = 0;
    size_t unheard = 0;
    std::string why;
    // The last read finished, and why not when it did not.
    std::string read_why;
  };

  void noticed(size_t at, const dagda::CaughtUp& answer);
  void read(size_t at);
  void unwatch() DANNAN_REQUIRES(_mutex);
  void arm_report();
  void report();

  dagda::Context& _context;
  const std::vector<dagda::heads::SpaceId> _ids;
  const std::vector<std::string> _names;
  const std::chrono::milliseconds _deadline;
  const After _after;
  const std::chrono::milliseconds _report;
  const boost::asio::any_io_executor _executor;
  const Waiting _waiting;
  const Ready _ready;

  dannan::contract::Mutex _mutex;
  std::vector<Space> _spaces DANNAN_GUARDED_BY(_mutex);
  size_t _counted DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _reports DANNAN_GUARDED_BY(_mutex) = 0;
  bool _over DANNAN_GUARDED_BY(_mutex) = false;
};

}  // namespace ilmarinen::node
