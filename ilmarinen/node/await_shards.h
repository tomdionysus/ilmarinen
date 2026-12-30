//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A node's wait for the cluster's shard count (design 4.2), which
// `ilmarinend init` writes once to the directory. A node started before init,
// or one joining whose directory has no head here yet, cannot open the
// repositories' shard spaces until the count is there. It waits on two of
// Dagda's notices for the directory's space: the change
// notice (Heads::watch), when this node's head moves; and the caught-up
// notice (Heads::watch_caught_up), each time this node falls behind its
// peers or catches up with them, on which it first takes the peers' heads (a
// converged read): a node's first head moves no head it had, so only this
// notice tells of it. Then it reads the count again. Both watches are placed before the first read, so a count
// arriving between them is not missed.
//
// A read that could not happen (not finished) is tried again by the wait
// itself, since on a quiet cluster no notice may ever come (law 4, discipline
// 2): after `retry.first` on `after`'s timer, doubling at each failure in a
// row, never past `retry.longest`, for as long as the node waits; it never
// parks. The ceiling is its budget: at most one read per `retry.longest`. A
// finished read starts the back-off over; one that finds no count (not
// initialised) waits for init's notice and asks no retry. One retry is
// pending at a time. A failure counts whoever started the read: one a notice
// started that fails while a retry is pending doubles the next pause and
// leaves the pending timer where it is. The operator's actions are stop and
// `ilmarinend init`.
//
// `found` is told the count once; `waiting` is told why not after each read
// that finds none (not initialised yet, or the read could not happen, with
// the attempt's number in the row and the wait before the next). At
// most one read is in flight; a notice during a read reads again after it,
// converging first if either asked to.
//
// Contract. Every callback is posted to `executor`, never called inline.
// stop() withdraws the watches and is a barrier (node/stop_barrier.h), as the
// caught-up gate's is (node/caught_up_gate.h): after it nothing more is told
// and nothing the wait was handed is called. Called from one of the wait's own
// callbacks it waits for nothing. Thread-safe.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/sched/work.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/limit/call_limit.h"
#include "ilmarinen/node/caught_up_gate.h"
#include "ilmarinen/node/stop_barrier.h"

namespace ilmarinen::node {

class AwaitShards : public std::enable_shared_from_this<AwaitShards> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  using Found = std::function<void(uint32_t shards)>;
  // Runs `fn` once `delay` has passed on the node's time; never inline.
  using After = std::function<void(std::chrono::milliseconds delay, std::function<void()> fn)>;
  // The back-off of a read that could not happen (the header).
  struct Retry {
    std::chrono::milliseconds first{1000};
    std::chrono::milliseconds longest{60000};
  };
  using Waiting = std::function<void(std::string why)>;
  // Reads the shard count from the directory (directory::Directory::shards).
  using Count = std::function<void(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                                   std::function<void(directory::Found<directory::Shards>)> done)>;

  // Starts the wait; `space` is the directory's, and each read, the
  // peers' heads and the count together, is bounded by one `deadline` measured on
  // `time`; a read that could not happen is tried again on `after` by `retry`.
  // `heads` and `time` outlive it, and `executor` outlives the watch. Throws
  // std::runtime_error when Dagda refuses the watch, std::invalid_argument
  // when `retry.first` is not positive or `retry.longest` is shorter.
  static std::shared_ptr<AwaitShards> start(GateHeads& heads, dagda::heads::SpaceId space, Count count, const dannan::contract::TimeSource& time,
                                            std::chrono::milliseconds deadline, After after, Retry retry, boost::asio::any_io_executor executor,
                                            Waiting waiting, Found found);

  void stop();
  // Whether stop() is waiting for a body of the wait's now.
  bool stop_waits() const { return _barrier.waiting(); }

  // Use start().
  AwaitShards(GateHeads& heads, dagda::heads::SpaceId space, Count count, const dannan::contract::TimeSource& time, std::chrono::milliseconds deadline,
              After after, Retry retry, boost::asio::any_io_executor executor, Waiting waiting, Found found);

 private:
  void read(bool converge);
  void count(limit::CallLimit limit);
  void counted(const directory::Found<directory::Shards>& got);
  // The retry's timer has fired: the next read.
  void retried();
  // Marks the wait over; whether its watches were placed and are now the
  // caller's to withdraw, with no lock held.
  bool end() DANNAN_REQUIRES(_mutex);
  void unwatch(uint64_t moved, uint64_t caught_up) DANNAN_EXCLUDES(_mutex);

  GateHeads& _heads;
  const dagda::heads::SpaceId _space;
  const Count _count;
  const dannan::contract::TimeSource& _time;
  const std::chrono::milliseconds _deadline;
  const After _after;
  const Retry _retry;
  const boost::asio::any_io_executor _executor;
  const Waiting _waiting;
  const Found _found;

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
