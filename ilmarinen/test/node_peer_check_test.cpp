//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The strict test that a node has caught up with its peers (peer_check.h), which
// an operator reads after a restore (Dagda's upgrade and restore rules for this
// release: a restored node that is alone must not take pushes):
// - a space stands only when its fresh answer says caught up, as many holders
//   as expected were compared, none is ahead and none was silent; one space
//   that does not stand fails the whole;
// - the gate into service passes a node cut off from its peers; this does not;
// - a node whose peers moved on while it was away does not pass until it has
//   what they committed;
// - no more spaces are asked together than the bound, and one not asked in
//   time says so.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/post.hpp>
#include <chrono>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dagda/test/fixtures/sim_nodes.h"
#include "ilmarinen/node/peer_check.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#include "ilmarinen/test/fixtures/sim_store.h"

namespace ilmarinen::node {
namespace {

using repo::testing::call;
using repo::testing::everyone_knows_everyone;

constexpr std::chrono::milliseconds deadline{10000};

FreshAsker asker(dagda::Context& context) {
  return [&context](const dagda::heads::SpaceId& space, std::chrono::milliseconds wait, boost::asio::any_io_executor executor,
                    std::function<void(dagda::CaughtUp)> done) {
    context.heads().caught_up(space, dagda::heads::Freshness::fresh, wait, std::move(executor), std::move(done));
  };
}

std::vector<NamedSpace> named(const std::vector<dagda::heads::SpaceId>& ids) {
  std::vector<NamedSpace> out;
  for (const auto& id : ids) out.push_back({"shard " + std::to_string(out.size()), id});
  return out;
}

// What each space that does not stand answered.
std::string told(const PeerReport& report) {
  std::string out;
  for (const auto& space : report.spaces) {
    if (space.stands) continue;
    out += space.name + ": finished " + std::to_string(space.answer.finished) + ", caught up " + std::to_string(space.answer.caught_up) + ", compared " +
           std::to_string(space.answer.peers_compared) + ", behind " + std::to_string(space.answer.behind.size()) + ", unheard " +
           std::to_string(space.answer.unheard.size()) + ", " + space.answer.why + "\n";
  }
  return out;
}

dagda::CaughtUp whole(size_t peers) {
  dagda::CaughtUp out;
  out.finished = true;
  out.caught_up = true;
  out.peers_compared = peers;
  return out;
}

class PeerCheckRule : public ::testing::Test {
 protected:
  PeerReport check(std::vector<dagda::CaughtUp> answers, size_t peers) {
    std::vector<NamedSpace> spaces;
    for (size_t i = 0; i < answers.size(); ++i) {
      dagda::heads::SpaceId id{};
      id.bytes[0] = static_cast<uint8_t>(i);
      spaces.push_back({"space " + std::to_string(i), id});
    }
    const auto made = std::make_shared<const PeerCheck>(
        spaces,
        [answers](const dagda::heads::SpaceId& space, std::chrono::milliseconds, boost::asio::any_io_executor executor,
                  std::function<void(dagda::CaughtUp)> done) { boost::asio::post(executor, [done, answer = answers.at(space.bytes[0])] { done(answer); }); },
        time);
    const auto got = call<PeerReport>(world, [&](auto executor, auto done) { made->check(peers, deadline, executor, done); });
    if (!got) ADD_FAILURE() << "never answered";
    return got.value_or(PeerReport{});
  }

