//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/await_shards.h"

#include <utility>

namespace ilmarinen::node {

std::shared_ptr<AwaitShards> AwaitShards::start(GateHeads& heads, dagda::heads::SpaceId space, Count count, const dannan::contract::TimeSource& time,
                                                std::chrono::milliseconds deadline, After after, Retry retry, boost::asio::any_io_executor executor,
                                                Waiting waiting, Found found) {
  // The count a finished read found, for `told`, which the same answer calls
  // at once: one read is in flight at a time, so nothing else touches it.
  auto counted = std::make_shared<uint32_t>(0);
  auto read = [count = std::move(count), counted](std::chrono::milliseconds left, boost::asio::any_io_executor on,
                                                  std::function<void(DirectoryWatch::Outcome)> done) {
    count(left, std::move(on), [counted, done = std::move(done)](directory::Found<directory::Shards> got) {
      DirectoryWatch::Outcome outcome{got.finished, got.finished && got.value.has_value(), std::move(got.why)};
      if (outcome.over) *counted = got.value->count;
      done(std::move(outcome));
    });
  };
  auto told = [counted, waiting = std::move(waiting), found = std::move(found)](const DirectoryWatch::Outcome& got, uint32_t attempt,
                                                                                std::chrono::milliseconds next) {
    if (got.over) return found(*counted);
    if (got.finished)
      waiting("the cluster is not initialised: run `ilmarinend init` on one node");
    else
      waiting("the shard count could not be read: " + got.why + " (attempt " + std::to_string(attempt) + "; next in " + std::to_string(next.count()) + " ms)");
  };
  return std::make_shared<AwaitShards>(
      DirectoryWatch::start("the shard count", heads, space, std::move(read), time, deadline, std::move(after), retry, std::move(executor), std::move(told)));
}

}  // namespace ilmarinen::node
