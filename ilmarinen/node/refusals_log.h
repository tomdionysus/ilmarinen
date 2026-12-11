//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The log of the requests this node's HTTP server refuses by itself with 503,
// before any route sees them: without it a full server leaves no trace here,
// and an operator has only the client's word. The first refusal is logged at
// once; those of the next minute are counted and logged as one line when the
// minute ends, so the log is bounded however many come, and no refusal goes
// uncounted.
//
// The answer is the server's own, unchanged: the reason as plain text. Its
// other answers (400, 404, 405, 408, 413, 431) are the caller's mistakes and
// are not logged.
//
// Thread-safe; waits on nothing. The line is written outside the lock. The
// answerer may outlive the log: it then answers and logs nothing.

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "dannan/contract/thread_safety.h"
#include "dannan/http/server.h"

namespace ilmarinen::node {

class RefusalsLog : public std::enable_shared_from_this<RefusalsLog> {
 public:
  using After = std::function<void(std::chrono::milliseconds, std::function<void()>)>;

  RefusalsLog(After after, std::chrono::milliseconds period, std::function<void(std::string)> warn);

  // For ServerOptions::error_body.
  static std::function<dannan::http::Response(dannan::http::Status, const std::string&)> answerer(const std::shared_ptr<RefusalsLog>& log);

 private:
  void refused(const std::string& reason);
  void period_ended();
  void wait();

  const After _after;
  const std::chrono::milliseconds _period;
  const std::function<void(std::string)> _warn;
  dannan::contract::Mutex _mutex;
  bool _counting DANNAN_GUARDED_BY(_mutex) = false;
  uint64_t _held DANNAN_GUARDED_BY(_mutex) = 0;
};

}  // namespace ilmarinen::node
