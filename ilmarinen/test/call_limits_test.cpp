//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//
// A call made of several steps has one limit, taken once as it starts, and
// each step is given what is left of it (Tom, 2026-12-26: "All calls are
// bounded as per the laws"): a user's record and its name; a repository found
// by its path; sign-in; the access decision; `ilmarinend init`; a node's wait for
// the shard count. Each on a time that passes with every step (PassingTime):
// a limit the steps together pass ends the call, saying so, where each step
// alone is well inside it; and a limit they fit is met with the answer.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/access/access.h"
#include "ilmarinen/auth/authenticate.h"
#include "ilmarinen/auth/token.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/limit/call_limit.h"
#include "ilmarinen/node/await_shards.h"
#include "ilmarinen/node/caught_up_gate.h"
#include "ilmarinen/node/init.h"
#include "ilmarinen/test/fixtures/passing_time.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"

namespace ilmarinen::limit {
namespace {

using ilmarinen::testing::PassingTime;
using repo::testing::call;
using std::chrono::seconds;

constexpr const char* past = "past its deadline";

TEST(CallLimitTest, WhatIsLeftFallsWithTheTimeAndEndsAtNone) {
  dannan::test::SteppedTime time;
  const CallLimit limit(time, seconds(10));
  EXPECT_EQ(limit.left(), seconds(10));
  time.advance(seconds(4));
  EXPECT_EQ(limit.left(), seconds(6));
  time.advance(seconds(6));
  EXPECT_FALSE(limit.left());
  time.advance(seconds(1));
  EXPECT_FALSE(limit.left());
}

class CallLimitsTest : public repo::testing::SimRepositories {
 protected:
  static constexpr std::chrono::milliseconds limit{10000};

  void SetUp() override {
    names = open(0);
    ASSERT_TRUE(names);
    ada = make_user("ada");
    bob = make_user("bob");
    record.id = directory::RepoId::random();
    record.owner = directory::Owner::of(ada.id);
    record.name = "engine";
    record.visibility = directory::Visibility::private_;
    write([&](auto executor, auto done) { names->create_repo(record, deadline, executor, done); });
    write([&](auto executor, auto done) { names->set_access(record.id, bob.id, directory::Access{directory::AccessLevel::read}, deadline, executor, done); });
  }

  // The directory's space opened at `node`, which each node does for itself.
  std::shared_ptr<const directory::Directory> open(size_t node) {
    using Opened = std::pair<std::shared_ptr<const directory::Directory>, std::string>;
    const auto opened = call<Opened>(world, [&](auto executor, auto done) {
      directory::Directory::open(stores.api(node), time, deadline, executor,
                                 [done](std::shared_ptr<const directory::Directory> got, std::string why) { done({std::move(got), std::move(why)}); });
    });
    if (opened && opened->first) return opened->first;
    ADD_FAILURE() << "node " << node << "'s directory did not open: " << (opened ? opened->second : "never answered");
    return nullptr;
  }

  template <class Start>
  void write(Start&& start) {
    const auto written = call<directory::Written>(world, start);
    ASSERT_TRUE(written && written->done()) << (written ? written->why + written->conflict : "never answered");
  }

  directory::User make_user(const std::string& name) {
    directory::User user;
    user.id = directory::UserId::random();
    user.name = name;
    write([&](auto executor, auto done) { names->create_user(user, deadline, executor, done); });
    return user;
  }

  // The same space, by a time that moves on by `each` at every look.
  std::shared_ptr<const directory::Directory> passing(std::chrono::milliseconds each) {
    times.push_back(std::make_unique<PassingTime>(each));
    return std::make_shared<const directory::Directory>(stores.api(0), *times.back(), names->space());
  }

