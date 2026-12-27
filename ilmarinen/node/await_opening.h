//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A node's wait for one of its spaces to open (cluster design 4.1). A space
// cannot always be opened when the node starts: its domain's identity may not
// have reached a node that has just joined, and a decided space is born only
// where a deciding half is in reach. Neither is a failure of the node, so
// neither ends its start or holds it up: the space is asked for again when
// something tells of a change, and what needs it says why not until then.
//
// The wait asks no timer. Whoever owns it calls changed() on the cluster's
// notices (a domain's entry moved, a set's state moved, a peer came in reach),
// and may call it when a user's request needs the space. At most one ask is in
// flight; a change told during one asks once more after it, however many were
// told. An ask whose end was not learnt may yet stand, and is safe to repeat:
// it is repeated once at once, then left to the next change.
//
// `opened` is told once, `refused` once and in its place, and `waiting` after
// each ask that leaves the space unopened, with why.
//
// Contract. `ask` answers once, on `executor`, never inline, within the
// deadline it is given. Every callback is called from such an answer. stop()
// is a barrier (node/stop_barrier.h): after it nothing is asked or told.
// Thread-safe.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "dannan/contract/thread_safety.h"
#include "ilmarinen/node/stop_barrier.h"

namespace ilmarinen::node {

struct OpenAnswer {
  enum class Outcome : uint8_t {
    opened,
    // It cannot be opened now, for `why`; a change may let it be.
    not_yet,
    // Its end was not learnt: the opening may yet stand.
    unsettled,
    // No change will open it (its domain has ended, its settings are another's).
    refused,
  };
  Outcome outcome = Outcome::not_yet;
  std::string why;
};

class AwaitOpening : public std::enable_shared_from_this<AwaitOpening> {
 public:
  using Ask = std::function<void(std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(OpenAnswer)> done)>;
  using Why = std::function<void(std::string why)>;

  // Use std::make_shared, then changed() for the first ask.
  AwaitOpening(Ask ask, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void()> opened, Why waiting, Why refused);

  void changed();
  void stop();

 private:
  void ask();
  void answered(OpenAnswer answer);

  const Ask _ask;
  const std::chrono::milliseconds _deadline;
  const boost::asio::any_io_executor _executor;
  const std::function<void()> _opened;
  const Why _waiting;
  const Why _refused;

  // Every body something else calls runs through it.
  StopBarrier _barrier;
  dannan::contract::Mutex _mutex;
  bool _asking DANNAN_GUARDED_BY(_mutex) = false;
  bool _again DANNAN_GUARDED_BY(_mutex) = false;
  // The ask in flight repeats one whose end was not learnt.
  bool _repeat DANNAN_GUARDED_BY(_mutex) = false;
  bool _over DANNAN_GUARDED_BY(_mutex) = false;
};

}  // namespace ilmarinen::node
