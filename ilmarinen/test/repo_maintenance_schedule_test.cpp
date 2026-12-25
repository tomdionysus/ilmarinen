//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// When a node maintains which repository (repo/maintenance_schedule.h;
// TODO/2026-12-25-owed-maintenance.md, "Tests"), on a forge that is a set of
// ids, of which some are owed maintenance, with timers the test fires: nothing
// owed is lost past the bound on waiting; a start finds what nobody asked for;
// a run that failed, found the lease held or wanted space is tried again at
// doubling waits, then parked, named, and tried by the next walk; those asked
// for and the walk take turns; a walk is made round from the node's own place,
// each repository once; nothing is begun once stopped.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/test/fixtures/recording_sink.h"
#include "ilmarinen/repo/maintenance_schedule.h"
#include "ilmarinen/test/fixtures/held.h"

namespace ilmarinen::repo {
namespace {

using std::chrono::hours;
using std::chrono::milliseconds;
using std::chrono::minutes;
using std::chrono::seconds;

RepoId a_repo(uint8_t n) {
  RepoId repo;
  repo.bytes.fill(n);
  return repo;
}
std::vector<RepoId> repos(const std::vector<uint8_t>& each) {
  std::vector<RepoId> out;
  for (const auto n : each) out.push_back(a_repo(n));
  return out;
}

Maintained done() {
  Maintained out;
  out.finished = true;
  out.built = 1;
  return out;
}
Maintained failed(std::string why = "no head") {
  Maintained out;
  out.why = std::move(why);
  return out;
}

class MaintenanceScheduleTest : public ::testing::Test {
 protected:
  using Waits = std::vector<milliseconds>;

  // Repositories 1 to `count` stand, none owed anything.
  void forge(uint8_t count) {
    for (uint8_t n = 1; n <= count; ++n) standing.insert(a_repo(n));
  }

  std::shared_ptr<MaintenanceSchedule> make(MaintenanceScheduleOptions options = {}, const RepoId& place = a_repo(0)) {
    return std::make_shared<MaintenanceSchedule>(
        [this](const RepoId& repo, boost::asio::any_io_executor executor, std::function<void(Maintained)> answer) {
          ran.push_back(repo);
          auto out = outcome(repo);
          if (out.finished && !out.held_elsewhere && out.left == RepackLeft::nothing) owed.erase(repo);
          boost::asio::post(executor, [answer = std::move(answer), out = std::move(out)] { answer(out); });
        },
        [this](const RepoId& repo, boost::asio::any_io_executor executor, std::function<void(MaintenanceOwed)> answer) {
          tested.push_back(repo);
          on_test();
          boost::asio::post(executor, [answer = std::move(answer), is = owed.contains(repo)] { answer({true, is, {}}); });
        },
        [this](std::optional<RepoId> after, boost::asio::any_io_executor executor, std::function<void(RepoPage)> answer) {
          ++pages;
          boost::asio::post(executor, [answer = std::move(answer), out = page_after(after)] { answer(out); });
        },
        [this](milliseconds delay, std::function<void()> fn) { timers.emplace_back(delay, std::move(fn)); }, place, io.get_executor(),
        dannan::status::ScopedLogger(sink, "maint"), options);
  }

  RepoPage page_after(const std::optional<RepoId>& after) {
    RepoPage out;
    if (pages_failing > 0) {
      --pages_failing;
      out.why = "no head";
      return out;
    }
    out.finished = true;
    auto at = after ? standing.upper_bound(*after) : standing.begin();
    for (; at != standing.end() && out.repos.size() < page_size; ++at) out.repos.push_back(*at);
    out.complete = at == standing.end();
    if (!out.complete) out.next = out.repos.back();
    return out;
  }

