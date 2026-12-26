//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The claims made again (repo/control_claims.h; the Dagda upgrade, "The proof"
// and "When the walk must run"). On a tree in memory:
//
// - a shard's head names each present pack's index, each multi-pack index and
//   each reachability index under its own commit's dot, and every node of its
//   tree under a dot its clock covers; a removed pack is not named;
// - a tree with a node missing names nothing: the walk throws.
//
// On three simulated Dagda nodes:
//
// - claims lost on every node are found by check() on each, and made again on
//   each by one claim() on one of them, every one under a dot the head's
//   clock covers, a pack's index under its commit's;
// - check() claims nothing;
// - a shard founded and never committed to names nothing, and is finished;
// - the directory's space, no shard, has its tree's nodes claimed;
// - a claim that does not run, or leaves an id unclaimed, is reported;
// - a claim names no more than `batch` ids;
// - a space not open here, and a deadline already passed, fail on the
//   caller's executor, never inline;
// - the walk needs its collaborators and a batch of at least 1.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/post.hpp>
#include <set>
#include <stdexcept>
#include <utility>

#include "ilmarinen/directory/directory.h"
#include "ilmarinen/repo/control_claims.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::repo {
namespace {

using dagda::contract::RetentionClass;
using dagda::store::ObjectId;
using testing::call;
constexpr auto sha1 = git::ObjectFormat::sha1;

ObjectId object(uint8_t fill) {
  ObjectId out{};
  out.bytes.fill(fill);
  return out;
}

NodeId author(uint8_t fill) {
  NodeId out{};
  out.bytes.fill(fill);
  return out;
}

template <class T>
Entry one(T value, Dot dot) {
  Slot<T> slot;
  slot.candidates.push_back({std::move(value), dot, 1});
  slot.seen[dot.author] = dot.sequence;
  return Entry{slot};
}

struct ShardInMemory {
  ShardOwner owner;
  dagda::heads::MemoryTreeNodeStore nodes;
  ShardHead head;
  Dot first{author(1), 3}, second{author(1), 4}, third{author(2), 9};
  ObjectId pack = object(0x11), removed = object(0x12), multi = object(0x13), reach = object(0x14);

