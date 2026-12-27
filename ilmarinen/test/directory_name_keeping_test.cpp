//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A thing with a name is accepted by any node, and its name decided on one key
// (cluster design, 3.7: "accept now, confirm the name when decided, first
// decided first; the loser is kept whole"). What is owed to the decided key is
// kept until it is settled, so a node with no majority in reach, or one that
// stops part way, loses nothing. On one of Dagda's simulated nodes, over
// decided keys in memory.

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dagda/context.h"
#include "dagda/test/fixtures/sim_nodes.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/directory/name_keeping.h"
#include "ilmarinen/test/fixtures/scripted_decided_keys.h"

namespace ilmarinen::directory {
namespace {

using dannan::test::sim::SimNodes;
using dannan::test::sim::World;
using Outcome = Settled::Outcome;

constexpr std::chrono::milliseconds deadline{10000};

class NameKeepingTest : public ::testing::Test {
 protected:
  NameKeepingTest() : world(11), nodes(world, 1, {}, 0, 0, false), stores(nodes) {
    nodes.start_all();
    if (!dagda::test::run_paced(world, [&] { return nodes.up(0); })) ADD_FAILURE() << "the node never started";
    std::string why;
    bool answered = false;
    Directory::open(stores.api(0), deadline, world.io.get_executor(), [&](std::shared_ptr<const Directory> opened, std::string reason) {
      directory = std::move(opened);
      why = std::move(reason);
      answered = true;
    });
    dagda::test::run_paced(world, [&] { return answered; });
    if (!directory) throw std::runtime_error("the directory did not open: " + why);
    keeping = std::make_unique<NameKeeping>(directory, NameClaims(keys, time), time);
  }

  template <class T, class Start>
  T call(Start&& start) {
    auto got = std::make_shared<std::optional<T>>();
    start(world.io.get_executor(), [got](T value) { *got = std::move(value); });
    EXPECT_FALSE(got->has_value()) << "answered inline";
    EXPECT_TRUE(dagda::test::run_paced(world, [&] { return got->has_value(); })) << "never answered";
    return got->value_or(T{});
  }

  static User user_named(std::string name) {
    User user;
    user.id = UserId::random();
    user.name = std::move(name);
    return user;
  }
  static Bytes holder(const User& user) { return encode(OwnerName{Owner::of(user.id)}); }

  void make(const User& user) {
    const auto wrote = call<Written>([&](auto executor, auto done) { directory->create_user(user, deadline, executor, done); });
    ASSERT_TRUE(wrote.done()) << wrote.conflict << wrote.why;
  }
  Named<User> read(const User& user) {
    const auto got = call<Found<Named<User>>>([&](auto executor, auto done) { directory->user(user.id, deadline, executor, done); });
    EXPECT_TRUE(got.value) << got.why;
    return got.value.value_or(Named<User>{});
  }
  void rename(const User& user, std::string name) {
    const auto was = read(user);
    auto now = was.entry.record;
    now.name = std::move(name);
    const auto wrote = call<Written>([&](auto executor, auto done) { directory->change_user(was, now, deadline, executor, done); });
    ASSERT_TRUE(wrote.done()) << wrote.conflict << wrote.why;
  }
  Settled settle(const std::string& name, const User& user) {
    return call<Settled>([&](auto executor, auto done) { keeping->settle(owner_name_key(name), holder(user), deadline, executor, done); });
  }
  SettledAll settle_all() {
    return call<SettledAll>([&](auto executor, auto done) { keeping->settle_all(deadline, executor, done); });
  }
  // The names owed, each by its key.
  std::vector<std::string> owed() {
    const auto got = call<Listed<Entry<OwedName>>>([&](auto executor, auto done) { directory->owed_names({}, 100, deadline, executor, done); });
    EXPECT_TRUE(got.finished && got.complete) << got.why;
    std::vector<std::string> out;
    for (const auto& item : got.items) out.push_back(item.record.name);
    return out;
  }
  // Who a name is decided for.
  std::optional<Bytes> claimant_of(const std::string& name_key) const {
    const auto held = keys->held(name_key);
    return held ? std::optional(decode_name_claim(*held).claimant) : std::nullopt;
  }
  std::optional<Bytes> decided(const std::string& name) const { return claimant_of(owner_name_key(name)); }
  void hold(const std::string& name_key, const Bytes& claimant, dagda::heads::RegisterVersion asked = {}) {
    keys->hold(name_key, encode(NameClaim{claimant, asked}));
  }
  void remove(const User& user) {
    const auto was = read(user);
    const auto gone = call<Written>([&](auto executor, auto done) { directory->delete_user(was, deadline, executor, done); });
    ASSERT_TRUE(gone.done()) << gone.conflict << gone.why;
  }
  // Leaves an entry as another node's write of it would arrive.
  void owe(const std::string& name, const User& user, bool removed) {
    const auto name_key = owner_name_key(name);
    const auto left = call<dagda::RegisterEvidence>([&](auto executor, auto done) {
      stores.api(0).registers().commit(
          directory->space(),
          {dagda::heads::RegisterOp::put(owed_name_key(name_key, holder(user)), encode(OwedName{{}, holder(user), OwedId::random(), removed}))}, deadline,
          executor, done);
    });
    ASSERT_TRUE(left.mutation.finished) << left.mutation.why;
  }

