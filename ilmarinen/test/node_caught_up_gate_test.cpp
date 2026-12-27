//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A node's gate into service (design 4.5), on Dagda's simulated nodes: a node
// comes ready only once every space it serves has caught up with the peers it
// hears and taken their heads, so a node coming back after its peers moved on
// answers, once ready and with no peer reachable, what they committed while it
// was away. A lone node, whose spaces no peer holds, still comes ready, so the
// gate cannot wedge a single-site restart. A gate still short when its report
// time comes says which spaces, by name, and where each stands, again each
// report time until ready, and nothing once ready or stopped: a node that
// never comes ready is never silent about why. Every step below is the
// world's; time is the world's.
//
// The caught-up notice is edge-triggered (posted once the holders are asked,
// then only on a flip), so on a fake store: a notice that counts whose read
// does not finish, and no notice after it, still comes ready, the gate
// asking afresh itself; a fresh query that cannot be answered asks nothing
// more, so a space that cannot be asked never spins; each notice and each
// read's result is noted, with the space's name, what it was told and the
// peers behind; the report counts each space's notices and the time since
// the last. A read that fails fast while its space stays caught up spaces
// its fresh asks out: one round trip, doubling, never past the cap, and a
// finished read starts it over; each failure is noted with its count in a
// row, as a warning from the third, so a stuck space is never silent.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dagda/test/fixtures/sim_nodes.h"
#include "ilmarinen/node/caught_up_gate.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/repo/shard.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#include "ilmarinen/test/fixtures/sim_store.h"

namespace ilmarinen::node {
namespace {

using repo::testing::call;
using repo::testing::everyone_knows_everyone;

constexpr std::chrono::milliseconds deadline{10000};
constexpr std::chrono::milliseconds backoff_most{30000};

// What the gate told, kept for the test.
struct Told {
  bool ready = false;
  std::vector<std::string> waits;
  std::vector<std::string> notes;
  std::vector<CaughtUpGate::Level> levels;
  // The port the gate asks, kept as long as what it told.
  std::shared_ptr<GateHeads> held;
};

// The shard spaces' names, in shard order, as the composition root gives them.
std::vector<std::string> shard_names(size_t count) {
  std::vector<std::string> names;
  for (size_t shard = 0; shard < count; ++shard) names.push_back(repo::shard_name(static_cast<uint32_t>(shard)));
  return names;
}

CaughtUpGate::Now world_now(dannan::test::sim::World& world) {
  return [&world] { return dannan::contract::TimePoint(std::chrono::milliseconds(world.now_ms())); };
}

// The gate on a node's own heads; the port lives as long as the test's
// fixture, which outlives every gate in it.
std::shared_ptr<CaughtUpGate> gate(dannan::test::sim::World& world, dagda::Context& context, std::vector<dagda::heads::SpaceId> spaces,
                                   boost::asio::any_io_executor executor, std::shared_ptr<Told> told, std::chrono::milliseconds report = deadline) {
  auto names = shard_names(spaces.size());
  auto heads = std::make_shared<DagdaGateHeads>(context);
  told->held = heads;
  return CaughtUpGate::start(
      *heads, std::move(spaces), std::move(names), deadline,
      [&world](std::chrono::milliseconds delay, std::function<void()> fn) { world.after(static_cast<uint64_t>(delay.count()), std::move(fn)); },
      world_now(world), report, backoff_most, std::move(executor), [told](std::string why) { told->waits.push_back(std::move(why)); },
      [told](CaughtUpGate::Level level, std::string what) {
        told->levels.push_back(level);
        told->notes.push_back(std::move(what));
      },
      [told] { told->ready = true; });
}

using CaughtUpGateTest = repo::testing::SimRepositories;

TEST_F(CaughtUpGateTest, ANodeCaughtUpWithItsPeersComesReady) {
  auto told = std::make_shared<Told>();
  const auto started = gate(world, stores.api(1), repositories[1]->spaces(), world.io.get_executor(), told);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return told->ready; })) << "never ready; it said: " << (told->waits.empty() ? "" : told->waits.back());
  started->stop();
}

