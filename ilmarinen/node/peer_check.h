//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Whether this node holds all its peers hold, asked strictly and once, for an
// operator who has restored a node or is about to take another one down.
//
// It is not the gate into service (caught_up_gate.h). The gate lets a node that
// hears no peer serve what it has (design 4.4), so a node restored from an old
// backup and cut off comes ready. Here a space stands only when its answer is
// fresh and says caught up, at least `peers` holders were compared, none of
// them holds a head this node lacks, and none was silent. `peers` is what the
// operator expects, 2 on a cluster of three: a node alone cannot know how many
// it should have heard.
//
// Contract. check() completes on the caller's executor, exactly once, never
// inline, by the deadline as the asker keeps it: a space not asked or not
// answered in time does not stand, and says why. At most `at_once` spaces are
// asked together. Thread-safe; immutable; kept alive by each check it starts.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "dagda/context.h"
#include "dannan/contract/time_source.h"
#include "dannan/sched/work.h"

namespace ilmarinen::node {

struct NamedSpace {
  // What an operator calls it: "directory", "shard 3".
  std::string name;
  dagda::heads::SpaceId id;
};

struct SpaceStanding {
  std::string name;
  // All the rule above asks of a space.
  bool stands = false;
  // Dagda's evidence as it gives it.
  dagda::CaughtUp answer;
};

struct PeerReport {
  // Every space stands.
  bool caught_up = false;
  // The holders each space had to be compared with.
  size_t peers = 0;
  // In the order given.
  std::vector<SpaceStanding> spaces;
};

// Asks Dagda afresh whether a space is caught up (Context::Heads::caught_up at
// Freshness::fresh), completing on the executor given, never inline, by the
// deadline.
using FreshAsker = std::function<void(const dagda::heads::SpaceId& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                                      std::function<void(dagda::CaughtUp)> done)>;

class PeerCheck : public std::enable_shared_from_this<PeerCheck> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  // `time` and what `ask` uses must outlive every check. Throws
  // std::invalid_argument for no spaces, no asker or an `at_once` of zero.
  PeerCheck(std::vector<NamedSpace> spaces, FreshAsker ask, const dannan::contract::TimeSource& time, size_t at_once = 16);

  // Throws std::invalid_argument for `peers` of zero, which a node alone would
  // pass, or a deadline that is not positive.
  void check(size_t peers, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(PeerReport)> done) const;

 private:
  struct Run;

  const std::vector<NamedSpace> _spaces;
  const FreshAsker _ask;
  const dannan::contract::TimeSource& _time;
  const size_t _at_once;
};

}  // namespace ilmarinen::node