  World world;
  SimNodes nodes;
  dagda::test::SimStore stores;
  dannan::test::SteppedTime time;
  const std::shared_ptr<test::ScriptedDecidedKeys> keys = std::make_shared<test::ScriptedDecidedKeys>();
  std::shared_ptr<const Directory> directory;
  std::unique_ptr<NameKeeping> keeping;
};

TEST_F(NameKeepingTest, ANewThingsNameIsOwedUntilItIsDecided) {
  const auto ada = user_named("Ada");
  make(ada);
  EXPECT_EQ(owed(), std::vector{owner_name_key("ada")});
  EXPECT_EQ(settle("ada", ada).outcome, Outcome::held);
  EXPECT_EQ(decided("ada"), holder(ada));
  EXPECT_TRUE(owed().empty());
}

TEST_F(NameKeepingTest, WithNoMajorityInReachTheThingStandsAndItsNameStaysOwed) {
  const auto ada = user_named("ada");
  make(ada);
  keys->cut_off = "no majority";
  const auto got = settle("ada", ada);
  EXPECT_EQ(got.outcome, Outcome::unconfirmed);
  EXPECT_EQ(got.why, "no majority");
  EXPECT_EQ(read(ada).entry.record, ada);
  const auto none = settle_all();
  EXPECT_TRUE(none.finished) << none.why;
  EXPECT_EQ(none.unconfirmed, 1u);
  EXPECT_EQ(owed().size(), 1u);

  keys->cut_off.clear();
  const auto all = settle_all();
  EXPECT_TRUE(all.finished) << all.why;
  EXPECT_EQ(all.settled, 1u);
  EXPECT_EQ(decided("ada"), holder(ada));
  EXPECT_TRUE(owed().empty());
}

TEST_F(NameKeepingTest, ARenamedThingClaimsItsNewNameAndLetsTheOldOneGo) {
  const auto ada = user_named("ada");
  make(ada);
  ASSERT_EQ(settle("ada", ada).outcome, Outcome::held);
  rename(ada, "lovelace");
  EXPECT_EQ(settle("lovelace", ada).outcome, Outcome::held);
  EXPECT_EQ(settle("ada", ada).outcome, Outcome::released);
  EXPECT_EQ(decided("lovelace"), holder(ada));
  EXPECT_FALSE(decided("ada"));
  EXPECT_TRUE(owed().empty());
}

TEST_F(NameKeepingTest, ADeletedThingsNameIsFree) {
  const auto ada = user_named("ada");
  make(ada);
  ASSERT_EQ(settle("ada", ada).outcome, Outcome::held);
  remove(ada);
  EXPECT_EQ(settle("ada", ada).outcome, Outcome::released);
  EXPECT_FALSE(decided("ada"));
  EXPECT_TRUE(owed().empty());
}

TEST_F(NameKeepingTest, ANameDecidedForOneNotHeardOfYetIsTakenAndTheLoserKept) {
  const auto other = user_named("ada");
  hold(owner_name_key("ada"), holder(other));
  const auto ada = user_named("ada");
  make(ada);
  const auto got = settle("ada", ada);
  EXPECT_EQ(got.outcome, Outcome::taken);
  EXPECT_EQ(got.by, holder(other));
  EXPECT_EQ(decided("ada"), holder(other));
  EXPECT_EQ(read(ada).entry.record, ada);
  EXPECT_TRUE(owed().empty());
}

TEST_F(NameKeepingTest, ANameWhoseHoldersRecordHasAnotherIsLetGoAndClaimed) {
  const auto ada = user_named("lovelace");
  make(ada);
  ASSERT_EQ(settle("lovelace", ada).outcome, Outcome::held);
  // Its release of a name it had before was lost.
  hold(owner_name_key("ada"), holder(ada));
  const auto byron = user_named("ada");
  make(byron);
  EXPECT_EQ(settle("ada", byron).outcome, Outcome::held);
  EXPECT_EQ(decided("ada"), holder(byron));
  EXPECT_EQ(decided("lovelace"), holder(ada));
}

TEST_F(NameKeepingTest, ARenameMadeWhileTheNameIsBeingClaimedIsNotLost) {
  const auto ada = user_named("ada");
  make(ada);
  keys->keep_answers = true;
  std::optional<Settled> got;
  keeping->settle(owner_name_key("ada"), holder(ada), deadline, world.io.get_executor(), [&](Settled value) { got = std::move(value); });
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !keys->kept.empty(); })) << "never claimed";
  rename(ada, "lovelace");
  ASSERT_FALSE(got);
  keys->keep_answers = false;
  keys->kept.front()();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return got.has_value(); })) << "never answered";
  EXPECT_EQ(got->outcome, Outcome::released);
  EXPECT_FALSE(decided("ada")) << "a name no record has is held for ever";
  EXPECT_EQ(decided("lovelace"), holder(ada)) << "the old name went before the new one was its own";
  EXPECT_TRUE(owed().empty());
}