  std::vector<std::unique_ptr<PassingTime>> times;
  std::shared_ptr<const directory::Directory> names;
  directory::User ada, bob;
  directory::Repo record;
};

TEST_F(CallLimitsTest, AUserAndItsNameAreReadInOneLimit) {
  using Read = directory::Found<directory::Named<directory::User>>;
  const auto late = call<Read>(world, [&, d = passing(seconds(6))](auto executor, auto done) { d->user(ada.id, limit, executor, done); });
  ASSERT_TRUE(late);
  EXPECT_FALSE(late->finished);
  EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
  const auto fits = call<Read>(world, [&, d = passing(seconds(4))](auto executor, auto done) { d->user(ada.id, limit, executor, done); });
  ASSERT_TRUE(fits && fits->finished && fits->value) << (fits ? fits->why : "never answered");
  EXPECT_TRUE(fits->value->holds_name);
}

TEST_F(CallLimitsTest, ARepositoryIsFoundByItsPathInOneLimit) {
  using Read = directory::Found<directory::Entry<directory::Repo>>;
  const auto late = call<Read>(world, [&, d = passing(seconds(4))](auto executor, auto done) { d->repo_at_path("ada", "engine", limit, executor, done); });
  ASSERT_TRUE(late);
  EXPECT_FALSE(late->finished);
  EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
  const auto fits = call<Read>(world, [&, d = passing(seconds(3))](auto executor, auto done) { d->repo_at_path("ada", "engine", limit, executor, done); });
  ASSERT_TRUE(fits && fits->finished && fits->value) << (fits ? fits->why : "never answered");
  EXPECT_EQ(fits->value->record.id, record.id);
}

TEST_F(CallLimitsTest, SignInReadsTheTokenAndItsUserInOneLimit) {
  const auto made = auth::make_token(ada.id, "test", {"repo:write"}, std::nullopt, 0);
  write([&](auto executor, auto done) { names->add_token(made.record, deadline, executor, done); });
  const auto text = made.text.reveal();
  const std::string field = "Bearer " + std::string(reinterpret_cast<const char*>(text.data()), text.size());
  const auto sign_in = [&](std::chrono::milliseconds each) {
    return call<auth::Authenticated>(world, [&, d = passing(each)](auto executor, auto done) { auth::authenticate(d, field, 1, limit, executor, done); });
  };
  const auto late = sign_in(seconds(3));
  ASSERT_TRUE(late);
  EXPECT_EQ(late->result, auth::Authenticated::Result::failed);
  EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
  const auto fits = sign_in(seconds(1));
  ASSERT_TRUE(fits);
  EXPECT_EQ(fits->result, auth::Authenticated::Result::user) << fits->why;
}

TEST_F(CallLimitsTest, TheAccessDecisionIsMadeInOneLimit) {
  const auto decide = [&](std::chrono::milliseconds each) {
    return call<access::Resolved>(world, [&, d = passing(each)](auto executor, auto done) {
      access::resolve(d, "ada", "engine", bob, directory::AccessLevel::write, limit, executor, done);
    });
  };
  const auto late = decide(seconds(2));
  ASSERT_TRUE(late);
  EXPECT_FALSE(late->finished);
  EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
  const auto fits = decide(seconds(1));
  ASSERT_TRUE(fits && fits->finished) << (fits ? fits->why : "never answered");
  EXPECT_EQ(fits->level, directory::AccessLevel::read);
}

TEST_F(CallLimitsTest, InitIsDoneInOneLimit) {
  const auto init = [&](std::chrono::milliseconds each) {
    return call<node::Initialised>(
        world, [&, d = passing(each)](auto executor, auto done) { node::initialise(d, shards, node::Administrator{"admin", 5}, limit, executor, done); });
  };
  const auto late = init(seconds(4));
  ASSERT_TRUE(late);
  EXPECT_FALSE(late->finished);
  EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
  const auto fits = init(std::chrono::milliseconds(100));
  ASSERT_TRUE(fits);
  EXPECT_TRUE(fits->finished) << fits->why;
}

// The count is never set, so the wait goes on: its first read is of the count
// alone. Another node's write then moves the head, and the read that follows
// takes the peers' heads first and the count after, in one limit.
TEST_F(CallLimitsTest, AWaitForTheShardCountReadsItInOneLimit) {
  auto found = std::make_shared<std::optional<uint32_t>>();
  auto waits = std::make_shared<std::vector<std::string>>();
  const auto said_past = [waits] {
    return std::any_of(waits->begin(), waits->end(), [](const std::string& why) { return why.find(past) != std::string::npos; });
  };
  const auto slow = passing(seconds(6));
  node::DagdaGateHeads heads(stores.api(0));
  const auto awaiting = node::AwaitShards::start(
      heads, slow->space(), [slow](auto within, auto executor, auto done) { slow->shards(within, std::move(executor), std::move(done)); }, *times.back(), limit,
      world.io.get_executor(), [waits](std::string why) { waits->push_back(std::move(why)); }, [found](uint32_t count) { *found = count; });
  const auto other = open(1);
  ASSERT_TRUE(other);
  directory::User eve;
  eve.id = directory::UserId::random();
  eve.name = "eve";
  write([&](auto executor, auto done) { other->create_user(eve, deadline, executor, done); });
  EXPECT_TRUE(dagda::test::run_paced(world, said_past)) << (waits->empty() ? "it said nothing" : waits->back());
  awaiting->stop();
  EXPECT_FALSE(found->has_value());
}

}  // namespace
}  // namespace ilmarinen::limit
