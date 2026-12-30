//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// `ilmarinend init` and a node's wait for it (design, section 4.2), on three of Dagda's simulated
// nodes: init on one node writes the shard count once, and every node then reads it and opens the
// shard spaces, where a repository made on one node is read on another; run again it takes the
// count it set; a different count is refused, naming the one the cluster has, since K is fixed
// after init. A node started before init
// waits on the directory's change notice, saying why, and finds the count once init has run on
// another node, with no read on a timer.
//
// Init also makes the first user, the administrator (section 5), with one token scoped `admin`
// whose text it gives back once (Tom, 2026-12-01); run again it finds the administrator and
// makes no second token; a name held by a user who is not an administrator is refused.

#include <gtest/gtest.h>

#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dagda/test/fixtures/sim_nodes.h"
#include "dannan/contract/time_wait.h"
#include "ilmarinen/auth/token.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/node/await_shards.h"
#include "ilmarinen/node/init.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/test/fixtures/sim_store.h"

namespace ilmarinen::node {
namespace {

using dannan::test::sim::NetworkFaults;
using dannan::test::sim::SimNodes;
using dannan::test::sim::World;
using repo::testing::call;
using repo::testing::everyone_knows_everyone;

constexpr std::chrono::milliseconds deadline{10000};
constexpr uint32_t shards = 2;

class NodeInitTest : public ::testing::Test {
 protected:
  NodeInitTest() : world(29), nodes(world, 3, faults(), 0, 0, false), stores(nodes) {
    nodes.start_all();
    if (!dagda::test::run_paced(world, [&] { return everyone_knows_everyone(nodes); })) ADD_FAILURE() << "the nodes never met";
  }

  static NetworkFaults faults() {
    NetworkFaults out;
    out.max_delay_ms = 10;
    return out;
  }

  std::optional<Initialised> init(size_t i, uint32_t count, std::string admin = "admin") {
    const auto names = directory_on(i);
    if (!names) return std::nullopt;
    return call<Initialised>(world, [&](auto executor, auto done) { initialise(names, count, Administrator{admin, 5}, deadline, executor, done); });
  }

  // Node `i`'s directory, opened once: a space opens once on a node.
  std::shared_ptr<const directory::Directory> directory_on(size_t i) {
    if (auto& held = directories[i]) return held;
    using Opened = std::pair<std::shared_ptr<const directory::Directory>, std::string>;
    const auto opened = call<Opened>(world, [&](auto executor, auto done) {
      directory::Directory::open(*directory_registers.emplace_back(std::make_unique<directory::DagdaDirectoryRegisters>(stores.api(i))), time, deadline,
                                 executor,
                                 [done](std::shared_ptr<const directory::Directory> got, std::string why) { done({std::move(got), std::move(why)}); });
    });
    if (!opened || !opened->first) ADD_FAILURE() << "node " << i << "'s directory did not open: " << (opened ? opened->second : "never answered");
    directories[i] = opened ? opened->first : nullptr;
    return directories[i];
  }

  std::shared_ptr<const repo::Repositories> repositories_on(size_t i, uint32_t count) {
    using Opened = std::pair<std::shared_ptr<const repo::Repositories>, std::string>;
    const auto opened = call<Opened>(world, [&](auto executor, auto done) {
      repo::Repositories::open(stores.api(i), count, deadline, executor,
                               [done](std::shared_ptr<const repo::Repositories> got, std::string why) { done({std::move(got), std::move(why)}); });
    });
    if (!opened || !opened->first) ADD_FAILURE() << "node " << i << "'s shards did not open: " << (opened ? opened->second : "never answered");
    return opened ? opened->first : nullptr;
  }

  // Node `i`'s view of the space brought up to its peers': a converged read.
  void converge(size_t i, const dagda::heads::SpaceId& space) {
    (void)call<dagda::HeadReadEvidence>(
        world, [&](auto executor, auto done) { stores.api(i).heads().read(space, dagda::HeadRead::converged, deadline, executor, done); });
  }

