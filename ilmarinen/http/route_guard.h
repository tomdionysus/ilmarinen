//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A request's work that throws ends that request alone (law 1), never the
// event loop it runs on: Dannan's server calls a handler bare, and an
// exception that reaches io.run() ends the process. `guarded` stands between
// the server and a handler, `run_guarded` between a completion and the work
// it continues. What was thrown is told to the service's report, which logs
// it as an error and counts it (damaged stored state, or a defect: never a
// client's mistake, which is answered for what it is), and the exchange is
// answered 500 when nothing was answered yet. One whose answer had begun is
// dropped by its holders, and Dannan closes its connection.

#include <functional>
#include <memory>
#include <string>

#include "dannan/http/server.h"

namespace ilmarinen::http {

// Told what was thrown, as text; a route's report is told the exchange too.
using FaultReport = std::function<void(const std::string& what)>;
using RouteFaultReport = std::function<void(const dannan::http::Exchange& exchange, const std::string& what)>;

// Runs `work`; what it throws goes to `report` and ends `exchange` (none:
// the request has let it go) with a 500, or with nothing if it was answered.
void run_guarded(const std::shared_ptr<dannan::http::Exchange>& exchange, const FaultReport& report, const std::function<void()>& work);

// `handler`, with what it throws as it starts going to `report`, as above.
dannan::http::Handler guarded(dannan::http::Handler handler, RouteFaultReport report);

}  // namespace ilmarinen::http