  dannan::test::sim::World world{5};
  dannan::test::sim::Time time{world};
};

TEST_F(PeerCheckRule, EverySpaceComparedWithEveryPeerExpectedPasses) {
  const auto got = check({whole(2), whole(2)}, 2);
  EXPECT_TRUE(got.caught_up);
  EXPECT_EQ(got.peers, 2u);
  ASSERT_EQ(got.spaces.size(), 2u);
  EXPECT_EQ(got.spaces[1].name, "space 1");
  EXPECT_TRUE(got.spaces[0].stands && got.spaces[1].stands);
}

TEST_F(PeerCheckRule, OneSpaceThatDoesNotStandFailsTheWhole) {
  auto unfinished = whole(2);
  unfinished.finished = false;
  auto not_caught_up = whole(2);
  not_caught_up.caught_up = false;
  auto behind = whole(2);
  behind.behind.emplace_back();
  auto unheard = whole(2);
  unheard.unheard.emplace_back();
  for (const auto& wrong : {unfinished, not_caught_up, behind, unheard, whole(1), whole(0)}) {
    const auto got = check({whole(2), wrong}, 2);
    EXPECT_FALSE(got.caught_up);
    ASSERT_EQ(got.spaces.size(), 2u);
    EXPECT_TRUE(got.spaces[0].stands);
    EXPECT_FALSE(got.spaces[1].stands);
  }
}

TEST_F(PeerCheckRule, NoMoreThanTheBoundAreAskedTogetherAndOneNotAskedInTimeSaysSo) {
  std::deque<std::function<void()>> waiting;
  const auto made = std::make_shared<const PeerCheck>(
      named(std::vector<dagda::heads::SpaceId>(5)),
      [&](const dagda::heads::SpaceId&, std::chrono::milliseconds wait, boost::asio::any_io_executor executor, std::function<void(dagda::CaughtUp)> done) {
        EXPECT_GT(wait.count(), 0);
        waiting.push_back([executor, done] { boost::asio::post(executor, [done] { done(whole(2)); }); });
      },
      time, 2);
  auto got = std::make_shared<std::optional<PeerReport>>();
  made->check(2, std::chrono::seconds(1), world.io.get_executor(), [got](PeerReport report) { *got = std::move(report); });
  EXPECT_FALSE(got->has_value()) << "answered inline";
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !waiting.empty(); }));
  EXPECT_EQ(waiting.size(), 2u);
  // Past the deadline, the two asked answer: the other three are not asked.
  // The world's time moves only to an event, so one is set past the deadline.
  world.after(1500, [] {});
  (void)dagda::test::run_paced(world, [] { return false; }, std::chrono::seconds(2));
  EXPECT_EQ(waiting.size(), 2u);
  for (auto& answer : std::exchange(waiting, {})) answer();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return got->has_value(); }));
  EXPECT_TRUE(waiting.empty());
  EXPECT_FALSE((*got)->caught_up);
  ASSERT_EQ((*got)->spaces.size(), 5u);
  EXPECT_EQ(std::count_if((*got)->spaces.begin(), (*got)->spaces.end(), [](const auto& space) { return space.stands; }), 2);
  EXPECT_FALSE((*got)->spaces[4].answer.finished);
  EXPECT_FALSE((*got)->spaces[4].answer.why.empty());
}

TEST_F(PeerCheckRule, WhatWouldPassANodeAloneIsRefused) {
  const auto ask = [](const dagda::heads::SpaceId&, std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(dagda::CaughtUp)>) {};
  EXPECT_THROW(PeerCheck({}, ask, time), std::invalid_argument);
  EXPECT_THROW(PeerCheck(named({dagda::heads::SpaceId{}}), {}, time), std::invalid_argument);
  EXPECT_THROW(PeerCheck(named({dagda::heads::SpaceId{}}), ask, time, 0), std::invalid_argument);
  const auto made = std::make_shared<const PeerCheck>(named({dagda::heads::SpaceId{}}), ask, time);
  EXPECT_THROW(made->check(0, deadline, world.io.get_executor(), [](PeerReport) {}), std::invalid_argument);
  EXPECT_THROW(made->check(2, std::chrono::milliseconds(0), world.io.get_executor(), [](PeerReport) {}), std::invalid_argument);
}

class PeerCheckTest : public repo::testing::SimRepositories {
 protected:
  using SimRepositories::SimRepositories;
  PeerCheckTest() = default;
  PeerReport check(size_t node, size_t peers, std::chrono::milliseconds wait = deadline) {
    const auto made = std::make_shared<const PeerCheck>(named(repositories.at(node)->spaces()), asker(stores.api(node)), time);
    const auto got = call<PeerReport>(world, [&](auto executor, auto done) { made->check(peers, wait, executor, done); });
    if (!got) ADD_FAILURE() << "never answered";
    return got.value_or(PeerReport{});
  }
  void make_repository(size_t node) {
    repo::RepoId repo;
    repo.bytes.fill(9);
    const auto created = commit(node, {repo::CreateRepo{repo, {git::ObjectFormat::sha1, "refs/heads/main"}}});
    ASSERT_TRUE(created.done()) << created.why;
  }
};

