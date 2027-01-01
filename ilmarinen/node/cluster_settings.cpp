//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/cluster_settings.h"

#include <stdexcept>
#include <string>
#include <utility>

namespace ilmarinen::node {

ClusterSettings::ClusterSettings() : _held(std::make_shared<Held>()) {
  dannan::contract::Lock lock(_held->mutex);
  _held->values = std::make_shared<const directory::ClusterValues>();
}

void ClusterSettings::start(GateHeads& heads, dagda::heads::SpaceId space, Read read, const dannan::contract::TimeSource& time,
                            std::chrono::milliseconds deadline, DirectoryWatch::After after, DirectoryWatch::Retry retry, boost::asio::any_io_executor executor,
                            Trouble trouble, Ready ready) {
  auto held = _held;
  // A finished read's values, for `told`, which the same answer calls at
  // once and only inside the watch's barrier, so nothing after stop()
  // replaces the snapshot: one read is in flight at a time.
  auto read_values = std::make_shared<Values>();
  auto watched = [read = std::move(read), read_values](std::chrono::milliseconds left, boost::asio::any_io_executor on,
                                                       std::function<void(DirectoryWatch::Outcome)> done) {
    read(left, std::move(on), [read_values, done = std::move(done)](directory::Found<Set> got) {
      DirectoryWatch::Outcome outcome{got.finished, false, std::move(got.why)};
      if (outcome.finished) {
        try {
          *read_values = std::make_shared<const directory::ClusterValues>(directory::values_of(got.value ? *got.value : Set{}));
        } catch (const std::invalid_argument& error) {
          outcome.finished = false;
          outcome.why = error.what();
        }
      }
      done(std::move(outcome));
    });
  };
  // Each finished read replaces the snapshot whole, and the first makes the
  // node ready, once; the watch never ends.
  auto told = [held, read_values, trouble = std::move(trouble), ready = std::move(ready), first = std::make_shared<bool>(true)](
                  const DirectoryWatch::Outcome& got, uint32_t attempt, std::chrono::milliseconds next) {
    if (got.finished) {
      {
        dannan::contract::Lock lock(held->mutex);
        held->values = std::exchange(*read_values, nullptr);
      }
      if (std::exchange(*first, false)) ready();
      return;
    }
    trouble("the cluster settings could not be read, the last read kept: " + got.why + " (attempt " + std::to_string(attempt) + "; next in " +
            std::to_string(next.count()) + " ms)");
  };
  auto watch = DirectoryWatch::start("the cluster settings", heads, space, std::move(watched), time, deadline, std::move(after), retry, std::move(executor),
                                     std::move(told));
  dannan::contract::Lock lock(_mutex);
  _watch = std::move(watch);
}

ClusterSettings::Values ClusterSettings::current() const {
  dannan::contract::Lock lock(_held->mutex);
  return _held->values;
}

// The watch is taken out first: its stop() is a barrier, never waited on
// under the lock.
void ClusterSettings::stop() {
  std::shared_ptr<DirectoryWatch> watch;
  {
    dannan::contract::Lock lock(_mutex);
    watch = _watch;
  }
  if (watch) watch->stop();
}

bool ClusterSettings::stop_waits() const {
  std::shared_ptr<DirectoryWatch> watch;
  {
    dannan::contract::Lock lock(_mutex);
    watch = _watch;
  }
  return watch && watch->stop_waits();
}

}  // namespace ilmarinen::node