TEST_F(NameKeepingTest, ARepositorysNameIsSettledUnderItsOwner) {
  Repo repo;
  repo.id = RepoId::random();
  repo.owner = Owner::of(UserId::random());
  repo.name = "Forge";
  const auto wrote = call<Written>([&](auto executor, auto done) { directory->create_repo(repo, deadline, executor, done); });
  ASSERT_TRUE(wrote.done()) << wrote.conflict << wrote.why;
  EXPECT_EQ(settle_all().settled, 1u);
  EXPECT_EQ(claimant_of(repo_name_key(repo.owner, "forge")), encode(RepoName{repo.id}));
  EXPECT_TRUE(owed().empty());
}

TEST_F(NameKeepingTest, AnOldNameIsKeptUntilTheNewOneIsSettled) {
  const auto ada = user_named("ada");
  make(ada);
  ASSERT_EQ(settle("ada", ada).outcome, Outcome::held);
  rename(ada, "lovelace");
  // Settling the old name settles the new one first.
  EXPECT_EQ(settle("ada", ada).outcome, Outcome::released);
  EXPECT_EQ(decided("lovelace"), holder(ada));
  EXPECT_FALSE(decided("ada"));
  EXPECT_TRUE(owed().empty());
}

TEST_F(NameKeepingTest, ACreateWhoseNameIsDecidedForAnotherIsTakenBackAsAConflict) {
  const auto other = user_named("ada");
  hold(owner_name_key("ada"), holder(other));
  const auto ada = user_named("ada");
  const auto got = call<NamedWrite>([&](auto executor, auto done) { keeping->create_user(ada, {}, deadline, executor, done); });
  EXPECT_EQ(got.written.outcome, Written::Outcome::conflict);
  EXPECT_EQ(got.written.conflict, owner_name_key("ada"));
  const auto left = call<Found<Named<User>>>([&](auto executor, auto done) { directory->user(ada.id, deadline, executor, done); });
  EXPECT_TRUE(left.finished) << left.why;
  EXPECT_FALSE(left.value) << "a refused create left its user";
  EXPECT_EQ(decided("ada"), holder(other));
  EXPECT_TRUE(owed().empty());
}

TEST_F(NameKeepingTest, ACreateWithNoMajorityInReachStandsWithItsNameUnconfirmed) {
  keys->cut_off = "no majority";
  const auto ada = user_named("ada");
  const auto got = call<NamedWrite>([&](auto executor, auto done) { keeping->create_user(ada, {}, deadline, executor, done); });
  EXPECT_TRUE(got.written.done()) << got.written.why;
  EXPECT_EQ(got.name, NamedWrite::Name::unconfirmed);
  EXPECT_EQ(got.why, "no majority");
  EXPECT_EQ(read(ada).entry.record, ada);
  EXPECT_EQ(owed().size(), 1u);
}