  // With every node's shard spaces open, as each daemon opens them once it reads the count, a
  // repository made on node 0 founds its shard and is read on node 2.
  void expect_serving(uint32_t count) {
    std::vector<std::shared_ptr<const repo::Repositories>> all;
    for (size_t i = 0; i < nodes.size(); ++i) {
      all.push_back(repositories_on(i, count));
      ASSERT_TRUE(all.back());
    }
    repo::RepoId repo;
    repo.bytes.fill(7);
    const auto created = call<repo::Committed>(world, [&](auto executor, auto done) {
      all[0]->commit({repo::CreateRepo{repo, {git::ObjectFormat::sha1, "refs/heads/main"}}}, false, deadline, executor, done);
    });
    ASSERT_TRUE(created && created->done()) << (created ? created->why : "never answered");
    std::optional<repo::Found<repo::MetaSlot>> got;
    for (int attempt = 0; attempt < 200 && !(got && got->finished && got->value); ++attempt) {
      converge(2, all[2]->space_of(repo));
      got = call<repo::Found<repo::MetaSlot>>(world, [&](auto executor, auto done) { all[2]->meta(repo, std::nullopt, deadline, executor, done); });
    }
    ASSERT_TRUE(got && got->finished && got->value) << (got ? got->why : "never answered");
  }

  std::optional<uint32_t> count_on(size_t i) {
    const auto directory = directory_on(i);
    if (!directory) return std::nullopt;
    for (int attempt = 0; attempt < 200; ++attempt) {
      converge(i, directory->space());
      const auto got = call<directory::Found<directory::Shards>>(world, [&](auto executor, auto done) { directory->shards(deadline, executor, done); });
      if (got && got->finished && got->value) return got->value->count;
    }
    return std::nullopt;
  }

  World world;
  dannan::test::sim::Time time{world};
  // Declared before the stores: a call that their drain ends goes on by one of these.
  std::vector<std::unique_ptr<directory::DagdaDirectoryRegisters>> directory_registers;
  SimNodes nodes;
  dagda::test::SimStore stores;
  std::map<size_t, std::shared_ptr<const directory::Directory>> directories;
};

TEST_F(NodeInitTest, InitMakesTheClusterOnceAndEveryNodeReadsIt) {
  const auto made = init(0, shards);
  ASSERT_TRUE(made && made->finished) << (made ? made->why : "never answered");
  EXPECT_EQ(made->shards, shards);
  EXPECT_FALSE(made->counted_before);
  for (size_t i = 0; i < nodes.size(); ++i) EXPECT_EQ(count_on(i), shards) << "node " << i;
  expect_serving(shards);
}

TEST_F(NodeInitTest, InitRunAgainTakesItsCountAndADifferentCountIsRefused) {
  const auto made = init(0, shards);
  ASSERT_TRUE(made && made->finished) << (made ? made->why : "never answered");
  // Node 1 holds what node 0 made before it runs init again.
  ASSERT_EQ(count_on(1), shards);
  const auto again = init(1, shards);
  ASSERT_TRUE(again && again->finished) << (again ? again->why : "never answered");
  EXPECT_TRUE(again->counted_before);

  const auto other = init(1, shards + 1);
  ASSERT_TRUE(other);
  EXPECT_FALSE(other->finished);
  EXPECT_NE(other->why.find("made with " + std::to_string(shards) + " shards"), std::string::npos) << other->why;
}

TEST_F(NodeInitTest, ANodeStartedBeforeInitWaitsAndFindsTheCountOnceItRuns) {
  const auto directory = directory_on(2);
  ASSERT_TRUE(directory);
  auto found = std::make_shared<std::optional<uint32_t>>();
  auto waits = std::make_shared<std::vector<std::string>>();
  DagdaGateHeads heads(stores.api(2));
  const auto awaiting = AwaitShards::start(
      heads, directory->space(), [directory](auto within, auto executor, auto done) { directory->shards(within, std::move(executor), std::move(done)); }, time,
      deadline,
      [this](std::chrono::milliseconds delay, std::function<void()> fn) {
        dannan::contract::TimeWait::start(world.io.get_executor(), time, time.now() + delay, std::move(fn));
      },
      AwaitShards::Retry{}, world.io.get_executor(), [waits](std::string why) { waits->push_back(std::move(why)); },
      [found](uint32_t count) { *found = count; });
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !waits->empty(); })) << "the waiting node never said why it waits";
  EXPECT_FALSE(found->has_value());

  const auto made = init(0, shards);
  ASSERT_TRUE(made && made->finished) << (made ? made->why : "never answered");
  ASSERT_TRUE(dagda::test::run_paced(
      world, [&] { return found->has_value(); }, std::chrono::minutes(5)))
      << "node 2 never found the count; it said: " << (waits->empty() ? "" : waits->back());
  EXPECT_EQ(**found, shards);
  awaiting->stop();
}