TEST_F(CaughtUpGateTest, ANodeBackFromAwayIsReadyOnlyWithWhatItsPeersCommittedMeanwhile) {
  repo::RepoId repo;
  repo.bytes.fill(9);
  nodes.network().partition({{2}, {0, 1}});
  const auto created = commit(0, {repo::CreateRepo{repo, {git::ObjectFormat::sha1, "refs/heads/main"}}});
  ASSERT_TRUE(created.done()) << created.why;
  nodes.network().heal();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return everyone_knows_everyone(nodes); })) << "the nodes never met again";

  auto told = std::make_shared<Told>();
  const auto started = gate(world, stores.api(2), repositories[2]->spaces(), world.io.get_executor(), told);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return told->ready; })) << "never ready; it said: " << (told->waits.empty() ? "" : told->waits.back());
  started->stop();

  // Ready: its own head, read with no converge, has what its peers made.
  // (Holding every node's bytes once cut off again is Dagda's owed copies,
  // not readiness.)
  const auto got =
      call<repo::Found<repo::MetaSlot>>(world, [&](auto executor, auto done) { repositories[2]->meta(repo, std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  EXPECT_TRUE(got->value) << "ready without the repository its peers made";
}

TEST_F(CaughtUpGateTest, AStoppedGateTellsNothingMore) {
  auto told = std::make_shared<Told>();
  // A report time well inside the run below: stopped, the gate reports nothing.
  const auto started = gate(world, stores.api(1), repositories[1]->spaces(), world.io.get_executor(), told, std::chrono::milliseconds(100));
  started->stop();
  (void)dagda::test::run_paced(world, [] { return false; }, std::chrono::seconds(5));
  EXPECT_FALSE(told->ready);
  EXPECT_TRUE(told->waits.empty());
}

TEST_F(CaughtUpGateTest, AGateStillShortAtItsReportTimeNamesEachShortSpaceAndWhereItStands) {
  auto told = std::make_shared<Told>();
  // Reported at 1 ms, before any space's holders can have answered over the
  // world's network: every space is short and none has had a notice.
  const auto spaces = repositories[1]->spaces();
  const auto started = gate(world, stores.api(1), spaces, world.io.get_executor(), told, std::chrono::milliseconds(1));
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return told->ready; })) << "never ready; it said: " << (told->waits.empty() ? "" : told->waits.back());
  ASSERT_FALSE(told->waits.empty()) << "short at its report time, the gate said nothing";
  const auto& first = told->waits.front();
  EXPECT_NE(first.find(std::to_string(spaces.size()) + " of " + std::to_string(spaces.size()) + " spaces short"), std::string::npos) << first;
  // A name ends at its colon, or at its generation once a notice gave one.
  for (const auto& name : shard_names(spaces.size()))
    EXPECT_TRUE(first.find(name + ":") != std::string::npos || first.find(name + " (") != std::string::npos) << name << " not named in: " << first;
  EXPECT_NE(first.find("no caught-up notice yet"), std::string::npos) << first;

  // Ready, it reports no more, however long the world runs on.
  const auto told_when_ready = told->waits.size();
  (void)dagda::test::run_paced(world, [] { return false; }, std::chrono::seconds(5));
  EXPECT_EQ(told->waits.size(), told_when_ready) << "reported after ready: " << told->waits.back();
  started->stop();
}

TEST_F(CaughtUpGateTest, NoSpacesIsRefused) {
  EXPECT_THROW(gate(world, stores.api(0), {}, world.io.get_executor(), std::make_shared<Told>()), std::invalid_argument);
}

TEST_F(CaughtUpGateTest, ANameForEachSpaceIsRequired) {
  DagdaGateHeads heads(stores.api(1));
  EXPECT_THROW(CaughtUpGate::start(
                   heads, repositories[1]->spaces(), {"one name"}, deadline,
                   [this](std::chrono::milliseconds delay, std::function<void()> fn) { world.after(static_cast<uint64_t>(delay.count()), std::move(fn)); },
                   world_now(world), deadline, backoff_most, world.io.get_executor(), [](std::string) {}, [](CaughtUpGate::Level, std::string) {}, [] {}),
               std::invalid_argument);
}