TEST_F(NameKeepingTest, ARenameToANameDecidedForAnotherKeepsTheOldName) {
  const auto ada = user_named("ada");
  make(ada);
  ASSERT_EQ(settle("ada", ada).outcome, Outcome::held);
  const auto other = user_named("lovelace");
  hold(owner_name_key("lovelace"), holder(other));
  const auto was = read(ada);
  auto now = ada;
  now.name = "lovelace";
  const auto got = call<NamedWrite>([&](auto executor, auto done) { keeping->change_user(was, now, deadline, executor, done); });
  EXPECT_EQ(got.written.outcome, Written::Outcome::conflict);
  EXPECT_EQ(got.written.conflict, owner_name_key("lovelace"));
  EXPECT_EQ(read(ada).entry.record, ada);
  EXPECT_EQ(decided("ada"), holder(ada));
  EXPECT_EQ(decided("lovelace"), holder(other));
  EXPECT_TRUE(owed().empty());
}

TEST_F(NameKeepingTest, AChangeOfNoNameAsksNothingOfTheDecidedKeys) {
  const auto ada = user_named("ada");
  make(ada);
  ASSERT_EQ(settle("ada", ada).outcome, Outcome::held);
  keys->cut_off = "no majority";
  const auto was = read(ada);
  auto now = ada;
  now.full_name = "Ada Lovelace";
  const auto got = call<NamedWrite>([&](auto executor, auto done) { keeping->change_user(was, now, deadline, executor, done); });
  EXPECT_TRUE(got.written.done()) << got.written.why;
  EXPECT_EQ(got.name, NamedWrite::Name::settled);
}

TEST_F(NameKeepingTest, ADeleteLetsTheNameGoBeforeItAnswers) {
  const auto ada = user_named("ada");
  make(ada);
  ASSERT_EQ(settle("ada", ada).outcome, Outcome::held);
  const auto was = read(ada);
  const auto got = call<NamedWrite>([&](auto executor, auto done) { keeping->delete_user(was, deadline, executor, done); });
  EXPECT_TRUE(got.written.done()) << got.written.why;
  EXPECT_FALSE(decided("ada"));
  EXPECT_TRUE(owed().empty());
}

TEST_F(NameKeepingTest, ARepositoryIsMadeRenamedAndDeletedWithItsName) {
  Repo repo;
  repo.id = RepoId::random();
  repo.owner = Owner::of(UserId::random());
  repo.name = "forge";
  const auto key = [&](const std::string& name) { return repo_name_key(repo.owner, name); };
  const auto read_repo = [&] {
    const auto got = call<Found<Named<Repo>>>([&](auto executor, auto done) { directory->named_repo(repo.id, deadline, executor, done); });
    EXPECT_TRUE(got.finished) << got.why;
    return got.value;
  };
  const auto made = call<NamedWrite>([&](auto executor, auto done) { keeping->create_repo(repo, 1, deadline, executor, done); });
  ASSERT_TRUE(made.written.done()) << made.written.conflict << made.written.why;
  EXPECT_EQ(made.name, NamedWrite::Name::settled);
  EXPECT_EQ(claimant_of(key("forge")), encode(RepoName{repo.id}));

  auto was = read_repo();
  ASSERT_TRUE(was);
  auto now = was->entry.record;
  now.name = "anvil";
  const auto moved = call<NamedWrite>([&](auto executor, auto done) { keeping->update_repo(*was, now, deadline, executor, done); });
  ASSERT_TRUE(moved.written.done()) << moved.written.conflict << moved.written.why;
  EXPECT_EQ(claimant_of(key("anvil")), encode(RepoName{repo.id}));
  EXPECT_FALSE(keys->held(key("forge")));

  was = read_repo();
  ASSERT_TRUE(was);
  const auto gone = call<NamedWrite>([&](auto executor, auto done) { keeping->delete_repo(*was, 2, deadline, executor, done); });
  ASSERT_TRUE(gone.written.done()) << gone.written.conflict << gone.written.why;
  EXPECT_FALSE(keys->held(key("anvil")));
  EXPECT_TRUE(owed().empty());
}

