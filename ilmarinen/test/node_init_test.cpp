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
//
// The whole of init founds first (cluster model, 4.4), over a scripted act: "already founded" on
// this node is taken as done, so a run cut off after the act is finished by the next; a founded
// peer, old stores or no answer end it before the directory is opened; and an argument init
// refuses is refused before the act is asked.

#include <gtest/gtest.h>

#include <boost/asio/post.hpp>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dagda/test/fixtures/sim_nodes.h"
#include "ilmarinen/auth/token.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/node/await_shards.h"
#include "ilmarinen/node/found_act.h"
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

// Answers as told, and counts the times it was asked.
class ScriptedFoundAct : public FoundAct {
 public:
  explicit ScriptedFoundAct(FoundAnswer answer) : _answer(std::move(answer)) {}
  void found(std::chrono::milliseconds, boost::asio::any_io_executor executor, std::function<void(FoundAnswer)> done) override {
    ++asked;
    boost::asio::post(executor, [answer = _answer, done = std::move(done)] { done(answer); });
  }
  int asked = 0;

 private:
  FoundAnswer _answer;
};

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

  // The whole of init on node 0 over `act`; `opened` counts the times it asked for the directory.
  std::optional<Initialised> make(FoundAct& act, uint32_t count = shards) {
    const auto names = directory_on(0);
    if (!names) return std::nullopt;
    const OpenNames open = [this, names](auto, auto executor, auto done) {
      ++opened;
      boost::asio::post(executor, [names, done] { done(names, ""); });
    };
    return call<Initialised>(world, [&](auto executor, auto done) { make_cluster(act, open, count, Administrator{"admin", 5}, deadline, executor, done); });
  }

  // `answer` ends init before the directory is asked for, and nothing is made: an init run after it
  // is the first to write the count and to make the administrator.
  void expect_ended(FoundAnswer answer, const std::string& said) {
    ScriptedFoundAct act(std::move(answer));
    const auto made = make(act);
    ASSERT_TRUE(made);
    EXPECT_FALSE(made->finished);
    EXPECT_FALSE(made->token);
    EXPECT_NE(made->why.find(said), std::string::npos) << made->why;
    EXPECT_EQ(act.asked, 1);
    EXPECT_EQ(opened, 0);
    const auto after = init(0, shards);
    ASSERT_TRUE(after && after->finished) << (after ? after->why : "never answered");
    EXPECT_FALSE(after->counted_before) << "the refused init wrote the shard count";
    EXPECT_FALSE(after->admin_before) << "the refused init made the administrator";
    EXPECT_TRUE(after->token);
  }

  // Node `i`'s directory, opened once: a space opens once on a node.
  std::shared_ptr<const directory::Directory> directory_on(size_t i) {
    if (auto& held = directories[i]) return held;
    using Opened = std::pair<std::shared_ptr<const directory::Directory>, std::string>;
    const auto got = call<Opened>(world, [&](auto executor, auto done) {
      directory::Directory::open(stores.api(i), deadline, executor, [done](std::shared_ptr<const directory::Directory> directory, std::string why) {
        done({std::move(directory), std::move(why)});
      });
    });
    if (!got || !got->first) ADD_FAILURE() << "node " << i << "'s directory did not open: " << (got ? got->second : "never answered");
    directories[i] = got ? got->first : nullptr;
    return directories[i];
  }

  std::shared_ptr<const repo::Repositories> repositories_on(size_t i, uint32_t count) {
    using Opened = std::pair<std::shared_ptr<const repo::Repositories>, std::string>;
    const auto got = call<Opened>(world, [&](auto executor, auto done) {
      repo::Repositories::open(stores.api(i), count, deadline, executor, [done](std::shared_ptr<const repo::Repositories> repositories, std::string why) {
        done({std::move(repositories), std::move(why)});
      });
    });
    if (!got || !got->first) ADD_FAILURE() << "node " << i << "'s shards did not open: " << (got ? got->second : "never answered");
    return got ? got->first : nullptr;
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
  SimNodes nodes;
  dagda::test::SimStore stores;
  std::map<size_t, std::shared_ptr<const directory::Directory>> directories;
  int opened = 0;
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
      heads, directory->space(), [directory](auto within, auto executor, auto done) { directory->shards(within, std::move(executor), std::move(done)); },
      deadline, world.io.get_executor(), [waits](std::string why) { waits->push_back(std::move(why)); }, [found](uint32_t count) { *found = count; });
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

