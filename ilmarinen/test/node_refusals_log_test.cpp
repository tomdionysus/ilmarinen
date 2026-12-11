//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The log of what the HTTP server refuses by itself (node/refusals_log.h): a
// full server is seen in this node's log, at most one line a period however
// many it refuses, and every refusal is in a line. The period is ended here
// by hand.

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/node/refusals_log.h"

namespace ilmarinen::node {
namespace {

using namespace std::chrono_literals;
using dannan::http::Status;

struct Rig {
  std::vector<std::pair<std::chrono::milliseconds, std::function<void()>>> due;
  std::vector<std::string> lines;
  std::shared_ptr<RefusalsLog> log =
      std::make_shared<RefusalsLog>([this](std::chrono::milliseconds delay, std::function<void()> fn) { due.emplace_back(delay, std::move(fn)); }, 60s,
                                    [this](std::string line) { lines.push_back(std::move(line)); });
  std::function<dannan::http::Response(Status, const std::string&)> answer = RefusalsLog::answerer(log);

  void end_period() {
    auto run = std::exchange(due, {});
    for (auto& [delay, fn] : run) fn();
  }
};

TEST(NodeRefusalsLog, TheFirstRefusalIsLoggedAtOnceAndTheRestOfThePeriodAsOneCount) {
  Rig rig;
  for (int i = 0; i < 1000; ++i) rig.answer(Status::service_unavailable, "too many requests in flight");
  ASSERT_EQ(rig.lines.size(), 1u);
  EXPECT_NE(rig.lines[0].find("too many requests in flight"), std::string::npos);
  ASSERT_EQ(rig.due.size(), 1u);
  EXPECT_EQ(rig.due[0].first, 60s);

  rig.end_period();
  ASSERT_EQ(rig.lines.size(), 2u);
  EXPECT_NE(rig.lines[1].find("999 more"), std::string::npos) << rig.lines[1];
}

TEST(NodeRefusalsLog, AServerStillFullKeepsToOneLineAPeriodAndAQuietPeriodEndsTheCounting) {
  Rig rig;
  rig.answer(Status::service_unavailable, "full");
  rig.answer(Status::service_unavailable, "full");
  rig.end_period();
  ASSERT_EQ(rig.lines.size(), 2u);
  rig.answer(Status::service_unavailable, "full");
  EXPECT_EQ(rig.lines.size(), 2u);
  rig.end_period();
  ASSERT_EQ(rig.lines.size(), 3u);

  rig.end_period();
  EXPECT_EQ(rig.lines.size(), 3u);
  EXPECT_TRUE(rig.due.empty());
  rig.answer(Status::service_unavailable, "full");
  EXPECT_EQ(rig.lines.size(), 4u);
}

TEST(NodeRefusalsLog, TheCallersOwnMistakesAreAnsweredAndNotLogged) {
  Rig rig;
  for (const auto status : {Status::bad_request, Status::not_found, Status::request_timeout, Status::payload_too_large}) {
    const auto response = rig.answer(status, "why");
    EXPECT_EQ(response.status, status);
    EXPECT_EQ(response.body, "why\n");
  }
  EXPECT_TRUE(rig.lines.empty());
  EXPECT_TRUE(rig.due.empty());
}

TEST(NodeRefusalsLog, TheAnswerIsTheServersOwnAndOutlivesTheLog) {
  Rig rig;
  const auto before = rig.answer(Status::service_unavailable, "full");
  rig.log.reset();
  const auto after = rig.answer(Status::service_unavailable, "full");
  for (const auto& response : {before, after}) {
    EXPECT_EQ(response.status, Status::service_unavailable);
    EXPECT_EQ(response.body, "full\n");
    EXPECT_EQ(response.headers[boost::beast::http::field::content_type], "text/plain; charset=utf-8");
  }
  rig.end_period();
  EXPECT_EQ(rig.lines.size(), 1u);
}

}  // namespace
}  // namespace ilmarinen::node