// Cluster design, 3.7: the copy judged by must cover the claim's version. One
// that shows another name may not have heard that the thing took this one back.
TEST_F(NameKeepingTest, AnOldCopyOfTheRecordFreesNothing) {
  const auto ada = user_named("ada");
  make(ada);
  ASSERT_EQ(settle("ada", ada).outcome, Outcome::held);
  rename(ada, "lovelace");
  const auto later = read(ada).entry.version.stamp + 1;
  hold(owner_name_key("ada"), holder(ada), {later, {}});
  EXPECT_EQ(settle("ada", ada).outcome, Outcome::unconfirmed);
  EXPECT_EQ(decided("ada"), holder(ada));
  EXPECT_EQ(owed(), std::vector{owner_name_key("ada")});

  const auto byron = user_named("ada");
  make(byron);
  const auto got = settle("ada", byron);
  EXPECT_EQ(got.outcome, Outcome::taken) << "a holder not known to have let the name go lost it";
  EXPECT_EQ(got.by, holder(ada));
  EXPECT_EQ(decided("ada"), holder(ada));
}

TEST_F(NameKeepingTest, ANameTakenBackIsClaimedAgainByTheRecordThatAsksNow) {
  const auto ada = user_named("ada");
  make(ada);
  ASSERT_EQ(settle("ada", ada).outcome, Outcome::held);
  rename(ada, "lovelace");
  rename(ada, "ada");
  EXPECT_EQ(settle("lovelace", ada).outcome, Outcome::released);
  EXPECT_EQ(settle("ada", ada).outcome, Outcome::held);
  const auto held = keys->held(owner_name_key("ada"));
  ASSERT_TRUE(held);
  EXPECT_EQ(decode_name_claim(*held), (NameClaim{holder(ada), read(ada).entry.version}));
  EXPECT_FALSE(decided("lovelace"));
  EXPECT_TRUE(owed().empty());
}

// 3.7: "An absent thing is no evidence."
TEST_F(NameKeepingTest, AThingNotHeardOfFreesNothingAndItsNameStaysOwed) {
  const auto ada = user_named("ada");
  hold(owner_name_key("ada"), holder(ada));
  owe("ada", ada, false);
  EXPECT_EQ(settle("ada", ada).outcome, Outcome::unconfirmed);
  EXPECT_EQ(decided("ada"), holder(ada));
  EXPECT_EQ(owed(), std::vector{owner_name_key("ada")});

  owe("ada", ada, true);
  EXPECT_EQ(settle("ada", ada).outcome, Outcome::released);
  EXPECT_FALSE(decided("ada"));
  EXPECT_TRUE(owed().empty());
}

TEST_F(NameKeepingTest, ADeleteFreesTheNameBeforeAnUnsettledRenameToo) {
  const auto ada = user_named("ada");
  make(ada);
  ASSERT_EQ(settle("ada", ada).outcome, Outcome::held);
  rename(ada, "lovelace");
  remove(ada);
  EXPECT_EQ(owed(), (std::vector{owner_name_key("ada"), owner_name_key("lovelace")}));
  EXPECT_EQ(settle_all().settled, 2u);
  EXPECT_FALSE(decided("ada")) << "a removed thing keeps a name for ever";
  EXPECT_FALSE(decided("lovelace"));
  EXPECT_TRUE(owed().empty());
}

TEST_F(NameKeepingTest, ANameHeldByARemovedThingIsLetGoAndClaimed) {
  const auto ada = user_named("ada");
  make(ada);
  ASSERT_EQ(settle("ada", ada).outcome, Outcome::held);
  remove(ada);
  const auto byron = user_named("ada");
  make(byron);
  EXPECT_EQ(settle("ada", byron).outcome, Outcome::held);
  EXPECT_EQ(decided("ada"), holder(byron));
}

