//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/refusals_log.h"

#include <utility>

namespace ilmarinen::node {

RefusalsLog::RefusalsLog(After after, std::chrono::milliseconds period, std::function<void(std::string)> warn)
    : _after(std::move(after)), _period(period), _warn(std::move(warn)) {}

std::function<dannan::http::Response(dannan::http::Status, const std::string&)> RefusalsLog::answerer(const std::shared_ptr<RefusalsLog>& log) {
  return [weak = std::weak_ptr<RefusalsLog>(log)](dannan::http::Status status, const std::string& reason) {
    if (status == dannan::http::Status::service_unavailable)
      if (const auto held = weak.lock()) held->refused(reason);
    dannan::http::Response answer;
    answer.status = status;
    answer.headers.set(boost::beast::http::field::content_type, "text/plain; charset=utf-8");
    answer.body = reason + "\n";
    return answer;
  };
}

void RefusalsLog::refused(const std::string& reason) {
  {
    dannan::contract::Lock lock(_mutex);
    if (_counting) {
      ++_held;
      return;
    }
    _counting = true;
  }
  _warn("the HTTP server refused a request with 503: " + reason);
  wait();
}

void RefusalsLog::wait() {
  _after(_period, [weak = weak_from_this()] {
    if (const auto self = weak.lock()) self->period_ended();
  });
}

void RefusalsLog::period_ended() {
  uint64_t held = 0;
  {
    dannan::contract::Lock lock(_mutex);
    held = std::exchange(_held, 0);
    _counting = held != 0;
  }
  if (held == 0) return;
  _warn("the HTTP server refused " + std::to_string(held) + " more with 503 in the last " +
        std::to_string(std::chrono::duration_cast<std::chrono::seconds>(_period).count()) + " s");
  wait();
}

}  // namespace ilmarinen::node