TEST_F(NodeInitTest, TheClusterIsFoundedThenCountedThenGivenItsAdministrator) {
  ScriptedFoundAct act({FoundAnswer::Outcome::founded, "", ""});
  const auto made = make(act);
  ASSERT_TRUE(made && made->finished) << (made ? made->why : "never answered");
  EXPECT_EQ(act.asked, 1);
  EXPECT_FALSE(made->founded_before);
  EXPECT_FALSE(made->counted_before);
  EXPECT_TRUE(made->token);
  EXPECT_EQ(count_on(0), shards);
}

TEST_F(NodeInitTest, ARunCutOffAfterTheActIsFinishedByTheNext) {
  ScriptedFoundAct act({FoundAnswer::Outcome::already_founded, "", ""});
  const auto made = make(act);
  ASSERT_TRUE(made && made->finished) << (made ? made->why : "never answered");
  EXPECT_TRUE(made->founded_before);
  EXPECT_FALSE(made->counted_before);
  EXPECT_TRUE(made->token);
}

TEST_F(NodeInitTest, AFoundedPeerIsNamedAndNothingIsMadeHere) { expect_ended({FoundAnswer::Outcome::already_founded, "node-b", ""}, "node-b"); }

// Else an operator of one node would be made administrator of a cluster that
// has its own.
TEST_F(NodeInitTest, ANodeThatJoinedAnothersClusterMakesNothingThere) { expect_ended({FoundAnswer::Outcome::joined, "", ""}, "did not found"); }

TEST_F(NodeInitTest, OldStoresAreRefusedAndNothingIsMade) {
  expect_ended({FoundAnswer::Outcome::holds_stores, "", "a store of version 8"}, "a store of version 8");
}

TEST_F(NodeInitTest, AnActThatDoesNotAnswerIsNotTakenAsDone) { expect_ended({FoundAnswer::Outcome::unfinished, "", "no answer in time"}, "no answer in time"); }

TEST_F(NodeInitTest, ADirectoryThatDoesNotOpenIsSaid) {
  ScriptedFoundAct act({FoundAnswer::Outcome::founded, "", ""});
  const OpenNames closed = [](auto, auto executor, auto done) { boost::asio::post(executor, [done] { done(nullptr, "the store is shut"); }); };
  const auto made = call<Initialised>(world, [&](auto executor, auto done) { make_cluster(act, closed, shards, {}, deadline, executor, done); });
  ASSERT_TRUE(made);
  EXPECT_FALSE(made->finished);
  EXPECT_NE(made->why.find("the store is shut"), std::string::npos) << made->why;
}

TEST_F(NodeInitTest, ABadCountOrNameIsRefusedBeforeTheActIsAsked) {
  ScriptedFoundAct act({FoundAnswer::Outcome::founded, "", ""});
  const OpenNames never = [](auto, auto, auto) { ADD_FAILURE() << "the directory was asked for"; };
  const auto executor = world.io.get_executor();
  EXPECT_THROW(make_cluster(act, never, 0, {}, deadline, executor, [](Initialised) {}), std::invalid_argument);
  EXPECT_THROW(make_cluster(act, never, directory::shards_max + 1, {}, deadline, executor, [](Initialised) {}), std::invalid_argument);
  EXPECT_THROW(make_cluster(act, never, shards, Administrator{"-admin", 0}, deadline, executor, [](Initialised) {}), std::invalid_argument);
  EXPECT_EQ(act.asked, 0);
}

}  // namespace
}  // namespace ilmarinen::node