TEST_F(NameKeepingTest, AThingRemovedWhileItsNameIsBeingClaimedLeavesNoClaim) {
  const auto ada = user_named("ada");
  make(ada);
  keys->keep_answers = true;
  std::optional<Settled> got;
  keeping->settle(owner_name_key("ada"), holder(ada), deadline, world.io.get_executor(), [&](Settled value) { got = std::move(value); });
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !keys->kept.empty(); })) << "never claimed";
  keys->keep_answers = false;
  // The removal is settled before the claim is decided.
  const auto claim = keys->held(owner_name_key("ada"));
  remove(ada);
  EXPECT_EQ(settle("ada", ada).outcome, Outcome::released);
  EXPECT_TRUE(owed().empty());
  keys->hold(owner_name_key("ada"), claim);
  keys->kept.front()();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return got.has_value(); })) << "never answered";
  EXPECT_EQ(got->outcome, Outcome::released);
  EXPECT_FALSE(decided("ada")) << "a removed thing holds a name for ever";
}

TEST_F(NameKeepingTest, ARecordThatIsHereIsJudgedByWhateverItsEntrySays) {
  const auto ada = user_named("ada");
  make(ada);
  owe("ada", ada, true);
  EXPECT_EQ(settle("ada", ada).outcome, Outcome::held);
  EXPECT_EQ(decided("ada"), holder(ada));
}

// 3.7: a name given on two cut-off sides stays with the one it is decided for,
// and the other, kept whole, goes without freeing it.
TEST_F(NameKeepingTest, ANameGivenOnTwoSidesStaysClaimed) {
  const auto ada = user_named("ada"), other = user_named("ada");
  make(ada);
  ASSERT_EQ(settle("ada", ada).outcome, Outcome::held);
  const auto came = call<dagda::RegisterEvidence>([&](auto executor, auto done) {
    stores.api(0).registers().commit(directory->space(), {dagda::heads::RegisterOp::put(user_key(other.id), encode(other))}, deadline, executor, done);
  });
  ASSERT_TRUE(came.mutation.finished) << came.mutation.why;
  owe("ada", other, false);
  const auto got = settle("ada", other);
  EXPECT_EQ(got.outcome, Outcome::taken);
  EXPECT_EQ(got.by, holder(ada));
  EXPECT_TRUE(read(other).entry.record == other);
  remove(other);
  EXPECT_EQ(settle("ada", other).outcome, Outcome::released);
  EXPECT_EQ(decided("ada"), holder(ada));
}

// 3.7: "a rename keeps its old name until the new is decided its own".
TEST_F(NameKeepingTest, AnOldNameIsKeptWhileTheNewOneIsAnothers) {
  const auto other = user_named("lovelace");
  hold(owner_name_key("lovelace"), holder(other));
  const auto ada = user_named("ada");
  make(ada);
  ASSERT_EQ(settle("ada", ada).outcome, Outcome::held);
  rename(ada, "lovelace");
  EXPECT_EQ(settle("ada", ada).outcome, Outcome::unconfirmed);
  EXPECT_EQ(decided("ada"), holder(ada)) << "it was left with no name of its own";
  EXPECT_EQ(decided("lovelace"), holder(other));
  EXPECT_EQ(settle("ada", ada).outcome, Outcome::unconfirmed) << "with the new name's entry gone";
  EXPECT_EQ(decided("ada"), holder(ada));
  EXPECT_EQ(owed(), std::vector{owner_name_key("ada")});
}

TEST_F(NameKeepingTest, ARepositoryWhoseNameIsDecidedForAnotherIsTakenBack) {
  Repo repo;
  repo.id = RepoId::random();
  repo.owner = Owner::of(UserId::random());
  repo.name = "forge";
  const auto key = repo_name_key(repo.owner, repo.name);
  const auto other = encode(RepoName{RepoId::random()});
  hold(key, other);
  const auto got = call<NamedWrite>([&](auto executor, auto done) { keeping->create_repo(repo, 1, deadline, executor, done); });
  EXPECT_EQ(got.written.outcome, Written::Outcome::conflict);
  EXPECT_EQ(got.written.conflict, key);
  const auto left = call<Found<Named<Repo>>>([&](auto executor, auto done) { directory->named_repo(repo.id, deadline, executor, done); });
  EXPECT_TRUE(left.finished) << left.why;
  EXPECT_FALSE(left.value) << "a refused create left its repository";
  EXPECT_EQ(claimant_of(key), other);
  EXPECT_TRUE(owed().empty());
}

}  // namespace
}  // namespace ilmarinen::directory
