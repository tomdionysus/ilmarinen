//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// `ilmarinend init` (design, section 4.2): the cluster made, once. The shard
// count K is written to the directory's `settings/shards`, on condition that
// none is there. Every node waits for it (node/await_shards.h) and then opens
// the K shard spaces; a shard is founded by its first repository's commit,
// made once every node has the spaces open, so init writes nothing into them
// (it could not: a shard commit is acknowledged by a majority of the nodes
// holding the space, and the others open it only once they read K).
//
// Run again with the same K it succeeds, saying the count was set before; a
// count set to another K is refused, saying what it is: K is fixed after
// init. The condition holds on this node's view only (Dagda's register
// guide), so init runs on one node.
//
// Contract. `done` is posted to `executor` exactly once, never inline, each
// step bounded by `deadline` (the count's write and read). Throws
// std::invalid_argument for a count of zero or past the bound before
// anything starts. Waits as Directory does.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "ilmarinen/directory/directory.h"

namespace ilmarinen::node {

struct Initialised {
  // The cluster's count is `shards`.
  bool finished = false;
  uint32_t shards = 0;
  // The count was already set to `shards` before this run.
  bool counted_before = false;
  std::string why;
};

// `names` is the directory, opened on this node.
void initialise(std::shared_ptr<const directory::Directory> names, uint32_t shards, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                std::function<void(Initialised)> done);

}  // namespace ilmarinen::node
