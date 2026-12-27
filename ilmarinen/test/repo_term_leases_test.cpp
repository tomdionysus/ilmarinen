//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A lease with a term, kept (cluster design, 4.4, "Leases on registers"): "A
// term is counted on the holder's clock from the moment it sent its request,
// never from the answer's arrival." It is renewed before it ends, ends at once
// when it is lost or declined, and is not acted on when nobody can say. Time
// moves only when the test moves it; the port is the test's own.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/repo/term_leases.h"

namespace ilmarinen::repo {
namespace {

using namespace std::chrono_literals;
using Outcome = TermAnswer::Outcome;
using Taken = LeaseTaken::Outcome;

constexpr std::chrono::milliseconds term = 10s;

// A grant whose renewals the test answers.
struct GivenLease final : TermLease {
  std::string lost() const override { return why_lost; }
  void renew(std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(TermAnswer)> done) override { renewals.push_back(std::move(done)); }
  void give_up(std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(LeaseGivenUp)> done) override {
    ++given_up;
    done({true, {}});
  }
  std::string why_lost;
  std::vector<std::function<void(TermAnswer)>> renewals;
  int given_up = 0;
};

struct GivenLeases final : TermLeases {
  void ask(const std::string& name, std::chrono::milliseconds asked_term, std::chrono::milliseconds, boost::asio::any_io_executor,
           std::function<void(TermAnswer)> done) override {
    names.push_back(name);
    terms.push_back(asked_term);
    answer = std::move(done);
  }
  std::vector<std::string> names;
  std::vector<std::chrono::milliseconds> terms;
  std::function<void(TermAnswer)> answer;
};

class TermLeasesTest : public ::testing::Test {
 protected:
  // Moves time on and runs what came due.
  void pass(std::chrono::milliseconds by) {
    time.advance(by);
    settle();
  }
  void settle() {
    io.restart();
    io.poll();
  }
  void ask() {
    leases.take("repack/1", 5s, io.get_executor(), [this](LeaseTaken got) { taken = std::move(got); });
  }
  void take() {
    ask();
    port->answer({Outcome::granted, given, {}});
    ASSERT_TRUE(taken);
    ASSERT_EQ(taken->outcome, Taken::held) << taken->why;
    ASSERT_TRUE(taken->lease);
    settle();
  }

