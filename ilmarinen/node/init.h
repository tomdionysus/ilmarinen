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
// (a node opens the spaces only once it reads K).
//
// Run again with the same K it succeeds, saying the count was set before; a
// count set to another K is refused, saying what it is: K is fixed after
// init. The condition holds on this node's view only (Dagda's register
// guide), so init runs on one node.
//
// Then the first user, the cluster's administrator (section 5), is made with
// its first token, scoped `admin`, in one commit (Tom, 2026-12-01: the first
// accounts are made through the REST API with a token init prints once). The
// token's text is given back to be shown once and is kept nowhere. Run again
// with an administrator already holding the name, nothing is made and no
// token given; a name held by anyone else is refused.
//
// Before any of it the cluster is founded (`make_cluster`, node/found_act.h):
// a node with no founding refuses the conditional writes above, so the
// directory is opened only once the act has answered. A run cut off after the
// act is finished by running init again: "already founded" on this node is
// taken as done.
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
#include <optional>
#include <string>

#include "dannan/identity/secure_memory.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/node/found_act.h"

namespace ilmarinen::node {

struct Initialised {
  // The cluster's count is `shards`.
  bool finished = false;
  uint32_t shards = 0;
  // This node was founded, or a member, before this run (make_cluster only).
  bool founded_before = false;
  // The count was already set to `shards` before this run.
  bool counted_before = false;
  // The administrator, by name, and whether it was there before this run.
  std::string admin;
  bool admin_before = false;
  // The administrator's token's text, when this run made it: shown once.
  std::shared_ptr<const dannan::identity::Secret> token;
  std::string why;
};

// The administrator init makes.
struct Administrator {
  std::string name = "admin";
  // Wall-clock nanoseconds since the Unix epoch: the user's and token's
  // creation.
  int64_t now_ns = 0;
};

// `names` is the directory, opened on this node. Throws
// std::invalid_argument for a name GitHub would refuse, too.
void initialise(std::shared_ptr<const directory::Directory> names, uint32_t shards, Administrator admin, std::chrono::milliseconds deadline,
                boost::asio::any_io_executor executor, std::function<void(Initialised)> done);

// Opens this node's directory; the callee posts the answer, null with the
// reason when it did not open.
using OpenNames = std::function<void(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                                     std::function<void(std::shared_ptr<const directory::Directory>, std::string why)> done)>;

// The whole of init: founds, opens the directory, then `initialise`. A refused
// or unanswered act ends it with nothing opened or written. Arguments
// `initialise` would throw for are thrown here before the act is asked. `act`
// outlives the answer.
void make_cluster(FoundAct& act, OpenNames open, uint32_t shards, Administrator admin, std::chrono::milliseconds deadline,
                  boost::asio::any_io_executor executor, std::function<void(Initialised)> done);

}  // namespace ilmarinen::node