  ShardInMemory() {
    const auto repo = RepoId::random();
    std::map<std::string, Entry> entries;
    entries.emplace(pack_key(repo, pack), one<PackValue>(true, first));
    entries.emplace(pack_key(repo, removed), one<PackValue>(false, second));
    entries.emplace(midx_key(repo), one<PackId>(multi, second));
    entries.emplace(reach_key(repo), one<ReachValue>({reach}, third));
    entries.emplace(ref_key(repo, "refs/heads/main"), one<RefValue>(std::nullopt, third));
    // The indexes of a repository deleted and purged: they name nothing.
    const auto gone = RepoId::random();
    entries.emplace(midx_key(gone), one<PackId>(PackId{}, second));
    entries.emplace(reach_key(gone), one<ReachValue>({}, third));
    head.root = owner.tree().build(entries, nodes);
    head.clock[first.author] = 4;
    head.clock[third.author] = 9;
  }
};

TEST(ControlNames, AShardNamesItsIndexesUnderTheirOwnDotsAndItsTreeUnderACoveredOne) {
  ShardInMemory shard;
  const auto names = shard_names(shard.owner.tree(), shard.head, shard.nodes);
  std::set<ObjectId> all;
  size_t count = 0;
  for (const auto& [dot, ids] : names) {
    ASSERT_TRUE(shard.head.clock.contains(dot.author));
    EXPECT_GT(dot.sequence, 0u);
    EXPECT_LE(dot.sequence, shard.head.clock.at(dot.author));
    EXPECT_TRUE(std::is_sorted(ids.begin(), ids.end()));
    all.insert(ids.begin(), ids.end());
    count += ids.size();
  }
  EXPECT_EQ(all.size(), count) << "an id is named twice";
  const auto under = [&](const Dot& dot, const ObjectId& id) {
    const auto found = names.find(dot);
    return found != names.end() && std::binary_search(found->second.begin(), found->second.end(), id);
  };
  EXPECT_TRUE(under(shard.first, shard.pack));
  EXPECT_TRUE(under(shard.second, shard.multi));
  EXPECT_TRUE(under(shard.third, shard.reach));
  EXPECT_FALSE(all.contains(shard.removed));

  std::vector<ObjectId> tree;
  shard.owner.tree().collect_nodes(*shard.head.root, shard.nodes, tree);
  ASSERT_FALSE(tree.empty());
  for (const auto& id : tree) EXPECT_TRUE(all.contains(id));
  EXPECT_EQ(all.size(), std::set<ObjectId>(tree.begin(), tree.end()).size() + 3);
}

TEST(ControlNames, ATreeThatCannotBeReadWholeNamesNothing) {
  ShardInMemory shard;
  const dagda::heads::MemoryTreeNodeStore empty;
  EXPECT_ANY_THROW((void)shard_names(shard.owner.tree(), shard.head, empty));
}

class ControlClaimsTest : public testing::SimRepositories {
 protected:
  // A repository with one pack and one ref, pushed through node 0, every node
  // at its head; the pack's index.
  ObjectId push(const RepoId& repo) {
    EXPECT_TRUE(commit(0, {CreateRepo{repo, {sha1, "refs/heads/main"}}}).done());
    const auto pack = store_pack(0, repo, r.pack);
    if (!pack) return {};
    const auto pushed = commit(0, {*pack, UpdateRef{repo, "refs/heads/main", git::ObjectId::null(sha1), r.c3}}, true);
    EXPECT_TRUE(pushed.done()) << pushed.why;
    for (size_t i = 0; i < nodes.size(); ++i) converge(i, repo);
    return pack->pack;
  }

  ControlClaimer dagda_claimer(size_t i) {
    return [this, i](std::vector<ObjectId> ids, dagda::contract::RetentionDot dot, std::chrono::milliseconds wait, boost::asio::any_io_executor executor,
                     std::function<void(dagda::ClaimEvidence)> done) {
      stores.api(i).claims().retain(RetentionClass::control, std::move(ids), dot, {}, wait, std::move(executor), std::move(done),
                                    dagda::Context::Claims::Scope::every_node);
    };
  }
  ControlClaimed dagda_claimed(size_t i) {
    return [this, i](const ObjectId& id) { return stores.api(i).claims().retained(RetentionClass::control, id); };
  }
  std::shared_ptr<ControlClaims> claims_on(size_t i, ControlClaimer claimer, ControlClaimed claimed, ClaimLimits limits = {}) {
    return std::make_shared<ControlClaims>(*stores.node(i).spaces(), std::make_shared<const ShardOwner>(), repositories.at(i)->spaces(), std::move(claimer),
                                           std::move(claimed), time, blocking.get_executor(), limits);
  }
  std::shared_ptr<ControlClaims> claims_on(size_t i) { return claims_on(i, dagda_claimer(i), dagda_claimed(i)); }

  ClaimReport claim(const std::shared_ptr<ControlClaims>& claims, const dagda::heads::SpaceId& space) {
    return answered(call<ClaimReport>(world, [&](auto executor, auto done) { claims->claim(space, deadline, executor, done); }));
  }
  ClaimReport check(const std::shared_ptr<ControlClaims>& claims, const dagda::heads::SpaceId& space) {
    return answered(call<ClaimReport>(world, [&](auto executor, auto done) { claims->check(space, deadline, executor, done); }));
  }
  static ClaimReport answered(std::optional<ClaimReport> got) {
    EXPECT_TRUE(got) << "never answered";
    return got.value_or(ClaimReport{});
  }

