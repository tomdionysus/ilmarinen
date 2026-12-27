//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The node's counters, written as one log line a period: the retained-memory
// ledger's figures (Dannan's Budget::stats()) and the client's dial and
// session counts (Dannan's Node::client_stats()). Dannan closes a session
// silently when reconciliation retires it, when the client stops, or when an
// identity association resets; the counts tell those apart (retired rising
// with connections_created is reconciliation churn). The ledger's figures
// show whether memory ran near its bound, and since Dannan 0.14 how many
// readers are paused on a full ledger (release_waiters) and how many such
// pauses began (release_waits). The stores' used bytes and limits are on the
// line too, and each look at them is handed on (node/fill_watch.h warns by it).
//
// Sampling on a timer is the point here: these are cumulative counts with no
// event to wait on, and one line a minute is bounded work.
//
// Contract. `after` posts its function once, after the delay, to the node's
// executor; `sources`, `write` and `seen` are called only from there. The first line
// comes a period after start(); stop() (or destruction) ends the lines, and a
// call still pending then does nothing. start() and stop() are thread-safe.

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "dannan/net/client.h"
#include "dannan/sched/retained_memory.h"
#include "ilmarinen/node/fill_watch.h"

namespace ilmarinen::node {

// One line: "memory used=... client dials=..." (or "client none"), then
// " faults=<n> damage=<n>", then " control used=<n> limit=<n> data used=<n>
// limit=<n>", "unknown" for a figure the store does not publish.
std::string counters_line(const dannan::sched::RetainedMemoryStats& memory, const std::optional<dannan::net::ClientStats>& client, uint64_t faults,
                          uint64_t damage, const StoresFill& stores);

class CountersLog {
 public:
  using After = std::function<void(std::chrono::milliseconds delay, std::function<void()> fn)>;
  using Write = std::function<void(std::string line)>;
  using Seen = std::function<void(const StoresFill& stores)>;
  struct Sources {
    std::function<dannan::sched::RetainedMemoryStats()> memory;
    std::function<std::optional<dannan::net::ClientStats>()> client;
    // The requests that ended on a fault (http/git_service.h).
    std::function<uint64_t()> faults;
    // The requests that ended on damaged stored state (http/git_service.h).
    std::function<uint64_t()> damage;
    // As the store last published them (node/figures.h).
    std::function<StoresFill()> stores;
  };

  // Throws std::invalid_argument for a period that is not positive.
  CountersLog(After after, std::chrono::milliseconds period, Sources sources, Write write, Seen seen);
  ~CountersLog();
  CountersLog(const CountersLog&) = delete;
  CountersLog& operator=(const CountersLog&) = delete;

  void start();
  void stop();

 private:
  struct State;
  std::shared_ptr<State> _state;
};

}  // namespace ilmarinen::node
