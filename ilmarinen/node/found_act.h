//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The act that founds a cluster, as a port: run once, on one node, by the
// operator through `ilmarinend init`. It makes this node a cluster of one that
// decides alone; no other node is asked for agreement. The founding, its
// record and its identity are Dannan's; this names only what init needs of it.
//
// Contract. `done` is posted to `executor` exactly once, never inline, within
// `deadline`. An answer other than `founded` changed nothing, except
// `unfinished`, which cannot say; asking again is always safe.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <string>

namespace ilmarinen::node {

struct FoundAnswer {
  enum class Outcome {
    // This run founded it.
    founded,
    // Founded before: this node when `peer` is empty, else the peer named,
    // which this node should join.
    already_founded,
    // This node is joining a cluster it did not found, or has joined it: that
    // cluster has its administrator, and init must not make it another.
    joined,
    // This node holds stores from an older version or another founding;
    // founding over them is a different act.
    holds_stores,
    // No answer in time, or the act failed.
    unfinished,
  };
  Outcome outcome = Outcome::unfinished;
  std::string peer;
  std::string why;
};

class FoundAct {
 public:
  virtual ~FoundAct() = default;
  virtual void found(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(FoundAnswer)> done) = 0;
};

}  // namespace ilmarinen::node
