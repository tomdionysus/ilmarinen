//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//
// A call made of several steps has one limit, taken once as it starts, and
// each step is given what is left of it (Tom, 2026-12-26: "All calls are
// bounded as per the laws"): a user's record and its name; a repository's; a
// repository found by its path; a page of each list of the directory whose items
// take reads of their own; an index written; a user removed; sign-in; the access
// decision; `ilmarinend init`; a node's wait for the shard count. Each step's
// deadline is recorded as the call gives it (RecordedRegisters), on a clock that
// moves only as a step is answered: every one ends where the whole call does, and
// a step whose time is gone is never begun, the call saying so.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <set>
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
#include "ilmarinen/test/fixtures/recorded_registers.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"

namespace ilmarinen::limit {
namespace {

using ilmarinen::testing::RecordedRegisters;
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

// The store's heads, whose converged read takes `took` of a recorder's clock.
// It notes when each began, what it was given, and the directory's call that
// its answer led to.
class SlowHeads final : public node::GateHeads {
 public:
  struct Read {
    dannan::contract::TimePoint began;
    std::chrono::milliseconds given;
    std::optional<RecordedRegisters::Step> then;
  };

  SlowHeads(dagda::Context& context, RecordedRegisters& recorded, std::chrono::milliseconds took) : _to(context), _recorded(recorded), _took(took) {}

  dagda::HeadWatch watch(const dagda::heads::SpaceId& space, boost::asio::any_io_executor executor,
                         std::function<void(dagda::heads::HeadMoved)> notice) override {
    return _to.watch(space, std::move(executor), std::move(notice));
  }
  void unwatch(const dagda::heads::SpaceId& space, uint64_t token) override { _to.unwatch(space, token); }
  dagda::CaughtUpWatch watch_caught_up(const dagda::heads::SpaceId& space, boost::asio::any_io_executor executor,
                                       std::function<void(dagda::CaughtUp)> notice) override {
    return _to.watch_caught_up(space, std::move(executor), std::move(notice));
  }
  void unwatch_caught_up(const dagda::heads::SpaceId& space, uint64_t token) override { _to.unwatch_caught_up(space, token); }
  void caught_up(const dagda::heads::SpaceId& space, dagda::heads::Freshness freshness, std::chrono::milliseconds deadline,
                 boost::asio::any_io_executor executor, std::function<void(dagda::CaughtUp)> done) override {
    _to.caught_up(space, freshness, deadline, std::move(executor), std::move(done));
  }
  void read(const dagda::heads::SpaceId& space, dagda::HeadRead how, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
            std::function<void(dagda::HeadReadEvidence)> done) override {
    const auto began = _recorded.time().now();
    _to.read(space, how, deadline, std::move(executor), [this, began, deadline, done = std::move(done)](dagda::HeadReadEvidence evidence) {
      _recorded.pass(_took);
      const auto before = _recorded.steps().size();
      done(std::move(evidence));
      const auto steps = _recorded.steps();
      reads.push_back({began, deadline, steps.size() > before ? std::optional(steps[before]) : std::nullopt});
    });
  }

  // Told and read on the test's thread, which runs the world.
  std::vector<Read> reads;

