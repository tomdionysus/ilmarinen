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
// gate cannot wedge a single-site restart. No timer: every step below is the
// world's.

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dagda/test/fixtures/sim_nodes.h"
#include "ilmarinen/node/caught_up_gate.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#include "ilmarinen/test/fixtures/sim_store.h"

namespace ilmarinen::node {
namespace {

using repo::testing::call;
using repo::testing::everyone_knows_everyone;

constexpr std::chrono::milliseconds deadline{10000};

// What the gate told, kept for the test.
struct Told {
  bool ready = false;
  std::vector<std::string> waits;
};

std::shared_ptr<CaughtUpGate> gate(dagda::Context& context, std::vector<dagda::heads::SpaceId> spaces, boost::asio::any_io_executor executor,
                                   std::shared_ptr<Told> told) {
  return CaughtUpGate::start(
      context, std::move(spaces), deadline, std::move(executor), [told](std::string why) { told->waits.push_back(std::move(why)); },
      [told] { told->ready = true; });
}

using CaughtUpGateTest = repo::testing::SimRepositories;

TEST_F(CaughtUpGateTest, ANodeCaughtUpWithItsPeersComesReady) {
  auto told = std::make_shared<Told>();
  const auto started = gate(stores.api(1), repositories[1]->spaces(), world.io.get_executor(), told);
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
  const auto started = gate(stores.api(2), repositories[2]->spaces(), world.io.get_executor(), told);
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
  const auto started = gate(stores.api(1), repositories[1]->spaces(), world.io.get_executor(), told);
  started->stop();
  (void)dagda::test::run_paced(world, [] { return false; }, std::chrono::seconds(5));
  EXPECT_FALSE(told->ready);
  EXPECT_TRUE(told->waits.empty());
}

TEST_F(CaughtUpGateTest, NoSpacesIsRefused) { EXPECT_THROW(gate(stores.api(0), {}, world.io.get_executor(), std::make_shared<Told>()), std::invalid_argument); }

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
  const auto opened = call<Opened>(world, [&](auto executor, auto done) {
    repo::Repositories::open(stores.api(0), 2, deadline, executor,
                             [done](std::shared_ptr<const repo::Repositories> got, std::string why) { done({std::move(got), std::move(why)}); });
  });
  ASSERT_TRUE(opened && opened->first) << (opened ? opened->second : "never answered");

  auto told = std::make_shared<Told>();
  const auto started = gate(stores.api(0), opened->first->spaces(), world.io.get_executor(), told);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return told->ready; })) << "never ready; it said: " << (told->waits.empty() ? "" : told->waits.back());
  started->stop();
}

}  // namespace
}  // namespace ilmarinen::node
