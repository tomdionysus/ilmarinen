//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/counters.h"

#include <stdexcept>
#include <utility>

#include "dannan/contract/thread_safety.h"

namespace ilmarinen::node {

std::string counters_line(const dannan::sched::RetainedMemoryStats& memory, const std::optional<dannan::net::ClientStats>& client, uint64_t faults,
                          uint64_t damage, const StoresFill& stores) {
  auto n = [](uint64_t value) { return std::to_string(value); };
  auto known = [](const std::optional<uint64_t>& value) { return value ? std::to_string(*value) : std::string("unknown"); };
  auto filled = [&known](const StoreFill& fill) { return " used=" + known(fill.used) + " limit=" + known(fill.limit); };
  std::string line = "memory used=" + n(memory.used_bytes) + " peak=" + n(memory.peak_used_bytes) + " capacity=" + n(memory.capacity_bytes) +
                     " reclaimable=" + n(memory.reclaimable_bytes) + " shed=" + n(memory.shed_requests) + " cancelled=" + n(memory.cancelled_waits) +
                     " waits=" + n(memory.waits[0]) + "/" + n(memory.waits[1]) + "/" + n(memory.waits[2]) + "/" + n(memory.waits[3]) +
                     " release_waiters=" + n(memory.release_waiters) + " release_waits=" + n(memory.release_waits);
  const std::string faulted = " faults=" + n(faults) + " damage=" + n(damage) + " control" + filled(stores.control) + " data" + filled(stores.data);
  if (!client) return line + " client none" + faulted;
  return line + " client dials=" + n(client->dials) + " connections_created=" + n(client->connections_created) +
         " canonical=" + n(client->canonical_connections) + " retired=" + n(client->retired) + " dial_failures=" + n(client->dial_failures) +
         " pings=" + n(client->pings) + " reused=" + n(client->reused) + faulted;
}

struct CountersLog::State {
  const After after;
  const std::chrono::milliseconds period;
  const Sources sources;
  const Write write;
  const Seen seen;

  dannan::contract::Mutex mutex;
  bool started DANNAN_GUARDED_BY(mutex) = false;
  bool running DANNAN_GUARDED_BY(mutex) = false;

  State(After after_, std::chrono::milliseconds period_, Sources sources_, Write write_, Seen seen_)
      : after(std::move(after_)), period(period_), sources(std::move(sources_)), write(std::move(write_)), seen(std::move(seen_)) {}

  bool live() {
    dannan::contract::Lock lock(mutex);
    return running;
  }

  static void arm(const std::shared_ptr<State>& state) {
    state->after(state->period, [state] {
      if (!state->live()) return;
      const auto stores = state->sources.stores();
      state->write(counters_line(state->sources.memory(), state->sources.client(), state->sources.faults(), state->sources.damage(), stores));
      state->seen(stores);
      if (state->live()) arm(state);
    });
  }
};

CountersLog::CountersLog(After after, std::chrono::milliseconds period, Sources sources, Write write, Seen seen) {
  if (period <= std::chrono::milliseconds::zero()) throw std::invalid_argument("the counters period must be positive");
  _state = std::make_shared<State>(std::move(after), period, std::move(sources), std::move(write), std::move(seen));
}

CountersLog::~CountersLog() { stop(); }

void CountersLog::start() {
  {
    dannan::contract::Lock lock(_state->mutex);
    if (_state->started) return;
    _state->started = true;
    _state->running = true;
  }
  State::arm(_state);
}

void CountersLog::stop() {
  dannan::contract::Lock lock(_state->mutex);
  _state->running = false;
}

}  // namespace ilmarinen::node