TEST_F(CaughtUpGateTest, EachNoticeAndEachReadIsNotedWithTheSpaceItIsFor) {
  auto told = std::make_shared<Told>();
  const auto spaces = repositories[1]->spaces();
  const auto started = gate(world, stores.api(1), spaces, world.io.get_executor(), told);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return told->ready; })) << "never ready; it said: " << (told->waits.empty() ? "" : told->waits.back());
  started->stop();
  for (const auto& name : shard_names(spaces.size())) {
    bool noticed = false;
    bool read = false;
    for (const auto& note : told->notes) {
      noticed = noticed ||
                (note.rfind(name + " notice 1: caught_up=", 0) == 0 && note.find(" peers_compared=") != std::string::npos &&
                 note.find(" generation=") != std::string::npos && note.find(" behind=[") != std::string::npos && note.find(" unheard=[") != std::string::npos);
      read = read || note.rfind(name + " converged read: finished", 0) == 0;
    }
    EXPECT_TRUE(noticed) << name << "'s first notice not noted";
    EXPECT_TRUE(read) << name << "'s read not noted";
  }
}

// A store's heads for one space, by hand: one caught-up notice and no other,
// a converged read that finishes as `script` says while it lasts and after it
// not the first `failing` times, each read taking `on_read`'s time, and a
// fresh query answering as `fresh` says. Everything is posted, never inline.
class FakeHeads final : public GateHeads {
 public:
  explicit FakeHeads(boost::asio::any_io_executor executor) : _executor(std::move(executor)) {}

  size_t failing = 1;
  std::vector<bool> script;
  std::function<void()> on_read = [] {};
  dagda::CaughtUp fresh = caught_up_answer();
  size_t reads = 0;
  size_t fresh_queries = 0;

  static dagda::CaughtUp caught_up_answer() {
    dagda::CaughtUp answer;
    answer.finished = true;
    answer.caught_up = true;
    answer.peers_compared = 2;
    answer.at.generation = 24;
    return answer;
  }

  // The space's one notice, as Dagda posts it once its holders are asked.
  void notify(dagda::CaughtUp answer) {
    boost::asio::post(_executor, [notice = _notice, answer] { notice(answer); });
  }

  dagda::HeadWatch watch(const dagda::heads::SpaceId&, boost::asio::any_io_executor, std::function<void(dagda::heads::HeadMoved)>) override {
    return {true, 1, ""};
  }
  void unwatch(const dagda::heads::SpaceId&, uint64_t) override {}
  dagda::CaughtUpWatch watch_caught_up(const dagda::heads::SpaceId&, boost::asio::any_io_executor, std::function<void(dagda::CaughtUp)> notice) override {
    _notice = std::move(notice);
    return {true, 2, ""};
  }
  void unwatch_caught_up(const dagda::heads::SpaceId&, uint64_t) override {}
  void caught_up(const dagda::heads::SpaceId&, dagda::heads::Freshness freshness, std::chrono::milliseconds, boost::asio::any_io_executor executor,
                 std::function<void(dagda::CaughtUp)> done) override {
    EXPECT_EQ(freshness, dagda::heads::Freshness::fresh);
    ++fresh_queries;
    boost::asio::post(executor, [done = std::move(done), answer = fresh] { done(answer); });
  }
  void read(const dagda::heads::SpaceId&, dagda::HeadRead how, std::chrono::milliseconds, boost::asio::any_io_executor executor,
            std::function<void(dagda::HeadReadEvidence)> done) override {
    EXPECT_EQ(how, dagda::HeadRead::converged);
    on_read();
    dagda::HeadReadEvidence got;
    if (!script.empty()) {
      got.finished = script.front();
      script.erase(script.begin());
      ++reads;
    } else {
      got.finished = reads++ >= failing;
    }
    if (!got.finished) got.why = "the deadline passed";
    boost::asio::post(executor, [done = std::move(done), got] { done(got); });
  }

 private:
  boost::asio::any_io_executor _executor;
  std::function<void(dagda::CaughtUp)> _notice;
};

// One space on a fake store, its timers kept and fired by hand: the report's
// every `deadline`, a fresh ask's waits never past `most`, which is less.
class FakeHeadsGateTest : public ::testing::Test {
 protected:
  using Timer = std::pair<std::chrono::milliseconds, std::function<void()>>;