  // What node `i`'s current head of shard `space` names, and the head's clock.
  std::pair<std::vector<ObjectId>, dagda::heads::HeadClock> named_on(size_t i, const dagda::heads::SpaceId& space) {
    auto* held = stores.node(i).spaces()->find(space);
    const auto view = held->current();
    const auto& head = ShardOwner::head_of(view->state);
    std::vector<ObjectId> out;
    const ShardOwner owner;
    for (const auto& [dot, ids] : shard_names(owner.tree(), head, *held->reader())) out.insert(out.end(), ids.begin(), ids.end());
    return {std::move(out), head.clock};
  }

  // Waits until every node is at one same head of `repo`'s shard and returns
  // its generation; nothing when they never agree. A converged read brings a
  // node its peers' heads, but a merge of two may still follow at any of them.
  std::optional<uint64_t> settled(const RepoId& repo) {
    const auto space = repositories.at(0)->space_of(repo);
    for (int attempt = 0; attempt < 200; ++attempt) {
      std::set<std::pair<uint64_t, ObjectId>> heads;
      for (size_t i = 0; i < nodes.size(); ++i) {
        const auto view = stores.node(i).spaces()->find(space)->current();
        if (view)
          heads.emplace(view->generation, view->hash);
        else
          heads.emplace(0, ObjectId{});
      }
      if (heads.size() == 1 && heads.begin()->first > 0) return heads.begin()->first;
      for (size_t i = 0; i < nodes.size(); ++i) converge(i, repo);
    }
    return std::nullopt;
  }

  // Waits until node `i` holds a claim on each of `ids`: a push's claims may
  // reach the other nodes after its head.
  bool holds(size_t i, const std::vector<ObjectId>& ids) {
    const auto& held = stores.node(i).claims();
    return dagda::test::run_paced(
        world, [&] { return std::all_of(ids.begin(), ids.end(), [&](const ObjectId& id) { return held.retained(RetentionClass::control, id); }); });
  }

  // Every CONTROL claim node `i` holds, released under its own dots and all
  // that `clock` covers. Until it is forgotten the release refuses those dots,
  // so a claim delivered again late does not come back.
  void release_claims(size_t i, const dagda::heads::HeadClock& clock = {}) {
    auto& held = stores.node(i).claims();
    for (const auto& id : held.retained_ids(RetentionClass::control)) {
      dagda::contract::RetentionClock all;
      for (const auto& [origin, sequence] : clock) all[origin] = sequence;
      for (const auto& [origin, sequence] : held.claims(RetentionClass::control, id).adds) all[origin] = std::max(all[origin], sequence);
      (void)held.release_observed(RetentionClass::control, {id}, all);
      ASSERT_FALSE(held.retained(RetentionClass::control, id));
    }
  }
  // The releases forgotten, as if the claims were never made: they can be made
  // again under the same dots.
  void forget_releases(size_t i) {
    (void)stores.node(i).claims().prune_unclaimed(RetentionClass::control, [](const ObjectId&) { return false; }, 1 << 20);
  }
  void lose_claims(size_t i) {
    ASSERT_NO_FATAL_FAILURE(release_claims(i));
    forget_releases(i);
  }