  void run() {
    io.restart();
    io.poll();
  }
  Waits waits() const {
    Waits out;
    for (const auto& [delay, fn] : timers) out.push_back(delay);
    return out;
  }
  // The one timer of `delay` comes due.
  void due(milliseconds delay) {
    const auto at = std::find_if(timers.begin(), timers.end(), [&](const auto& each) { return each.first == delay; });
    ASSERT_NE(at, timers.end()) << "nothing waits " << delay.count() << " ms";
    const auto fn = std::move(at->second);
    timers.erase(at);
    fn();
    run();
  }

  const std::shared_ptr<dannan::test::RecordingSink> sink = std::make_shared<dannan::test::RecordingSink>();
  boost::asio::io_context io;
  std::set<RepoId> standing;
  std::set<RepoId> owed;
  size_t page_size = 3;
  size_t pages_failing = 0;
  std::function<Maintained(const RepoId&)> outcome = [](const RepoId&) { return done(); };
  std::function<void()> on_test = [] {};

  std::vector<RepoId> ran;
  std::vector<RepoId> tested;
  size_t pages = 0;
  std::vector<std::pair<milliseconds, std::function<void()>>> timers;
};

TEST_F(MaintenanceScheduleTest, EveryRepositoryAskedForPastTheBoundOnWaitingIsMaintained) {
  forge(10);
  MaintenanceScheduleOptions options;
  options.waiting = 2;
  const auto schedule = make(options);
  schedule->start();
  run();
  for (const auto& repo : standing) {
    owed.insert(repo);
    schedule->after_push(repo);
  }
  run();
  EXPECT_TRUE(owed.empty()) << owed.size() << " repositories were lost";
  EXPECT_EQ(ran.size(), 10u);
}

TEST_F(MaintenanceScheduleTest, AStartMaintainsWhatIsOwedAndNobodyAskedFor) {
  forge(7);
  owed = {a_repo(2), a_repo(7)};
  const auto schedule = make();
  schedule->start();
  EXPECT_TRUE(tested.empty()) << "called inline";
  run();
  EXPECT_EQ(ran, repos({2, 7}));
  EXPECT_EQ(tested, repos({1, 2, 3, 4, 5, 6, 7}));
}

TEST_F(MaintenanceScheduleTest, NoWalkIsMadeBeforeTheStart) {
  forge(3);
  owed = standing;
  MaintenanceScheduleOptions options;
  options.waiting = 1;
  const auto schedule = make(options);
  for (const auto& repo : standing) schedule->after_push(repo);
  run();
  EXPECT_EQ(pages, 0u);
  EXPECT_FALSE(ran.empty()) << "what is asked for waits for no walk";
  schedule->start();
  run();
  EXPECT_TRUE(owed.empty());
}

TEST_F(MaintenanceScheduleTest, AWalkGoesRoundFromTheNodesOwnPlaceMeetingEachOnce) {
  forge(8);
  const auto schedule = make({}, a_repo(5));
  schedule->start();
  run();
  EXPECT_EQ(tested, repos({6, 7, 8, 1, 2, 3, 4, 5}));
}

TEST_F(MaintenanceScheduleTest, AWalkIsMadeAgainADayAfterTheLast) {
  forge(2);
  const auto schedule = make();
  schedule->start();
  run();
  ASSERT_EQ(waits(), Waits{hours(24)});
  owed.insert(a_repo(2));  // left by a node that stopped for good
  due(hours(24));
  EXPECT_EQ(ran, repos({2}));
  EXPECT_EQ(waits(), Waits{hours(24)});
}

TEST_F(MaintenanceScheduleTest, WalksMadeForAnOverflowArmNoMoreTimers) {
  forge(5);
  MaintenanceScheduleOptions options;
  options.waiting = 1;
  const auto schedule = make(options);
  schedule->start();
  run();
  for (int i = 0; i < 3; ++i) {
    const auto before = pages;
    for (const auto& repo : standing) schedule->after_push(repo);
    run();
    EXPECT_GT(pages, before) << "no walk was made";
  }
  EXPECT_EQ(waits(), Waits{hours(24)});
}

TEST_F(MaintenanceScheduleTest, ARunThatFailsTwiceIsTriedAgainWithNoPushAndNoFetch) {
  forge(1);
  owed.insert(a_repo(1));
  size_t failures = 2;
  outcome = [&](const RepoId&) { return failures > 0 ? (--failures, failed()) : done(); };
  const auto schedule = make();
  schedule->after_push(a_repo(1));
  run();
  EXPECT_EQ(schedule->standing().retrying, 1u);
  ASSERT_EQ(waits(), Waits{minutes(1)});
  due(minutes(1));
  ASSERT_EQ(waits(), Waits{minutes(2)});
  due(minutes(2));
  EXPECT_TRUE(owed.empty());
  EXPECT_EQ(ran.size(), 3u);
  EXPECT_TRUE(timers.empty());
  EXPECT_EQ(schedule->standing().retrying, 0u);
}

TEST_F(MaintenanceScheduleTest, ARunThatAlwaysFailsIsParkedNamedAndTriedByTheNextWalk) {
  forge(1);
  const auto schedule = make();
  schedule->start();
  run();
  owed.insert(a_repo(1));
  outcome = [](const RepoId&) { return failed("a pack is damaged"); };
  schedule->after_push(a_repo(1));
  run();
  for (const auto wait : {minutes(1), minutes(2), minutes(4), minutes(8)}) {
    ASSERT_EQ(waits(), (Waits{hours(24), wait}));
    EXPECT_TRUE(schedule->standing().parked.empty());
    schedule->after_fetch(a_repo(1));  // does not jump the wait
    run();
    ASSERT_NO_FATAL_FAILURE(due(wait));
  }
  EXPECT_EQ(ran.size(), 5u);
  ASSERT_EQ(waits(), Waits{hours(24)});
  ASSERT_EQ(schedule->standing().parked.size(), 1u);
  EXPECT_EQ(schedule->standing().parked[0].repo, a_repo(1));
  EXPECT_EQ(schedule->standing().parked[0].why, "a pack is damaged");
  EXPECT_EQ(schedule->standing().retrying, 0u);

  schedule->after_fetch(a_repo(1));
  run();
  EXPECT_EQ(ran.size(), 5u);

  due(hours(24));
  EXPECT_EQ(ran.size(), 6u) << "once a walk";
  EXPECT_EQ(schedule->standing().parked.size(), 1u);
  outcome = [](const RepoId&) { return done(); };
  due(hours(24));
  EXPECT_EQ(ran.size(), 7u);
  EXPECT_TRUE(schedule->standing().parked.empty());
}

TEST_F(MaintenanceScheduleTest, APushAsksAtOnceAndForgetsWhatFailedBeforeIt) {
  forge(1);
  owed.insert(a_repo(1));
  outcome = [](const RepoId&) { return failed(); };
  const auto schedule = make();
  schedule->after_push(a_repo(1));
  run();
  ASSERT_NO_FATAL_FAILURE(due(minutes(1)));
  schedule->after_push(a_repo(1));
  run();
  EXPECT_EQ(ran.size(), 3u);
  // The first wait again; the one it broke off does nothing when it ends.
  ASSERT_EQ(waits(), (Waits{minutes(2), minutes(1)}));
  due(minutes(2));
  EXPECT_EQ(ran.size(), 3u);
  due(minutes(1));
  EXPECT_EQ(ran.size(), 4u);
}

TEST_F(MaintenanceScheduleTest, APushDuringARunThatFailsIsItsNextTry) {
  forge(1);
  std::shared_ptr<MaintenanceSchedule> schedule;
  size_t runs = 0;
  outcome = [&](const RepoId& repo) {
    if (++runs > 1) return done();
    schedule->after_push(repo);
    return failed();
  };
  schedule = make();
  schedule->after_push(a_repo(1));
  run();
  EXPECT_EQ(ran.size(), 2u);
  EXPECT_TRUE(timers.empty());
}

TEST_F(MaintenanceScheduleTest, WorkLeftToTheLeasesHolderIsDoneOnlyWhenTheRecordsSaySo) {
  forge(2);
  owed = standing;
  outcome = [](const RepoId&) {
    auto out = done();
    out.built = 0;
    out.held_elsewhere = true;
    return out;
  };
  const auto schedule = make();
  schedule->after_push(a_repo(1));
  schedule->after_push(a_repo(2));
  run();
  ASSERT_EQ(waits(), (Waits{minutes(1), minutes(1)}));
  // The holder did the first; it stopped before the second.
  owed.erase(a_repo(1));
  outcome = [](const RepoId&) { return done(); };
  due(minutes(1));
  due(minutes(1));
  EXPECT_EQ(tested, repos({1, 2}));
  EXPECT_EQ(ran, repos({1, 2, 2}));
  EXPECT_TRUE(owed.empty());
  EXPECT_TRUE(timers.empty());
}

TEST_F(MaintenanceScheduleTest, ARepackShortOfSpaceIsTriedAgainAndARemainderAtOnce) {
  forge(2);
  owed = standing;
  outcome = [](const RepoId&) {
    auto out = done();
    out.left = RepackLeft::no_space;
    return out;
  };
  const auto schedule = make();
  schedule->after_push(a_repo(1));
  run();
  EXPECT_EQ(ran, repos({1}));
  EXPECT_EQ(waits(), Waits{minutes(1)});

  // Two runs roll some and leave the rest, then one leaves none.
  size_t rolls = 2;
  outcome = [&](const RepoId&) {
    auto out = done();
    if (rolls > 0) {
      --rolls;
      out.repacked = 1;
      out.left = RepackLeft::remainder;
    }
    return out;
  };
  schedule->after_push(a_repo(2));
  run();
  EXPECT_EQ(ran, repos({1, 2, 2, 2}));
  EXPECT_FALSE(owed.contains(a_repo(2)));

  // A bound too small for any roll is not asked for without end.
  owed.insert(a_repo(2));
  outcome = [](const RepoId&) {
    auto out = done();
    out.left = RepackLeft::remainder;
    return out;
  };
  schedule->after_push(a_repo(2));
  run();
  EXPECT_EQ(ran.size(), 5u);
}

TEST_F(MaintenanceScheduleTest, AStreamOfAsksDoesNotStopTheWalk) {
  forge(6);
  owed.insert(a_repo(6));
  std::shared_ptr<MaintenanceSchedule> schedule;
  size_t asks = 0;
  outcome = [&](const RepoId& repo) {
    if (repo == a_repo(1) && ++asks < 40) schedule->after_push(repo);
    return done();
  };
  schedule = make();
  schedule->after_push(a_repo(1));
  schedule->start();
  run();
  const auto walked = std::find(ran.begin(), ran.end(), a_repo(6));
  ASSERT_NE(walked, ran.end()) << "the walk never came to it";
  EXPECT_LT(walked - ran.begin(), 20) << "the walk waited for the asks to end";
}

TEST_F(MaintenanceScheduleTest, AWalkDoesNotStopWhatIsAskedFor) {
  forge(40);
  owed = standing;
  std::shared_ptr<MaintenanceSchedule> schedule;
  outcome = [&](const RepoId& repo) {
    if (repo == a_repo(3)) schedule->after_push(a_repo(30));
    return done();
  };
  schedule = make();
  schedule->start();
  run();
  ASSERT_GE(ran.size(), 5u);
  EXPECT_NE(std::find(ran.begin(), ran.begin() + 5, a_repo(30)), ran.begin() + 5) << "it waited for the walk to end";
}

TEST_F(MaintenanceScheduleTest, OneThatWaitsToBeTriedAgainIsPassedOverByTheWalk) {
  forge(2);
  owed.insert(a_repo(1));
  outcome = [](const RepoId&) { return failed(); };
  const auto schedule = make();
  schedule->after_push(a_repo(1));
  run();
  schedule->start();
  run();
  EXPECT_EQ(tested, repos({2}));
  EXPECT_EQ(ran.size(), 1u);
}

TEST_F(MaintenanceScheduleTest, FailuresPastTheBoundAreLeftToTheNextWalk) {
  forge(4);
  owed = standing;
  outcome = [](const RepoId&) { return failed(); };
  MaintenanceScheduleOptions options;
  options.waiting = 2;
  options.parked = 1;
  options.tries = 2;
  const auto schedule = make(options);
  schedule->start();
  run();
  EXPECT_EQ(ran.size(), 4u) << "failures alone made another walk";
  EXPECT_EQ(schedule->standing().retrying, 2u);
  due(minutes(1));
  due(minutes(1));
  EXPECT_EQ(schedule->standing().retrying, 0u);
  EXPECT_EQ(schedule->standing().parked.size(), 1u);
  ASSERT_EQ(waits(), Waits{hours(24)});
  outcome = [](const RepoId&) { return done(); };
  due(hours(24));
  EXPECT_TRUE(owed.empty());
}

TEST_F(MaintenanceScheduleTest, APageThatFailsIsTriedAgainFromWhereItWas) {
  forge(5);
  const auto schedule = make();
  on_test = [&] {
    if (tested.size() == 3) pages_failing = 8;
  };
  schedule->start();
  run();
  EXPECT_EQ(tested, repos({1, 2, 3}));
  // What is asked for does not wait with it.
  schedule->after_push(a_repo(5));
  run();
  EXPECT_EQ(ran, repos({5}));
  for (const auto wait : {1, 2, 4, 8, 16, 32, 60, 60}) {
    ASSERT_EQ(waits(), Waits{seconds(wait)});
    ASSERT_NO_FATAL_FAILURE(due(seconds(wait)));
  }
  EXPECT_EQ(tested, repos({1, 2, 3, 4, 5}));
}

TEST_F(MaintenanceScheduleTest, NothingIsBegunOnceStopped) {
  forge(6);
  auto schedule = make();
  on_test = [&] {
    if (tested.size() == 2) boost::asio::post(io, [&] { schedule->stop(); });
  };
  schedule->start();
  run();
  EXPECT_EQ(tested, repos({1, 2}));
  schedule->after_push(a_repo(1));
  run();
  EXPECT_TRUE(ran.empty());

  // Stopped while one waits to be tried again.
  on_test = [] {};
  outcome = [](const RepoId&) { return failed(); };
  schedule = make();
  schedule->after_push(a_repo(1));
  run();
  ASSERT_EQ(ran.size(), 1u);
  schedule->stop();
  due(minutes(1));
  EXPECT_EQ(ran.size(), 1u);
  EXPECT_EQ(tested.size(), 2u);
}

TEST_F(MaintenanceScheduleTest, StopWaitsForARepositoryBeingTested) {
  forge(1);
  const auto schedule = make();
  ilmarinen::testing::Held seam([&] { return schedule->stop_waits(); });
  on_test = [&] { seam.hold(); };
  schedule->start();
  EXPECT_TRUE(seam.stop_is_a_barrier(io, [&] { schedule->stop(); }));
}

TEST_F(MaintenanceScheduleTest, OptionsThatCannotWorkAreRefused) {
  const auto refused = [&](const std::function<void(MaintenanceScheduleOptions&)>& change) {
    MaintenanceScheduleOptions options;
    change(options);
    EXPECT_THROW(make(options), std::invalid_argument);
  };
  refused([](auto& options) { options.waiting = 0; });
  refused([](auto& options) { options.parked = 0; });
  refused([](auto& options) { options.tries = 0; });
  refused([](auto& options) { options.first = milliseconds(0); });
  refused([](auto& options) { options.daily = milliseconds(0); });
  refused([](auto& options) { options.page_first = milliseconds(0); });
  refused([](auto& options) { options.page_most = options.page_first - milliseconds(1); });
}

}  // namespace
}  // namespace ilmarinen::repo
