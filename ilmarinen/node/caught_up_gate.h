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
// The caught-up notice is edge-triggered: posted once the holders have been
// asked, then only when `caught_up` flips. A read that could not happen
// after a notice that counts would otherwise wait for a notice that may
// never come, so the gate asks again itself: a fresh caught-up query (Freshness::fresh, bounded by
// `deadline`), whose answer is taken as a notice and read after. A fresh
// query that cannot be answered (the space not open here, the node
// stopping) asks nothing more: the space waits for its next notice or moved
// head (Heads::watch), and the report says so. Each ask follows the end of
// the read before it, after a wait (discipline 2): a read that fails fast
// while its space stays caught up would otherwise ask at round-trip pace of
// a peer already in trouble. The first wait is the failed read's own time,
// a round trip (at least 1 ms); each further failure in a row doubles it,
// never past `backoff_most`; a finished read starts it over. The wait is
// `after`'s timer, never a sleep. `waiting` is told why after each notice or
// read that leaves a space short, and `note` each notice and each read's
// result, a failed read with its count in a row and as a warning from the
// third, so a stuck space is never silent. A gate whose spaces neither notice nor read would
// otherwise wait in silence, so it reports: each `report` while short,
// `waiting` is told how many spaces are short and, for each by its name,
// where it stands (no notice yet, behind, not askable, or taking its peers'
// heads), with the generation and peer counts its last notice gave, the
// notices it has had and how long since the last. The report only says; it retries nothing and changes no answer. Readiness is
// control (law 1): a node kept out of service says why, by its report time.
//
// Contract. Every callback is posted to `executor`, never called inline.
// stop() withdraws the watches and is a barrier (node/stop_barrier.h): it waits
// for a notice, timer or completion of the gate's running on another thread,
// none of which waits itself, and after it nothing more is told and nothing
// the gate was handed is called, so `heads` may be destroyed. Called from one
// of the gate's own callbacks it waits for nothing. Watches are withdrawn with
// no lock held: Dagda's withdrawal waits for a notice in flight. Thread-safe.
// Waits: each read as Heads::read with HeadRead::converged does, and each
// fresh query as Heads::caught_up does, bounded by `deadline`.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "dagda/context.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/sched/work.h"
#include "ilmarinen/node/stop_barrier.h"

namespace ilmarinen::node {

// What the gate, and the wait for the shard count (node/await_shards.h), ask
// of Dagda's heads (dagda::Context::Heads), as a port so a
// test can stand in a store whose read fails and whose notice does not come
// again. Each operation carries the contract of the Heads member it names.
class GateHeads {
 public:
  virtual ~GateHeads() = default;
  virtual dagda::HeadWatch watch(const dagda::heads::SpaceId& space, boost::asio::any_io_executor executor,
                                 std::function<void(dagda::heads::HeadMoved)> notice) = 0;
  virtual void unwatch(const dagda::heads::SpaceId& space, uint64_t token) = 0;
  virtual dagda::CaughtUpWatch watch_caught_up(const dagda::heads::SpaceId& space, boost::asio::any_io_executor executor,
                                               std::function<void(dagda::CaughtUp)> notice) = 0;
  virtual void unwatch_caught_up(const dagda::heads::SpaceId& space, uint64_t token) = 0;
  virtual void caught_up(const dagda::heads::SpaceId& space, dagda::heads::Freshness freshness, std::chrono::milliseconds deadline,
                         boost::asio::any_io_executor executor, std::function<void(dagda::CaughtUp)> done) = 0;
  virtual void read(const dagda::heads::SpaceId& space, dagda::HeadRead how, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                    std::function<void(dagda::HeadReadEvidence)> done) = 0;
};

// The port over a node's dagda::Context, which outlives it.
class DagdaGateHeads final : public GateHeads {
 public:
  explicit DagdaGateHeads(dagda::Context& context) : _context(context) {}
  dagda::HeadWatch watch(const dagda::heads::SpaceId& space, boost::asio::any_io_executor executor,
                         std::function<void(dagda::heads::HeadMoved)> notice) override;
  void unwatch(const dagda::heads::SpaceId& space, uint64_t token) override;
  dagda::CaughtUpWatch watch_caught_up(const dagda::heads::SpaceId& space, boost::asio::any_io_executor executor,
                                       std::function<void(dagda::CaughtUp)> notice) override;
  void unwatch_caught_up(const dagda::heads::SpaceId& space, uint64_t token) override;
  void caught_up(const dagda::heads::SpaceId& space, dagda::heads::Freshness freshness, std::chrono::milliseconds deadline,
                 boost::asio::any_io_executor executor, std::function<void(dagda::CaughtUp)> done) override;
  void read(const dagda::heads::SpaceId& space, dagda::HeadRead how, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
            std::function<void(dagda::HeadReadEvidence)> done) override;