  testing::StoredRepository r;
};

TEST_F(ControlClaimsTest, ClaimsLostOnEveryNodeAreFoundOnEachAndMadeAgainOnEachByOneNode) {
  const auto repo = RepoId::random();
  const auto index = push(repo);
  const auto space = repositories.at(0)->space_of(repo);
  const auto generation = settled(repo);
  ASSERT_TRUE(generation) << "the nodes never came to one head";
  SCOPED_TRACE("all nodes were at generation " + std::to_string(*generation));
  const auto [ids, covered] = named_on(0, space);
  for (size_t i = 0; i < nodes.size(); ++i) ASSERT_TRUE(holds(i, ids)) << "the push's claims never reached node " << i;
  for (size_t i = 0; i < nodes.size(); ++i) ASSERT_NO_FATAL_FAILURE(release_claims(i, covered));

  auto asked = std::make_shared<size_t>(0);
  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto counting = [asked, real = dagda_claimer(i)](std::vector<ObjectId> some, dagda::contract::RetentionDot dot, std::chrono::milliseconds wait,
                                                           boost::asio::any_io_executor executor, std::function<void(dagda::ClaimEvidence)> done) {
      ++*asked;
      real(std::move(some), dot, wait, std::move(executor), std::move(done));
    };
    const auto lost = check(claims_on(i, counting, dagda_claimed(i)), space);
    ASSERT_TRUE(lost.finished) << lost.why;
    EXPECT_GE(lost.named, 2u) << "the index and at least one tree node";
    EXPECT_EQ(lost.unclaimed.size(), lost.named) << "node " << i;
    EXPECT_TRUE(std::binary_search(lost.unclaimed.begin(), lost.unclaimed.end(), index));
  }
  EXPECT_EQ(*asked, 0u) << "check() claimed";
  for (size_t i = 0; i < nodes.size(); ++i) forget_releases(i);

  const auto made = claim(claims_on(0), space);
  ASSERT_TRUE(made.finished) << made.why;
  EXPECT_TRUE(made.unclaimed.empty());
  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto proved = check(claims_on(i), space);
    ASSERT_TRUE(proved.finished) << proved.why;
    EXPECT_EQ(proved.at, made.at);
    EXPECT_EQ(proved.named, made.named);
    EXPECT_TRUE(proved.unclaimed.empty()) << "node " << i << ": " << proved.unclaimed.size() << " unclaimed";
    const auto view = stores.node(i).spaces()->find(space)->current();
    ASSERT_TRUE(view);
    const auto& clock = ShardOwner::head_of(view->state).clock;
    for (const auto& id : stores.node(i).claims().retained_ids(RetentionClass::control))
      for (const auto& [origin, sequence] : stores.node(i).claims().claims(RetentionClass::control, id).adds) {
        ASSERT_TRUE(clock.contains(origin));
        EXPECT_LE(sequence, clock.at(origin)) << "a claim no clock covers is never released";
      }
  }
}

TEST_F(ControlClaimsTest, AShardNeverCommittedToNamesNothing) {
  for (const auto& space : repositories.at(0)->spaces()) {
    const auto got = claim(claims_on(0), space);
    ASSERT_TRUE(got.finished) << got.why;
    EXPECT_EQ(got.named, 0u);
    EXPECT_TRUE(got.unclaimed.empty());
  }
}

TEST_F(ControlClaimsTest, TheDirectorysTreeIsClaimedThoughItIsNoShard) {
  auto opened = std::make_shared<std::optional<std::shared_ptr<const directory::Directory>>>();
  directory::Directory::open(stores.api(0), time, deadline, world.io.get_executor(),
                             [opened](std::shared_ptr<const directory::Directory> got, std::string) { *opened = std::move(got); });
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return opened->has_value(); }));
  ASSERT_TRUE(**opened);
  const auto written =
      call<directory::Written>(world, [&](auto executor, auto done) { (**opened)->set_shards(directory::Shards{shards}, deadline, executor, done); });
  ASSERT_TRUE(written && written->done());
  ASSERT_NO_FATAL_FAILURE(lose_claims(0));
  const auto made = claim(claims_on(0), (**opened)->space());
  ASSERT_TRUE(made.finished) << made.why;
  EXPECT_GE(made.named, 1u);
  EXPECT_TRUE(made.unclaimed.empty());
  EXPECT_GE(stores.node(0).claims().retained_ids(RetentionClass::control).size(), made.named);
}