 private:
  node::DagdaGateHeads _to;
  RecordedRegisters& _recorded;
  const std::chrono::milliseconds _took;
};

// What the calls under test stand on. The fixture's first base, so it outlives
// the stores' drain, where a call may still end.
struct OwnRecorders {
  std::vector<std::unique_ptr<RecordedRegisters>> recorders;
  std::vector<std::unique_ptr<SlowHeads>> slow_heads;
};

class CallLimitsTest : protected OwnRecorders, public repo::testing::SimRepositories {
 protected:
  // The calls a round made, by kind; a call's rounds, in order.
  using Round = std::set<std::string>;
  using Rounds = std::vector<Round>;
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
      directory::Directory::open(registers(node), time, deadline, executor,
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

  // The same space, each round of whose calls takes `each`.
  std::shared_ptr<const directory::Directory> recorded(std::chrono::milliseconds each) {
    recorders.push_back(std::make_unique<RecordedRegisters>(registers(0), each));
    return std::make_shared<const directory::Directory>(*recorders.back(), recorders.back()->time(), names->space());
  }

  // `start` on a directory whose rounds take `each`: it makes `rounds`, and
  // every call in them ends where the limit of the whole does.
  template <class Answer, class Start>
  std::optional<Answer> bounded(std::chrono::milliseconds each, const Rounds& rounds, Start start) {
    const auto directory = recorded(each);
    const auto& recorder = *recorders.back();
    const auto ends = recorder.time().now() + limit;
    const auto answer = call<Answer>(world, [&](auto executor, auto done) { start(directory, executor, done); });
    EXPECT_TRUE(answer) << "never answered";
    EXPECT_EQ(recorder.rounds(), rounds);
    for (const auto& step : recorder.steps())
      EXPECT_EQ(step.ends(), ends) << step.what << " was given " << step.given.count() << " ms, "
                                   << std::chrono::duration_cast<std::chrono::milliseconds>(ends - step.began).count() << " ms before the limit";
    return answer ? std::optional<Answer>(*answer) : std::nullopt;
  }
  // With time for all of `rounds`.
  template <class Answer, class Start>
  std::optional<Answer> in_time(const Rounds& rounds, Start start) {
    return bounded<Answer>(std::chrono::milliseconds(100), rounds, start);
  }
  // With the limit used up as the last of `rounds` would begin: it never does.
  template <class Answer, class Start>
  std::optional<Answer> too_late(Rounds rounds, Start start) {
    rounds.pop_back();
    const auto before = static_cast<int64_t>(rounds.size());
    return bounded<Answer>(std::chrono::milliseconds((limit.count() + before - 1) / before), rounds, start);
  }

  // A page of `items`, by its list and its items' own reads together.
  template <class T, class Start>
  void expect_page(size_t items, const Rounds& rounds, Start start) {
    const auto late = too_late<directory::Listed<T>>(rounds, start);
    ASSERT_TRUE(late);
    EXPECT_FALSE(late->finished);
    EXPECT_TRUE(late->items.empty());
    EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
    const auto fits = in_time<directory::Listed<T>>(rounds, start);
    ASSERT_TRUE(fits && fits->finished) << (fits ? fits->why : "never answered");
    EXPECT_EQ(fits->items.size(), items);
  }

  // A token of `user`, in the directory.
  directory::Token make_token(const directory::User& user) {
    auto made = auth::make_token(user.id, "test", {"repo:read"}, std::nullopt, 0);
    write([&](auto executor, auto done) { names->add_token(made.record, deadline, executor, done); });
    return made.record;
  }

  std::shared_ptr<const directory::Directory> names;
  directory::User ada, bob;
  directory::Repo record;
};

TEST_F(CallLimitsTest, AUserAndItsNameAreReadInOneLimit) {
  using Read = directory::Found<directory::Named<directory::User>>;
  const Rounds rounds{{"get user/"}, {"get owner-name/"}};
  const auto read = [&](const auto& d, auto executor, auto done) { d->user(ada.id, limit, executor, done); };
  const auto late = too_late<Read>(rounds, read);
  ASSERT_TRUE(late);
  EXPECT_FALSE(late->finished);
  EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
  const auto fits = in_time<Read>(rounds, read);
  ASSERT_TRUE(fits && fits->finished && fits->value) << (fits ? fits->why : "never answered");
  EXPECT_TRUE(fits->value->holds_name);
}

TEST_F(CallLimitsTest, ARepositoryIsFoundByItsPathInOneLimit) {
  using Read = directory::Found<directory::Entry<directory::Repo>>;
  const Rounds rounds{{"get owner-name/"}, {"get repo-name/"}, {"get repo/", "get deleted-repo/"}};
  const auto read = [&](const auto& d, auto executor, auto done) { d->repo_at_path("ada", "engine", limit, executor, done); };
  const auto late = too_late<Read>(rounds, read);
  ASSERT_TRUE(late);
  EXPECT_FALSE(late->finished);
  EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
  const auto fits = in_time<Read>(rounds, read);
  ASSERT_TRUE(fits && fits->finished && fits->value) << (fits ? fits->why : "never answered");
  EXPECT_EQ(fits->value->record.id, record.id);
}

// The record, then its deletion's marker at the head it was read at.
TEST_F(CallLimitsTest, ARepositoryIsFoundByItsIdInOneLimit) {
  using Read = directory::Found<directory::Entry<directory::Repo>>;
  const Rounds rounds{{"get repo/"}, {"get deleted-repo/"}};
  const auto read = [&](const auto& d, auto executor, auto done) { d->repo(record.id, limit, executor, done); };
  const auto late = too_late<Read>(rounds, read);
  ASSERT_TRUE(late);
  EXPECT_FALSE(late->finished);
  EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
  const auto fits = in_time<Read>(rounds, read);
  ASSERT_TRUE(fits && fits->finished && fits->value) << (fits ? fits->why : "never answered");
  EXPECT_EQ(fits->value->record.id, record.id);
}

TEST_F(CallLimitsTest, ARepositoryAndItsNameAreReadInOneLimit) {
  using Read = directory::Found<directory::Named<directory::Repo>>;
  const Rounds rounds{{"get repo/"}, {"get repo-name/", "get deleted-repo/"}};
  const auto read = [&](const auto& d, auto executor, auto done) { d->named_repo(record.id, limit, executor, done); };
  const auto late = too_late<Read>(rounds, read);
  ASSERT_TRUE(late);
  EXPECT_FALSE(late->finished);
  EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
  const auto fits = in_time<Read>(rounds, read);
  ASSERT_TRUE(fits && fits->finished && fits->value) << (fits ? fits->why : "never answered");
  EXPECT_TRUE(fits->value->holds_name);
}

TEST_F(CallLimitsTest, APageOfUsersIsReadInOneLimit) {
  expect_page<directory::Named<directory::User>>(2, {{"list user/"}, {"get owner-name/"}},
                                                 [&](const auto& d, auto executor, auto done) { d->users(std::nullopt, 10, limit, executor, done); });
}

TEST_F(CallLimitsTest, APageOfAnOwnersRepositoriesIsReadInOneLimit) {
  expect_page<directory::Entry<directory::Repo>>(1, {{"list repo-name/"}, {"get repo/", "get deleted-repo/"}}, [&](const auto& d, auto executor, auto done) {
    d->repos_of(directory::Owner::of(ada.id), std::nullopt, 10, limit, executor, done);
  });
}

TEST_F(CallLimitsTest, APageOfRepositoriesIsReadInOneLimit) {
  expect_page<directory::Entry<directory::Repo>>(1, {{"list repo/"}, {"get deleted-repo/"}},
                                                 [&](const auto& d, auto executor, auto done) { d->repos(std::nullopt, 10, limit, executor, done); });
}

TEST_F(CallLimitsTest, APageOfAUsersTokensIsReadInOneLimit) {
  (void)make_token(bob);
  expect_page<directory::Entry<directory::Token>>(1, {{"list user-token/"}, {"get token/"}}, [&](const auto& d, auto executor, auto done) {
    d->tokens_of(bob.id, std::nullopt, 10, limit, executor, done);
  });
}

// A list, the entries' reads, and the write of those that are missing: here one,
// of a token written with none.
TEST_F(CallLimitsTest, AnIndexIsReadAndWrittenInOneLimit) {
  const auto token = auth::make_token(bob.id, "old", {"repo:read"}, std::nullopt, 0).record;
  const auto put = call<dagda::RegisterEvidence>(world, [&](auto executor, auto done) {
    stores.api(0).registers().commit(names->space(), {dagda::heads::RegisterOp::put(directory::token_key(token.id), directory::encode(token))}, deadline,
                                     executor, done);
  });
  ASSERT_TRUE(put && put->mutation.finished);
  const Rounds rounds{{"list token/"}, {"get user-token/"}, {"commit"}};
  const auto index = [&](const auto& d, auto executor, auto done) { d->index_owned(directory::Owned::token, std::nullopt, 10, limit, executor, done); };
  const auto late = too_late<directory::Indexed>(rounds, index);
  ASSERT_TRUE(late);
  EXPECT_FALSE(late->finished);
  EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
  const auto fits = in_time<directory::Indexed>(rounds, index);
  ASSERT_TRUE(fits && fits->finished) << (fits ? fits->why : "never answered");
  EXPECT_EQ(fits->written, 1u) << "the late call wrote nothing";
}

// What the user owns, its tokens and its keys are read, then all is removed in
// one commit, which a limit the reads used up never starts.
TEST_F(CallLimitsTest, AUserIsRemovedInOneLimit) {
  using Read = directory::Found<directory::Named<directory::User>>;
  (void)make_token(bob);
  const auto read_bob = [&] { return call<Read>(world, [&](auto executor, auto done) { names->user(bob.id, deadline, executor, done); }); };
  const auto there = read_bob();
  ASSERT_TRUE(there && there->finished && there->value);
  const Rounds rounds{{"list repo-name/"}, {"list user-token/"}, {"get token/"}, {"list user-key/"}, {"commit"}};
  const auto remove = [&](const auto& d, auto executor, auto done) { d->delete_user(*there->value, limit, executor, done); };
  const auto late = too_late<directory::Written>(rounds, remove);
  ASSERT_TRUE(late);
  EXPECT_EQ(late->outcome, directory::Written::Outcome::failed);
  EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
  const auto still = read_bob();
  EXPECT_TRUE(still && still->finished && still->value) << "a removal past its limit removed the user";
  const auto fits = in_time<directory::Written>(rounds, remove);
  ASSERT_TRUE(fits && fits->done()) << (fits ? fits->why + fits->conflict : "never answered");
}

TEST_F(CallLimitsTest, SignInReadsTheTokenAndItsUserInOneLimit) {
  const auto made = auth::make_token(ada.id, "test", {"repo:write"}, std::nullopt, 0);
  write([&](auto executor, auto done) { names->add_token(made.record, deadline, executor, done); });
  const auto text = made.text.reveal();
  const std::string field = "Bearer " + std::string(reinterpret_cast<const char*>(text.data()), text.size());
  const Rounds rounds{{"get token/"}, {"get user/"}, {"get owner-name/"}};
  const auto sign_in = [&](const auto& d, auto executor, auto done) { auth::authenticate(d, field, 1, limit, executor, done); };
  const auto late = too_late<auth::Authenticated>(rounds, sign_in);
  ASSERT_TRUE(late);
  EXPECT_EQ(late->result, auth::Authenticated::Result::failed);
  EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
  const auto fits = in_time<auth::Authenticated>(rounds, sign_in);
  ASSERT_TRUE(fits);
  EXPECT_EQ(fits->result, auth::Authenticated::Result::user) << fits->why;
}

TEST_F(CallLimitsTest, TheAccessDecisionIsMadeInOneLimit) {
  const Rounds rounds{{"get owner-name/"}, {"get repo-name/"}, {"get repo/", "get deleted-repo/"}, {"get access/"}};
  const auto decide = [&](const auto& d, auto executor, auto done) {
    access::resolve(d, "ada", "engine", bob, directory::AccessLevel::write, limit, executor, done);
  };
  const auto late = too_late<access::Resolved>(rounds, decide);
  ASSERT_TRUE(late);
  EXPECT_FALSE(late->finished);
  EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
  const auto fits = in_time<access::Resolved>(rounds, decide);
  ASSERT_TRUE(fits && fits->finished) << (fits ? fits->why : "never answered");
  EXPECT_EQ(fits->level, directory::AccessLevel::read);
}

// The late run writes the count, so the next finds it there and reads it.
TEST_F(CallLimitsTest, InitIsDoneInOneLimit) {
  const auto init = [&](const auto& d, auto executor, auto done) { node::initialise(d, shards, node::Administrator{"admin", 5}, limit, executor, done); };
  const auto late = too_late<node::Initialised>({{"commit"}, {"get owner-name/"}, {"commit"}}, init);
  ASSERT_TRUE(late);
  EXPECT_FALSE(late->finished);
  EXPECT_NE(late->why.find(past), std::string::npos) << late->why;
  const auto fits = in_time<node::Initialised>({{"commit"}, {"get settings/"}, {"get owner-name/"}, {"commit"}}, init);
  ASSERT_TRUE(fits);
  EXPECT_TRUE(fits->finished) << fits->why;
}

// The count is never set, so the wait goes on: its first read is of the count
// alone. Another node's write then moves the head, and the read that follows
// takes the peers' heads first and the count after, in one limit: the count is
// given what the heads left, and is not begun when they left nothing.
TEST_F(CallLimitsTest, AWaitForTheShardCountReadsItInOneLimit) {
  const auto other = open(1);
  ASSERT_TRUE(other);
  const auto wait_past = [&](std::chrono::milliseconds took, const std::string& name) {
    const auto waits = std::make_shared<std::vector<std::string>>();
    const auto found = std::make_shared<std::optional<uint32_t>>();
    const auto directory = recorded(std::chrono::milliseconds(0));
    auto& heads = *slow_heads.emplace_back(std::make_unique<SlowHeads>(stores.api(0), *recorders.back(), took));
    const auto awaiting = node::AwaitShards::start(
        heads, directory->space(), [directory](auto within, auto executor, auto done) { directory->shards(within, std::move(executor), std::move(done)); },
        recorders.back()->time(), limit, [](std::chrono::milliseconds, std::function<void()>) { ADD_FAILURE() << "a read that finished asked for a retry"; },
        node::AwaitShards::Retry{}, world.io.get_executor(), [waits](std::string why) { waits->push_back(std::move(why)); },
        [found](uint32_t count) { *found = count; });
    directory::User user;
    user.id = directory::UserId::random();
    user.name = name;
    write([&](auto executor, auto done) { other->create_user(user, deadline, executor, done); });
    EXPECT_TRUE(dagda::test::run_paced(world, [&] { return !heads.reads.empty(); })) << "the peers' heads were never read";
    awaiting->stop();
    EXPECT_FALSE(found->has_value());
    return std::pair(heads.reads, *waits);
  };
  const auto [reads, unused] = wait_past(seconds(4), "eve");
  ASSERT_FALSE(reads.empty());
  EXPECT_EQ(reads.front().given, limit);
  ASSERT_TRUE(reads.front().then) << "the count was not read after the heads";
  EXPECT_EQ(reads.front().then->what, "get settings/");
  EXPECT_EQ(reads.front().then->given, seconds(6));

  const auto [late, waits] = wait_past(limit, "mallory");
  ASSERT_FALSE(late.empty());
  EXPECT_FALSE(late.front().then) << "the count was read past the limit";
}

}  // namespace
}  // namespace ilmarinen::limit