 private:
  dagda::Context& _context;
};

class CaughtUpGate : public std::enable_shared_from_this<CaughtUpGate> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  using Waiting = std::function<void(std::string why)>;
  enum class Level { info, warn };
  using Note = std::function<void(Level level, std::string what)>;
  using Ready = std::function<void()>;
  // The time source's one-shot timer: runs `fn` once `delay` has passed.
  using After = std::function<void(std::chrono::milliseconds delay, std::function<void()> fn)>;
  // The time source's steady time.
  using Now = std::function<dannan::contract::TimePoint()>;

  // Starts the gate over `spaces`, each open on this node and named by the
  // same place in `names`; each read is bounded by `deadline`, a gate still
  // short reports each `report`, and a fresh ask waits at most `backoff_most`. `heads` outlives it, and `executor`
  // and `after`'s timers outlive the watches. Throws std::runtime_error when
  // Dagda refuses a watch, and std::invalid_argument for no spaces, a name
  // count that is not the space count, or a report or back-off time that is
  // not positive.
  static std::shared_ptr<CaughtUpGate> start(GateHeads& heads, std::vector<dagda::heads::SpaceId> spaces, std::vector<std::string> names,
                                             std::chrono::milliseconds deadline, After after, Now now, std::chrono::milliseconds report,
                                             std::chrono::milliseconds backoff_most, boost::asio::any_io_executor executor, Waiting waiting, Note note,
                                             Ready ready);

  void stop();
  // Whether stop() is waiting for a body of the gate's now.
  bool stop_waits() const { return _barrier.waiting(); }

  // Use start().
  CaughtUpGate(GateHeads& heads, std::vector<dagda::heads::SpaceId> spaces, std::vector<std::string> names, std::chrono::milliseconds deadline, After after,
               Now now, std::chrono::milliseconds report, std::chrono::milliseconds backoff_most, boost::asio::any_io_executor executor, Waiting waiting,
               Note note, Ready ready);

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
    // Notices since the gate started, and when the last came.
    uint64_t notices = 0;
    dannan::contract::TimePoint last_notice{};
    // A fresh caught-up query is waited for or out.
    bool asking = false;
    // Reads in a row that did not finish, and the wait before the last ask.
    uint64_t failures = 0;
    std::chrono::milliseconds pause{0};
  };

  void noticed(size_t at, const dagda::CaughtUp& answer);
  void read(size_t at);
  void arm_ask(size_t at, std::chrono::milliseconds wait);
  void ask(size_t at);
  // The completions of a read and of a fresh ask.
  void read_done(size_t at, bool counts, dannan::contract::TimePoint began, const dagda::HeadReadEvidence& got);
  void asked(size_t at, const dagda::CaughtUp& answer);
  // The watches placed, taken from the gate's keeping to be withdrawn.
  struct Watch {
    size_t at = 0;
    bool caught_up = false;
    uint64_t token = 0;
  };
  std::vector<Watch> take_watches() DANNAN_REQUIRES(_mutex);
  void unwatch(const std::vector<Watch>& watches) DANNAN_EXCLUDES(_mutex);
  // Keeps a watch just placed, or withdraws it when the gate is over already.
  void keep(const Watch& watch) DANNAN_EXCLUDES(_mutex);
  void arm_report();
  void report();

  GateHeads& _heads;
  const std::vector<dagda::heads::SpaceId> _ids;
  const std::vector<std::string> _names;
  const std::chrono::milliseconds _deadline;
  const After _after;
  const Now _now;
  const std::chrono::milliseconds _report;
  const std::chrono::milliseconds _backoff_most;
  const boost::asio::any_io_executor _executor;
  const Waiting _waiting;
  const Note _note;
  const Ready _ready;

  // Every body something else calls runs through it.
  StopBarrier _barrier;
  dannan::contract::Mutex _mutex;
  std::vector<Space> _spaces DANNAN_GUARDED_BY(_mutex);
  size_t _counted DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _reports DANNAN_GUARDED_BY(_mutex) = 0;
  bool _over DANNAN_GUARDED_BY(_mutex) = false;
};

}  // namespace ilmarinen::node