  dannan::test::SteppedTime time;
  boost::asio::io_context io;
  const std::shared_ptr<GivenLeases> port = std::make_shared<GivenLeases>();
  const std::shared_ptr<GivenLease> given = std::make_shared<GivenLease>();
  TermWorkLeases leases{port, time, term, io.get_executor()};
  std::optional<LeaseTaken> taken;
};

TEST_F(TermLeasesTest, TheTermIsCountedFromTheAskingAndNotFromTheAnswer) {
  ask();
  EXPECT_EQ(port->names, std::vector<std::string>{"repack/1"});
  EXPECT_EQ(port->terms, std::vector<std::chrono::milliseconds>{term});
  time.advance(8s);
  port->answer({Outcome::granted, given, {}});
  ASSERT_TRUE(taken && taken->lease);
  time.advance(1999ms);
  EXPECT_TRUE(taken->lease->standing().holds);
  time.advance(1ms);
  EXPECT_FALSE(taken->lease->standing().holds) << "the time its answer took was not counted";
}

TEST_F(TermLeasesTest, AGrantThatComesAfterItsTermIsNotHeld) {
  ask();
  time.advance(term);
  port->answer({Outcome::granted, given, {}});
  ASSERT_TRUE(taken);
  EXPECT_EQ(taken->outcome, Taken::unavailable);
  EXPECT_FALSE(taken->lease);
}

TEST_F(TermLeasesTest, ItIsRenewedAtHalfItsTermAndStandsFromTheRenewalsAsking) {
  ASSERT_NO_FATAL_FAILURE(take());
  pass(4999ms);
  EXPECT_EQ(given->renewals.size(), 0u);
  pass(1ms);
  ASSERT_EQ(given->renewals.size(), 1u);
  pass(1s);
  given->renewals[0]({Outcome::granted, nullptr, {}});
  pass(4s);
  EXPECT_EQ(given->renewals.size(), 2u) << "the next is asked at half the renewed term";
  pass(4999ms);
  EXPECT_TRUE(taken->lease->standing().holds);
  pass(1ms);
  EXPECT_FALSE(taken->lease->standing().holds) << "the renewal's term was counted from its answer";
}

TEST_F(TermLeasesTest, ARenewalThatCannotBeHadIsAskedForAgainAFewTimesUntilTheTermEnds) {
  ASSERT_NO_FATAL_FAILURE(take());
  pass(5s);
  ASSERT_EQ(given->renewals.size(), 1u);
  given->renewals[0]({Outcome::unavailable, nullptr, "lease_wait"});
  EXPECT_TRUE(taken->lease->standing().holds) << "it still has its term";
  pass(2500ms);
  ASSERT_EQ(given->renewals.size(), 2u);
  given->renewals[1]({Outcome::unavailable, nullptr, "lease_wait"});
  pass(1250ms);
  ASSERT_EQ(given->renewals.size(), 3u);
  given->renewals[2]({Outcome::unavailable, nullptr, "lease_wait"});
  pass(1249ms);
  EXPECT_TRUE(taken->lease->standing().holds);
  pass(1ms);
  EXPECT_FALSE(taken->lease->standing().holds);
  pass(term);
  EXPECT_EQ(given->renewals.size(), 3u) << "asked again with the term all but gone";
}

TEST_F(TermLeasesTest, ARenewalAnsweredAfterTheTermDoesNotBringItBack) {
  ASSERT_NO_FATAL_FAILURE(take());
  pass(5s);
  ASSERT_EQ(given->renewals.size(), 1u);
  pass(5s);
  given->renewals[0]({Outcome::granted, nullptr, {}});
  EXPECT_FALSE(taken->lease->standing().holds) << "a holder told it had ended was told it holds";
}

TEST_F(TermLeasesTest, ARenewalDeclinedEndsItAtOnce) {
  ASSERT_NO_FATAL_FAILURE(take());
  pass(5s);
  ASSERT_EQ(given->renewals.size(), 1u);
  given->renewals[0]({Outcome::held_elsewhere, nullptr, "node b"});
  const auto standing = taken->lease->standing();
  EXPECT_FALSE(standing.holds);
  EXPECT_NE(standing.why.find("node b"), std::string::npos) << standing.why;
}

TEST_F(TermLeasesTest, ALossEndsItAtOnceAndNothingIsRenewed) {
  ASSERT_NO_FATAL_FAILURE(take());
  given->why_lost = "cut off";
  const auto standing = taken->lease->standing();
  EXPECT_FALSE(standing.holds);
  EXPECT_EQ(standing.why, "cut off");
  pass(5s);
  EXPECT_EQ(given->renewals.size(), 0u);
}

TEST_F(TermLeasesTest, GivenUpItStandsNoMoreAndIsNotRenewed) {
  ASSERT_NO_FATAL_FAILURE(take());
  bool given_up = false;
  taken->lease->give_up(1s, io.get_executor(), [&](LeaseGivenUp got) { given_up = got.given_up; });
  EXPECT_TRUE(given_up);
  EXPECT_EQ(given->given_up, 1);
  EXPECT_FALSE(taken->lease->standing().holds);
  pass(5s);
  EXPECT_EQ(given->renewals.size(), 0u);
}

TEST_F(TermLeasesTest, DroppedItIsRenewedNoMore) {
  ASSERT_NO_FATAL_FAILURE(take());
  taken.reset();
  pass(5s);
  EXPECT_EQ(given->renewals.size(), 0u);
  EXPECT_EQ(time.watchers(), 0u) << "its wait was left behind";
}

TEST_F(TermLeasesTest, OneNobodyCanSpeakForIsNotHeldAndIsNotAnothers) {
  ask();
  port->answer({Outcome::unavailable, nullptr, "not known"});
  ASSERT_TRUE(taken);
  EXPECT_EQ(taken->outcome, Taken::unavailable);
  EXPECT_EQ(taken->why, "not known");
  ask();
  port->answer({Outcome::held_elsewhere, nullptr, "node b"});
  EXPECT_EQ(taken->outcome, Taken::held_elsewhere);
  EXPECT_EQ(taken->why, "node b");
}

TEST_F(TermLeasesTest, NoPortOrNoTermIsRefusedAtStart) {
  EXPECT_THROW(TermWorkLeases(nullptr, time, term, io.get_executor()), std::invalid_argument);
  EXPECT_THROW(TermWorkLeases(port, time, 0ms, io.get_executor()), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::repo