TEST_F(PeerCheckTest, ANodeWithBothItsPeersPasses) {
  make_repository(0);
  const auto got = check(1, 2);
  EXPECT_TRUE(got.caught_up);
  ASSERT_EQ(got.spaces.size(), shards);
  for (const auto& space : got.spaces) EXPECT_EQ(space.answer.peers_compared, 2u) << space.name << ": " << space.answer.why;
}

TEST_F(PeerCheckTest, ANodeCutOffDoesNotPassAndPassesOnceItHasWhatItsPeersCommitted) {
  nodes.network().partition({{2}, {0, 1}});
  make_repository(0);
  EXPECT_FALSE(check(2, 2).caught_up);
  nodes.network().heal();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return everyone_knows_everyone(nodes); })) << "the nodes never met again";
  // Dagda's maintenance, which takes the peers' heads in a node that serves, is
  // off in this fixture: the node hears its peers again and is behind them
  // until the converged read below takes what they committed.
  const auto behind = check(2, 2, std::chrono::seconds(2));
  EXPECT_FALSE(behind.caught_up);
  EXPECT_TRUE(std::any_of(behind.spaces.begin(), behind.spaces.end(), [](const auto& space) { return !space.answer.behind.empty(); })) << told(behind);
  repo::RepoId repo;
  repo.bytes.fill(9);
  converge(2, repo);
  const auto got = check(2, 2);
  EXPECT_TRUE(got.caught_up) << told(got);
  const auto read =
      call<repo::Found<repo::MetaSlot>>(world, [&](auto executor, auto done) { repositories[2]->meta(repo, std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(read && read->finished) << (read ? read->why : "never answered");
  EXPECT_TRUE(read->value) << "passed without the repository its peers made";
}

// The same with Dagda's maintenance on, as a node that serves has it.
class PeerCheckMaintainedTest : public PeerCheckTest {
 protected:
  PeerCheckMaintainedTest() : PeerCheckTest(maintained()) {}
  static dagda::test::SimStoreOptions maintained() {
    auto out = store_options();
    out.maintenance = true;
    return out;
  }
};

TEST_F(PeerCheckMaintainedTest, ANodeBackFromAwayPassesWithNoOneAskingItToCatchUp) {
  nodes.network().partition({{2}, {0, 1}});
  make_repository(0);
  EXPECT_FALSE(check(2, 2).caught_up);
  nodes.network().heal();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return everyone_knows_everyone(nodes); })) << "the nodes never met again";
  const auto got = check(2, 2);
  EXPECT_TRUE(got.caught_up) << told(got);
}

// One node and nothing else: the gate lets it serve, this does not pass it.
TEST(PeerCheckAlone, ANodeAloneDoesNotPass) {
  dannan::test::sim::World world(31);
  dannan::test::sim::Time time{world};
  dannan::test::sim::SimNodes nodes(world, 1, {}, 0, 0, false);
  dagda::test::SimStore stores(nodes);
  nodes.start_all();
  using Opened = std::pair<std::shared_ptr<const repo::Repositories>, std::string>;
  const auto opened = call<Opened>(world, [&](auto executor, auto done) {
    repo::Repositories::open(stores.api(0), 2, deadline, executor,
                             [done](std::shared_ptr<const repo::Repositories> got, std::string why) { done({std::move(got), std::move(why)}); });
  });
  ASSERT_TRUE(opened && opened->first) << (opened ? opened->second : "never answered");
  const auto made = std::make_shared<const PeerCheck>(named(opened->first->spaces()), asker(stores.api(0)), time);
  const auto got = call<PeerReport>(world, [&](auto executor, auto done) { made->check(1, deadline, executor, done); });
  ASSERT_TRUE(got);
  EXPECT_FALSE(got->caught_up);
  for (const auto& space : got->spaces) {
    EXPECT_TRUE(space.answer.caught_up) << "Dagda passes a node alone; the peers compared are what tells";
    EXPECT_EQ(space.answer.peers_compared, 0u);
  }
}

}  // namespace
}  // namespace ilmarinen::node
