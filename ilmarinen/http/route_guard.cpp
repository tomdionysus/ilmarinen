//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/http/route_guard.h"

#include <exception>
#include <utility>

namespace ilmarinen::http {

namespace {

// The text of the exception being handled.
std::string thrown_text() {
  try {
    throw;
  } catch (const std::exception& error) {
    return error.what();
  } catch (...) {
    return "an exception of no standard type";
  }
}

void answer_fault(const std::shared_ptr<dannan::http::Exchange>& exchange) {
  if (!exchange) return;
  dannan::http::Response response;
  response.status = dannan::http::Status::internal_server_error;
  response.headers.set(boost::beast::http::field::content_type, "text/plain; charset=utf-8");
  response.body = "the request could not be answered\n";
  exchange->respond(std::move(response));
}

}  // namespace

void run_guarded(const std::shared_ptr<dannan::http::Exchange>& exchange, const FaultReport& report, const std::function<void()>& work) {
  std::string what;
  try {
    work();
    return;
  } catch (...) {
    what = thrown_text();
  }
  report(what);
  answer_fault(exchange);
}

dannan::http::Handler guarded(dannan::http::Handler handler, RouteFaultReport report) {
  return [handler = std::move(handler), report = std::move(report)](std::shared_ptr<dannan::http::Exchange> exchange) {
    const auto held = exchange;
    run_guarded(held, [&](const std::string& what) { report(*held, what); }, [&] { handler(std::move(exchange)); });
  };
}

}  // namespace ilmarinen::http
