//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A node's view of the cluster-wide settings
// (TODO/2027-01-01-cluster-settings.md, "The snapshot"): the six, read from
// the directory (directory::Directory::settings) and read again whenever
// the directory's space may have changed, by the directory watch
// (node/directory_watch.h), until stopped. What it holds is one immutable
// snapshot, replaced whole: current() gives it, never waits, and gives the
// defaults until the first read finishes. A read that could not happen, or
// that found a register no setting of this build's holds or a value its
// setting refuses, keeps the last good snapshot and is told to `trouble`
// with its attempt and the wait before the next; the watch tries it again
// at doubling waits (law 4, discipline 2). `ready` is told once, at the
// first finished read: a node serves only after it, so that it never serves
// git's defaults over a smaller limit set cluster-wide.
//
// Contract. Every callback is posted to `executor`, never called inline.
// stop() withdraws the watches and is a barrier: after it nothing more is
// told and nothing it was handed is called. current() is thread-safe and
// may be called after stop(). Thread-safe.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <string>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/sched/work.h"
#include "ilmarinen/directory/cluster_settings.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/node/caught_up_gate.h"
#include "ilmarinen/node/directory_watch.h"

namespace ilmarinen::node {

class ClusterSettings {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  using Values = std::shared_ptr<const directory::ClusterValues>;
  using Set = std::map<std::string, directory::SettingValue>;
  // Reads the settings set (directory::Directory::settings).
  using Read = std::function<void(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(directory::Found<Set>)> done)>;
  using Trouble = std::function<void(std::string why)>;
  using Ready = std::function<void()>;

  // Starts the watch, as DirectoryWatch::start says; `space` is the
  // directory's. Throws as it does.
  static std::shared_ptr<ClusterSettings> start(GateHeads& heads, dagda::heads::SpaceId space, Read read, const dannan::contract::TimeSource& time,
                                                std::chrono::milliseconds deadline, DirectoryWatch::After after, DirectoryWatch::Retry retry,
                                                boost::asio::any_io_executor executor, Trouble trouble, Ready ready);

  // The snapshot: the defaults before the first finished read.
  Values current() const;
  void stop();
  // Whether stop() is waiting for a body of the watch's now.
  bool stop_waits() const;

  // What the watch's closures and current() share.
  struct Held {
    dannan::contract::Mutex mutex;
    Values values DANNAN_GUARDED_BY(mutex);
  };

  // Use start().
  ClusterSettings(std::shared_ptr<Held> held, std::shared_ptr<DirectoryWatch> watch) : _held(std::move(held)), _watch(std::move(watch)) {}

 private:
  const std::shared_ptr<Held> _held;
  const std::shared_ptr<DirectoryWatch> _watch;
};

}  // namespace ilmarinen::node
