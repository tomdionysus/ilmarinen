//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The walk that indexes every owner's SSH keys, tokens and repositories
// (Directory::index_owned), page by page, once in this node's life. A build
// before 0.1.2 wrote keys and tokens with no index entry, and one before 0.2.0
// repositories, so until the walk
// is done this node cannot say that a user's list is whole, and done() is
// what the lists wait for.
//
// It is started once this node has its peers' heads (node/caught_up_gate.h):
// a walk before that could miss what they hold. Each node makes its own, and
// two may write the same entry, which is the same entry.
//
// Speculative work (docs/principles-and-laws.md, "The classes of work"): one
// page at a time, so it never delays a client (law 2). A page that fails is
// tried again after a wait that doubles from `first` to at most `most`, for
// as long as it fails, since nothing else comes to say that it would now pass
// (discipline 2); it goes on from that page, not from the start.
//
// Contract. start() returns at once; stop() is a barrier. Everything runs on
// one strand of the executor given, where all its state is, so it takes no
// lock. Thread-safe; a page in flight keeps it alive, and a wait to try again
// does not.

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/strand.hpp>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "dannan/sched/work.h"
#include "dannan/status/log.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/node/stop_barrier.h"

namespace ilmarinen::directory {

struct IndexWalkOptions {
  std::chrono::milliseconds first{1000};
  std::chrono::milliseconds most{60000};
};

class IndexWalk : public std::enable_shared_from_this<IndexWalk> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  // Indexes one page of `what` after `after`, answering once on `executor`:
  // Directory::index_owned with its page size and deadline.
  using Page = std::function<void(Owned what, std::optional<std::string> after, boost::asio::any_io_executor executor, std::function<void(Indexed)> done)>;
  // The time source's one-shot timer: runs `fn` once `delay` has passed.
  using After = std::function<void(std::chrono::milliseconds delay, std::function<void()> fn)>;

  // Throws std::invalid_argument for a first wait that is not positive, or a
  // longest one shorter than it.
  IndexWalk(Page page, After after, boost::asio::any_io_executor executor, dannan::status::ScopedLogger log, IndexWalkOptions options = {});

  // Called once.
  void start();
  // Before the store under it stops.
  // A barrier (node/stop_barrier.h): no page is begun once it returns, and what it was
  // given may be destroyed. Waits for a body in flight on another thread, which
  // waits on nothing; called with no lock held that a body takes.
  void stop() {
    _barrier.close();
    _barrier.wait();
  }
  // Whether stop() is waiting for a body now: a test's seam.
  bool stop_waits() const { return _barrier.waiting(); }
  // Whether every key, token and repository has been walked.
  bool done() const noexcept { return _done; }

 private:
  void step();
  void stepped(Indexed page);

  const Page _page;
  const After _later;
  const boost::asio::strand<boost::asio::any_io_executor> _strand;
  const dannan::status::ScopedLogger _log;
  const IndexWalkOptions _options;

  node::StopBarrier _barrier;
  std::atomic<bool> _done = false;

  // All below is the strand's alone: where the walk is, and the wait before
  // the last try again, zero when the last page passed.
  Owned _what = Owned::ssh_key;
  std::optional<std::string> _after;
  std::chrono::milliseconds _pause{0};
  size_t _written = 0;
};

}  // namespace ilmarinen::directory