  std::shared_ptr<CaughtUpGate> start_gate(std::chrono::milliseconds most = std::chrono::milliseconds(20)) {
    return CaughtUpGate::start(
        heads, {dagda::heads::SpaceId{}}, {"ilmarinen/shard/0"}, deadline,
        [this](std::chrono::milliseconds delay, std::function<void()> fn) { timers.emplace_back(delay, std::move(fn)); }, [this] { return now; }, deadline,
        most, io.get_executor(), [this](std::string why) { told.waits.push_back(std::move(why)); },
        [this](CaughtUpGate::Level level, std::string what) {
          told.levels.push_back(level);
          told.notes.push_back(std::move(what));
        },
        [this] { told.ready = true; });
  }

  // Fires the first timer of `report` or not, as asked, and runs what it
  // posts; the time it waited, or none when there was no such timer.
  std::optional<std::chrono::milliseconds> fire(bool report) {
    for (auto it = timers.begin(); it != timers.end(); ++it) {
      if ((it->first == deadline) != report) continue;
      auto timer = std::move(*it);
      timers.erase(it);
      now += timer.first;
      timer.second();
      io.restart();
      io.run();
      return timer.first;
    }
    return std::nullopt;
  }
  std::optional<std::chrono::milliseconds> fire_ask() { return fire(false); }

  // How many notes say `text`, and the levels they were given.
  std::vector<CaughtUpGate::Level> noted(const std::string& text) const {
    std::vector<CaughtUpGate::Level> found;
    for (size_t at = 0; at < told.notes.size(); ++at)
      if (told.notes[at].find(text) != std::string::npos) found.push_back(told.levels[at]);
    return found;
  }

  boost::asio::io_context io;
  FakeHeads heads{io.get_executor()};
  dannan::contract::TimePoint now{std::chrono::milliseconds(1000)};
  std::vector<Timer> timers;
  Told told;
};

TEST_F(FakeHeadsGateTest, ANoticeThatCountsWhoseReadDoesNotFinishIsAskedAfreshAndComesReady) {
  const auto started = start_gate();
  heads.notify(FakeHeads::caught_up_answer());
  io.run();
  EXPECT_TRUE(fire_ask()) << "no fresh ask was armed; it said: " << (told.waits.empty() ? "" : told.waits.back());
  EXPECT_TRUE(told.ready) << "waited for a notice that never comes; it said: " << (told.waits.empty() ? "" : told.waits.back());
  EXPECT_EQ(heads.fresh_queries, 1u);
  EXPECT_EQ(heads.reads, 2u);
  EXPECT_EQ(noted("ilmarinen/shard/0 converged read: not finished: the deadline passed (counts, 1 in a row)").size(), 1u)
      << "the read that did not finish was not noted";
  started->stop();
}

TEST_F(FakeHeadsGateTest, AFreshQueryThatCannotBeAnsweredAsksNothingMore) {
  heads.failing = 1000;
  heads.fresh = dagda::CaughtUp{};
  heads.fresh.why = "no such space open here";
  const auto started = start_gate();
  heads.notify(FakeHeads::caught_up_answer());
  io.run();
  EXPECT_TRUE(fire_ask());
  EXPECT_FALSE(fire_ask()) << "armed another ask with nothing to ask";
  EXPECT_FALSE(told.ready);
  EXPECT_EQ(heads.fresh_queries, 1u) << "asked again with nothing to ask";
  EXPECT_EQ(heads.reads, 1u);
  ASSERT_FALSE(told.waits.empty());
  EXPECT_NE(told.waits.back().find("could not be asked afresh: no such space open here"), std::string::npos) << told.waits.back();
  started->stop();
}

TEST_F(FakeHeadsGateTest, ANoticeThatDoesNotCountIsNotAskedAfresh) {
  heads.failing = 1000;
  auto behind = FakeHeads::caught_up_answer();
  behind.caught_up = false;
  behind.behind.push_back(dagda::heads::BehindPeer{});
  const auto started = start_gate();
  heads.notify(behind);
  io.run();
  EXPECT_FALSE(fire_ask()) << "a space behind waits for the notice of its flip";
  EXPECT_FALSE(told.ready);
  EXPECT_EQ(heads.fresh_queries, 0u) << "a space behind waits for the notice of its flip";
  started->stop();
}