TEST_F(ControlClaimsTest, AClaimThatDoesNotRunAndAnIdLeftUnclaimedAreReported) {
  const auto repo = RepoId::random();
  const auto index = push(repo);
  const auto space = repositories.at(0)->space_of(repo);
  const auto answering = [](bool finished) -> ControlClaimer {
    return [finished](std::vector<ObjectId> ids, dagda::contract::RetentionDot, std::chrono::milliseconds, boost::asio::any_io_executor executor,
                      std::function<void(dagda::ClaimEvidence)> done) {
      dagda::ClaimEvidence evidence;
      evidence.type = RetentionClass::control;
      evidence.sought = ids.size();
      evidence.finished = finished;
      evidence.held_here = finished;
      if (!finished) evidence.why = "the store is stopping";
      boost::asio::post(executor, [done, evidence] { done(evidence); });
    };
  };
  const auto refused = claim(claims_on(0, answering(false), dagda_claimed(0)), space);
  EXPECT_FALSE(refused.finished);
  EXPECT_NE(refused.why.find("the store is stopping"), std::string::npos) << refused.why;

  const auto dropped = claim(claims_on(0, answering(true), [index](const ObjectId& id) { return id != index; }), space);
  ASSERT_TRUE(dropped.finished) << dropped.why;
  EXPECT_EQ(dropped.unclaimed, std::vector<ObjectId>{index});
}

TEST_F(ControlClaimsTest, AClaimNamesNoMoreThanABatchAndAllAreClaimed) {
  const auto repo = RepoId::random();
  (void)push(repo);
  const auto space = repositories.at(0)->space_of(repo);
  ClaimLimits limits;
  limits.batch = 1;
  auto most = std::make_shared<size_t>(0);
  auto asked = std::make_shared<size_t>(0);
  const auto got =
      claim(claims_on(
                0,
                [most, asked, real = dagda_claimer(0)](std::vector<ObjectId> ids, dagda::contract::RetentionDot dot, std::chrono::milliseconds wait,
                                                       boost::asio::any_io_executor executor, std::function<void(dagda::ClaimEvidence)> done) {
                  *most = std::max(*most, ids.size());
                  *asked += ids.size();
                  real(std::move(ids), dot, wait, std::move(executor), std::move(done));
                },
                dagda_claimed(0), limits),
            space);
  ASSERT_TRUE(got.finished) << got.why;
  EXPECT_EQ(*most, 1u);
  EXPECT_EQ(*asked, got.named);
  EXPECT_TRUE(got.unclaimed.empty());
}

TEST_F(ControlClaimsTest, ASpaceNotOpenAndADeadlinePassedFailOnTheCallersExecutorNeverInline) {
  const auto repo = RepoId::random();
  (void)push(repo);
  const auto claims = claims_on(0);
  const auto unknown = claim(claims, dagda::heads::SpaceId{});
  EXPECT_FALSE(unknown.finished);
  EXPECT_FALSE(unknown.why.empty());

  auto result = std::make_shared<std::optional<ClaimReport>>();
  claims->claim(repositories.at(0)->space_of(repo), std::chrono::milliseconds(0), world.io.get_executor(),
                [result](ClaimReport got) { *result = std::move(got); });
  EXPECT_FALSE(result->has_value());
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return result->has_value(); }));
  EXPECT_FALSE((*result)->finished);
  EXPECT_FALSE((*result)->why.empty());
}

TEST_F(ControlClaimsTest, ItNeedsItsCollaboratorsAndABatchOfAtLeastOne) {
  auto& spaces = *stores.node(0).spaces();
  const auto owner = std::make_shared<const ShardOwner>();
  const auto executor = blocking.get_executor();
  EXPECT_THROW(ControlClaims(spaces, nullptr, {}, dagda_claimer(0), dagda_claimed(0), time, executor), std::invalid_argument);
  EXPECT_THROW(ControlClaims(spaces, owner, {}, {}, dagda_claimed(0), time, executor), std::invalid_argument);
  EXPECT_THROW(ControlClaims(spaces, owner, {}, dagda_claimer(0), {}, time, executor), std::invalid_argument);
  EXPECT_THROW(ControlClaims(spaces, owner, {}, dagda_claimer(0), dagda_claimed(0), time, executor, ClaimLimits{0}), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::repo
