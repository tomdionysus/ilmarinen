//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A node's watch on a register read of the directory's space: it reads, and
// reads again whenever the space may have changed, until the read says it is
// over or the watch is stopped. It waits on two of Dagda's notices for the
// space: the change notice (Heads::watch), when this node's head moves; and
// the caught-up notice (Heads::watch_caught_up), each time this node falls
// behind its peers or catches up with them, on which it first takes the
// peers' heads (a converged read): a node's first head moves no head it had,
// so only this notice tells of it. Both watches are placed before the first
// read, so a change between them is not missed. The shard wait
// (node/await_shards.h) and the cluster settings (node/cluster_settings.h)
// are its two uses.
//
// A read that could not happen (not finished) is tried again by the watch
// itself, since on a quiet cluster no notice may ever come (law 4,
// discipline 2): after `retry.first` on `after`'s timer, doubling at each
// failure in a row, never past `retry.longest`, for as long as it watches;
// it never parks. The ceiling is its budget: at most one read per
// `retry.longest`. A finished read starts the back-off over and asks no
// retry: the next change is a notice. One retry is pending at a time. A
// failure counts whoever started the read: one a notice started that fails
// while a retry is pending doubles the next pause and leaves the pending
// timer where it is.
//
// `told` is told each read's outcome: for one that could not happen, with
// the attempt's number in the row and the wait before the next; for one that
// is over, after the watches are withdrawn. At most one read is in flight; a
// notice during a read reads again after it, converging first if either
// asked to.
//
// Contract. Every callback is posted to `executor`, never called inline.
// stop() withdraws the watches and is a barrier (node/stop_barrier.h), as the
// caught-up gate's is (node/caught_up_gate.h): after it nothing more is told
// and nothing the watch was handed is called. Called from one of the watch's
// own callbacks it waits for nothing. Thread-safe.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/sched/work.h"
#include "ilmarinen/limit/call_limit.h"
#include "ilmarinen/node/caught_up_gate.h"
#include "ilmarinen/node/stop_barrier.h"

namespace ilmarinen::node {

class DirectoryWatch : public std::enable_shared_from_this<DirectoryWatch> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  // What one read found: whether it happened, and if it did, whether the
  // watch is over; why not, when it did not.
  struct Outcome {
    bool finished = false;
    bool over = false;
    std::string why;
  };
  using Read = std::function<void(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Outcome)> done)>;
  using Told = std::function<void(const Outcome& outcome, uint32_t attempt, std::chrono::milliseconds next)>;
  // Runs `fn` once `delay` has passed on the node's time; never inline.
  using After = std::function<void(std::chrono::milliseconds delay, std::function<void()> fn)>;
  // The back-off of a read that could not happen (the header).
  struct Retry {
    std::chrono::milliseconds first{1000};
    std::chrono::milliseconds longest{60000};
  };

  // Starts the watch on `space`, the directory's; each read, the peers'
  // heads and `read` together, is bounded by one `deadline` measured on
  // `time`; a read that could not happen is tried again on `after` by
  // `retry`. `what` names the read in what is thrown. `heads` and `time`
  // outlive it, and `executor` outlives the watch. Throws std::runtime_error
  // when Dagda refuses a watch, std::invalid_argument when `retry.first` is
  // not positive or `retry.longest` is shorter.
  static std::shared_ptr<DirectoryWatch> start(const std::string& what, GateHeads& heads, dagda::heads::SpaceId space, Read read,
                                               const dannan::contract::TimeSource& time, std::chrono::milliseconds deadline, After after, Retry retry,
                                               boost::asio::any_io_executor executor, Told told);

  void stop();
  // Whether stop() is waiting for a body of the watch's now.
  bool stop_waits() const { return _barrier.waiting(); }

  // Use start().
  DirectoryWatch(GateHeads& heads, dagda::heads::SpaceId space, Read read, const dannan::contract::TimeSource& time, std::chrono::milliseconds deadline,
                 After after, Retry retry, boost::asio::any_io_executor executor, Told told);

 private:
  void read(bool converge);
  void run_read(limit::CallLimit limit);
  void answered(const Outcome& got);
  // The retry's timer has fired: the next read.
  void retried();
  // Marks the watch over; whether its watches were placed and are now the
  // caller's to withdraw, with no lock held.
  bool end() DANNAN_REQUIRES(_mutex);
  void unwatch(uint64_t moved, uint64_t caught_up) DANNAN_EXCLUDES(_mutex);

  GateHeads& _heads;
  const dagda::heads::SpaceId _space;
  const Read _read;
  const dannan::contract::TimeSource& _time;
  const std::chrono::milliseconds _deadline;
  const After _after;
  const Retry _retry;
  const boost::asio::any_io_executor _executor;
  const Told _told;

  // Every body something else calls runs through it.
  StopBarrier _barrier;
  dannan::contract::Mutex _mutex;
  bool _watching DANNAN_GUARDED_BY(_mutex) = false;
  uint64_t _token DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _caught_up_token DANNAN_GUARDED_BY(_mutex) = 0;
  bool _reading DANNAN_GUARDED_BY(_mutex) = false;
  bool _again DANNAN_GUARDED_BY(_mutex) = false;
  bool _again_converge DANNAN_GUARDED_BY(_mutex) = false;
  bool _over DANNAN_GUARDED_BY(_mutex) = false;
  // Reads that could not happen, in a row, and the wait the last one set.
  uint32_t _failures DANNAN_GUARDED_BY(_mutex) = 0;
  std::chrono::milliseconds _pause DANNAN_GUARDED_BY(_mutex){0};
  // One retry pending at a time, due at _retry_at.
  bool _retrying DANNAN_GUARDED_BY(_mutex) = false;
  dannan::contract::TimePoint _retry_at DANNAN_GUARDED_BY(_mutex){};
};

}  // namespace ilmarinen::node