TEST_F(FakeHeadsGateTest, TheReportCountsEachSpacesNoticesAndTheTimeSinceTheLast) {
  heads.failing = 1000;
  heads.fresh = dagda::CaughtUp{};
  heads.fresh.why = "stopping";
  const auto started = start_gate();
  heads.notify(FakeHeads::caught_up_answer());
  io.run();
  ASSERT_TRUE(fire_ask());
  ASSERT_TRUE(fire(true));
  ASSERT_FALSE(told.waits.empty());
  const auto& line = told.waits.back();
  EXPECT_NE(line.find("ilmarinen/shard/0 (generation 24, 1 notices, the last 10001 ms ago)"), std::string::npos) << line;
  started->stop();
}

TEST_F(FakeHeadsGateTest, ReadsThatFailFastSpaceTheirAsksOutUntilOneFinishes) {
  // Each read takes 3 ms, a round trip; every read fails, and every fresh
  // answer is caught up, so the gate would ask at round-trip pace.
  heads.failing = 1000;
  heads.on_read = [this] { now += std::chrono::milliseconds(3); };
  const auto started = start_gate(std::chrono::milliseconds(20));
  heads.notify(FakeHeads::caught_up_answer());
  io.run();
  std::vector<std::chrono::milliseconds> waited;
  for (int ask = 0; ask < 5; ++ask) {
    const auto wait = fire_ask();
    ASSERT_TRUE(wait) << "ask " << ask << " not armed";
    waited.push_back(*wait);
  }
  using ms = std::chrono::milliseconds;
  EXPECT_EQ(waited, (std::vector<ms>{ms(3), ms(6), ms(12), ms(20), ms(20)})) << "not one round trip, doubling, capped";
  EXPECT_EQ(heads.fresh_queries, 5u);
  EXPECT_EQ(heads.reads, 6u);
  EXPECT_EQ(noted("(counts, 1 in a row)"), (std::vector<CaughtUpGate::Level>{CaughtUpGate::Level::info}));
  EXPECT_EQ(noted("(counts, 2 in a row)"), (std::vector<CaughtUpGate::Level>{CaughtUpGate::Level::info}));
  for (const char* row : {"(counts, 3 in a row)", "(counts, 6 in a row)"})
    EXPECT_EQ(noted(row), (std::vector<CaughtUpGate::Level>{CaughtUpGate::Level::warn})) << row << ": a stuck space is warned of from the third";

  // A finished read starts the back-off over: a notice that does not count,
  // whose read finishes, then the armed ask, whose read fails once more.
  heads.script = {true, false};
  heads.failing = 0;
  auto behind = FakeHeads::caught_up_answer();
  behind.caught_up = false;
  behind.behind.push_back(dagda::heads::BehindPeer{});
  heads.notify(behind);
  io.run();
  EXPECT_EQ(fire_ask(), ms(20)) << "the ask armed before the finished read";
  EXPECT_EQ(noted("(counts, 1 in a row)").size(), 2u) << "the count did not start over";
  EXPECT_EQ(fire_ask(), ms(3)) << "the back-off did not start over at one round trip";
  EXPECT_TRUE(told.ready) << "a finished read after a counting answer comes ready";
  started->stop();
}

// One node and nothing else: no peer holds its spaces.
class LoneNodeGateTest : public ::testing::Test {
 protected:
  LoneNodeGateTest() : world(31), nodes(world, 1, {}, 0, 0, false), stores(nodes) { nodes.start_all(); }

  dannan::test::sim::World world;
  dannan::test::sim::SimNodes nodes;
  dagda::test::SimStore stores;
};

TEST_F(LoneNodeGateTest, ALoneNodeWhoseSpacesNoPeerHoldsComesReady) {
  using Opened = std::pair<std::shared_ptr<const repo::Repositories>, std::string>;
  repo::DagdaShardSpaces spaces(stores.api(0));
  const auto opened = call<Opened>(world, [&](auto executor, auto done) {
    repo::Repositories::open(spaces, 2, deadline, executor,
                             [done](std::shared_ptr<const repo::Repositories> got, std::string why) { done({std::move(got), std::move(why)}); });
  });
  ASSERT_TRUE(opened && opened->first) << (opened ? opened->second : "never answered");

  auto told = std::make_shared<Told>();
  const auto started = gate(world, stores.api(0), opened->first->spaces(), world.io.get_executor(), told);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return told->ready; })) << "never ready; it said: " << (told->waits.empty() ? "" : told->waits.back());
  started->stop();
}

}  // namespace
}  // namespace ilmarinen::node
