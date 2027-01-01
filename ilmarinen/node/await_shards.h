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
// arriving between them is not missed. The watch, its retries and its
// barrier are node/directory_watch.h's: a read that could not happen is
// tried again at doubling waits (law 4, discipline 2); one that finds no
// count (not initialised) waits for init's notice and asks no retry. The
// operator's actions are stop and `ilmarinend init`.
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
#include <utility>

#include "dannan/contract/time_source.h"
#include "dannan/sched/work.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/node/caught_up_gate.h"
#include "ilmarinen/node/directory_watch.h"

namespace ilmarinen::node {

class AwaitShards {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  using Found = std::function<void(uint32_t shards)>;
  using After = DirectoryWatch::After;
  using Retry = DirectoryWatch::Retry;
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

  void stop() { _watch->stop(); }
  // Whether stop() is waiting for a body of the wait's now.
  bool stop_waits() const { return _watch->stop_waits(); }

  // Use start().
  explicit AwaitShards(std::shared_ptr<DirectoryWatch> watch) : _watch(std::move(watch)) {}

 private:
  const std::shared_ptr<DirectoryWatch> _watch;
};

}  // namespace ilmarinen::node