TEST_F(NodeInitTest, AShardCountOfZeroOrPastTheBoundOrABadNameIsRefusedBeforeAnythingStarts) {
  const auto names = directory_on(0);
  ASSERT_TRUE(names);
  EXPECT_THROW(initialise(names, 0, {}, deadline, world.io.get_executor(), [](Initialised) {}), std::invalid_argument);
  EXPECT_THROW(initialise(names, directory::shards_max + 1, {}, deadline, world.io.get_executor(), [](Initialised) {}), std::invalid_argument);
  EXPECT_THROW(initialise(names, shards, Administrator{"-admin", 0}, deadline, world.io.get_executor(), [](Initialised) {}), std::invalid_argument);
}

TEST_F(NodeInitTest, InitMakesTheAdministratorWithOneAdminTokenShownOnce) {
  const auto made = init(0, shards, "root");
  ASSERT_TRUE(made && made->finished) << (made ? made->why : "never answered");
  EXPECT_EQ(made->admin, "root");
  EXPECT_FALSE(made->admin_before);
  ASSERT_TRUE(made->token);
  const auto text = made->token->reveal();
  const auto parsed = auth::parse_token(std::string_view(reinterpret_cast<const char*>(text.data()), text.size()));
  ASSERT_TRUE(parsed);

  const auto names = directory_on(0);
  const auto token = call<directory::Found<directory::Token>>(world, [&](auto executor, auto done) { names->token(parsed->id, deadline, executor, done); });
  ASSERT_TRUE(token && token->finished && token->value);
  EXPECT_EQ(auth::check_token(*token->value, *parsed, 6), auth::TokenVerdict::good);
  EXPECT_EQ(token->value->scopes, std::vector<std::string>{"admin"});
  EXPECT_FALSE(token->value->expires_ns);
  const auto user = call<directory::Found<directory::Named<directory::User>>>(
      world, [&](auto executor, auto done) { names->user(token->value->user, deadline, executor, done); });
  ASSERT_TRUE(user && user->finished && user->value);
  EXPECT_TRUE(user->value->holds_name);
  EXPECT_TRUE(user->value->entry.record.admin);
  EXPECT_EQ(user->value->entry.record.name, "root");
  EXPECT_EQ(user->value->entry.record.state, directory::UserState::active);
}

TEST_F(NodeInitTest, InitRunAgainFindsTheAdministratorAndMakesNoSecondToken) {
  const auto made = init(0, shards);
  ASSERT_TRUE(made && made->finished && made->token) << (made ? made->why : "never answered");
  const auto again = init(0, shards);
  ASSERT_TRUE(again && again->finished) << (again ? again->why : "never answered");
  EXPECT_TRUE(again->counted_before);
  EXPECT_TRUE(again->admin_before);
  EXPECT_FALSE(again->token);
}

TEST_F(NodeInitTest, ANameHeldByAUserWhoIsNotAnAdministratorIsRefused) {
  const auto names = directory_on(0);
  ASSERT_TRUE(names);
  directory::User user;
  user.id = directory::UserId::random();
  user.name = "admin";
  const auto written = call<directory::Written>(world, [&](auto executor, auto done) { names->create_user(user, deadline, executor, done); });
  ASSERT_TRUE(written && written->done());
  const auto made = init(0, shards);
  ASSERT_TRUE(made);
  EXPECT_FALSE(made->finished);
  EXPECT_FALSE(made->token);
  EXPECT_NE(made->why.find("not an administrator"), std::string::npos) << made->why;
}

}  // namespace
}  // namespace ilmarinen::node
