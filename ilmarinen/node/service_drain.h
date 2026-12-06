//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A stopping node's way out of service (design 4.4: no node is special, so a
// restart must cost the clients nothing). Readiness falls first, so the load
// balancers' health checks mark the node down; it serves on, accepting, for
// the grace (https.drain_grace_ms, by default the load balancers' detection
// time); only then is the server stopped, which closes the listener and
// finishes the requests in flight. A client sent here before the balancers
// noticed is served, never refused.
//
// The one timer is the grace's, through the injected `after`. Not
// thread-safe: drain() is called once, on the executor `after` posts to.

#include <chrono>
#include <functional>
#include <utility>

namespace ilmarinen::node {

class ServiceDrain {
 public:
  using After = std::function<void(std::chrono::milliseconds, std::function<void()>)>;
  using NotReady = std::function<void()>;
  // Stops serving: the listener closed, calling `done` once the requests in
  // flight have ended.
  using StopServing = std::function<void(std::function<void()> done)>;

  ServiceDrain(After after, std::chrono::milliseconds grace, NotReady not_ready, StopServing stop_serving)
      : _after(std::move(after)), _grace(grace), _not_ready(std::move(not_ready)), _stop_serving(std::move(stop_serving)) {}

  // Not ready now, serving stopped after the grace; `done` once it has.
  void drain(std::function<void()> done) {
    _not_ready();
    _after(_grace, [stop = _stop_serving, done = std::move(done)]() mutable { stop(std::move(done)); });
  }

 private:
  const After _after;
  const std::chrono::milliseconds _grace;
  const NotReady _not_ready;
  const StopServing _stop_serving;
};

}  // namespace ilmarinen::node
