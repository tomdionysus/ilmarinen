//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The repositories in Dagda's shard spaces (design, sections 4.2 to 4.4) on
// three of Dagda's simulated nodes, two shards: a repository made on one node
// is read on another; a push moves refs with git's compare-and-swap, a stale
// one refused with nothing committed; the refs are listed in pages at one
// head; a pack and the multi-pack index are read back, and so is a Git LFS
// object stored, on another node. Across a split, each
// side's push is acknowledged, the side alone's too (design 4.4), and the
// two pushes fold into a conflicted ref on every node, which a later push
// from one of its candidates resolves. A commit of two repositories is
// refused before anything starts. A stop ends every call out before the store
// has answered, and what the store answers later reaches nobody (law 4). Every call is the asynchronous form, the
// world stepped until it completes (Dagda's guide, "Testing on simulated
// nodes").
//
// A page of Dagda's made a Listing (page_of, review b2): an incomplete page
// with no cursor to go on from is refused, naming the listing, and one with a
// cursor is followed. Such a page cannot be reached through the simulated
// store: Heads::list starts each page at the cursor it was given, so only a
// listing's first page, stopped by its deadline inside the one walk before
// its first item, lacks one, and the simulated nodes take no clock a test
// could move there. So page_of is tested on pages built here.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dagda/heads/space.h"
#include "dagda/test/fixtures/sim_nodes.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/test/fixtures/sim_store.h"

namespace ilmarinen::repo {
namespace {

using dannan::test::sim::NetworkFaults;
using dannan::test::sim::SimNodes;
using dannan::test::sim::World;
using testing::call;
using testing::everyone_knows_everyone;

constexpr std::chrono::milliseconds deadline{10000};
constexpr uint32_t shards = 2;

RepoId a_repo(uint8_t n = 1) {
  RepoId repo;
  repo.bytes.fill(n);
  return repo;
}

git::ObjectId commit_id(uint8_t n) {
  std::array<uint8_t, 20> raw{};
  raw.fill(n);
  return *git::ObjectId::from_raw(git::ObjectFormat::sha1, raw);
}

const git::ObjectId null = git::ObjectId::null(git::ObjectFormat::sha1);

class RepositoriesTest : public ::testing::Test {
 protected:
  RepositoriesTest() : world(13), nodes(world, 3, faults(), 0, 0, false), stores(nodes) {
    nodes.start_all();
    if (!dagda::test::run_paced(world, [&] { return everyone_knows_everyone(nodes); })) ADD_FAILURE() << "the nodes never met";
    for (size_t i = 0; i < nodes.size(); ++i) {
      auto opened = std::make_shared<std::optional<std::shared_ptr<const Repositories>>>();
      auto why = std::make_shared<std::string>();
      Repositories::open(stores.api(i), shards, deadline, world.io.get_executor(),
                         [opened, why](std::shared_ptr<const Repositories> repositories, std::string reason) {
                           *opened = std::move(repositories);
                           *why = std::move(reason);
                         });
      if (!dagda::test::run_paced(world, [&] { return opened->has_value(); }) || !**opened) {
        ADD_FAILURE() << "node " << i << "'s repositories did not open: " << *why;
        all.push_back(nullptr);
      } else {
        all.push_back(**opened);
      }
    }
  }

  static NetworkFaults faults() {
    NetworkFaults out;
    out.max_delay_ms = 10;
    return out;
  }

  const Repositories& at(size_t i) { return *all.at(i); }

  Committed commit(size_t i, std::vector<Operation> operations, bool atomic = false) {
    const auto done = call<Committed>(world, [&](auto executor, auto finish) { at(i).commit(operations, atomic, deadline, executor, finish); });
    if (done) return *done;
    Committed never;
    never.why = "never answered";
    return never;
  }

  // Lets node `i` take its peers' heads of `repo`'s shard: a converged read.
  void converge(size_t i, const RepoId& repo = a_repo()) {
    (void)call<dagda::HeadReadEvidence>(
        world, [&](auto executor, auto done) { stores.api(i).heads().read(at(i).space_of(repo), dagda::HeadRead::converged, deadline, executor, done); });
  }

  std::optional<Found<RefSlot>> read_ref(size_t i, const std::string& name, const RepoId& repo = a_repo()) {
    return call<Found<RefSlot>>(world, [&](auto executor, auto done) { at(i).ref(repo, name, std::nullopt, deadline, executor, done); });
  }

  // Reads a ref on node `i`, converging first, until `ready` holds of it.
  template <class Ready>
  std::optional<Found<RefSlot>> eventually(size_t i, const std::string& name, Ready ready) {
    std::optional<Found<RefSlot>> got;
    for (int attempt = 0; attempt < 200; ++attempt) {
      converge(i);
      got = read_ref(i, name);
      if (got && got->finished && ready(*got)) return got;
      dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
    }
    return got;
  }

  // A repository made on node 0, with main at commit 1, folded into every
  // node, so each node's shard spaces are past their founding: the first
  // commit into a fresh space surveys its peers (Dagda, 2026-11-30).
  void make() {
    ASSERT_TRUE(commit(0, {CreateRepo{a_repo(), {git::ObjectFormat::sha1, "refs/heads/main"}}}).done());
    ASSERT_TRUE(commit(0, {UpdateRef{a_repo(), "refs/heads/main", null, commit_id(1)}}).done());
    for (size_t i = 1; i < nodes.size(); ++i) {
      const auto main = eventually(i, "refs/heads/main", [](const Found<RefSlot>& found) { return found.value.has_value(); });
      ASSERT_TRUE(main && main->value) << "node " << i << " never read main";
    }
  }

  World world;
  SimNodes nodes;
  dagda::test::SimStore stores;
  std::vector<std::shared_ptr<const Repositories>> all;
};

TEST_F(RepositoriesTest, ARepositoryMadeOnOneNodeIsReadOnAnother) {
  make();
  const auto meta = call<Found<MetaSlot>>(world, [&](auto executor, auto done) { at(2).meta(a_repo(), std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(meta && meta->finished) << (meta ? meta->why : "never answered");
  ASSERT_TRUE(meta->value);
  EXPECT_EQ(values(*meta->value), (std::vector<Meta>{{git::ObjectFormat::sha1, "refs/heads/main"}}));
  const auto main = read_ref(2, "refs/heads/main");
  ASSERT_TRUE(main && main->value);
  EXPECT_EQ(values(*main->value), std::vector<RefValue>{commit_id(1)});
  // Nothing found is a finished read with no value.
  const auto absent = read_ref(2, "refs/heads/nothing");
  ASSERT_TRUE(absent && absent->finished);
  EXPECT_FALSE(absent->value);
  const auto other = call<Found<MetaSlot>>(world, [&](auto executor, auto done) { at(2).meta(a_repo(9), std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(other && other->finished);
  EXPECT_FALSE(other->value);
}

TEST_F(RepositoriesTest, ADeletedRepositoryReadsAsNoneAndItsKeysArePurgedInPages) {
  make();
  PackId pack{};
  pack.bytes.fill(0x70);
  PackId index{};
  index.bytes.fill(0x71);
  LfsOid oid{};
  oid.fill(0x50);
  ASSERT_TRUE(
      commit(0, {AddPack{a_repo(), pack, {}}, SetMultiPackIndex{a_repo(), index}, SetReachIndex{a_repo(), index}, AddLfsObject{a_repo(), oid, {}}}, true)
          .done());
  ASSERT_TRUE(commit(0, {CreateRepo{a_repo(2), {git::ObjectFormat::sha1, "refs/heads/main"}}}).done());

  // Every key that still holds something, the meta not among them, read a
  // page at a time.
  const auto keys = [&](size_t limit) {
    std::vector<std::string> out;
    std::optional<std::string> from;
    for (int pages = 0; pages < 20; ++pages) {
      const auto page =
          call<Listing<std::string>>(world, [&](auto executor, auto done) { at(0).live_keys(a_repo(), from, limit, std::nullopt, deadline, executor, done); });
      if (!page || !page->finished) {
        ADD_FAILURE() << (page ? page->why : "never answered");
        break;
      }
      out.insert(out.end(), page->items.begin(), page->items.end());
      if (page->complete) return out;
      from = page->next;
    }
    ADD_FAILURE() << "the listing never ended";
    return out;
  };
  const auto held = keys(2);
  EXPECT_EQ(held, (std::vector<std::string>{lfs_key(a_repo(), oid), midx_key(a_repo()), pack_key(a_repo(), pack), reach_key(a_repo()),
                                            ref_key(a_repo(), "refs/heads/main")}));

  ASSERT_TRUE(commit(0, {DeleteRepo{a_repo()}}).done());
  const auto meta = call<Found<MetaSlot>>(world, [&](auto executor, auto done) { at(0).meta(a_repo(), std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(meta && meta->finished) << (meta ? meta->why : "never answered");
  EXPECT_FALSE(meta->value);

  ASSERT_TRUE(commit(0, {PurgeKeys{a_repo(), held}}).done());
  EXPECT_TRUE(keys(2).empty());
  const auto midx = call<Found<MidxSlot>>(world, [&](auto executor, auto done) { at(0).multi_pack_index(a_repo(), std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(midx && midx->finished);
  EXPECT_FALSE(midx->value);
  const auto reach = call<Found<ReachSlot>>(world, [&](auto executor, auto done) { at(0).reach_index(a_repo(), std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(reach && reach->finished);
  EXPECT_FALSE(reach->value);
  const auto lfs = call<Found<LfsSlot>>(world, [&](auto executor, auto done) { at(0).lfs(a_repo(), oid, std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(lfs && lfs->finished);
  EXPECT_FALSE(lfs->value);
  const auto other = call<Found<MetaSlot>>(world, [&](auto executor, auto done) { at(0).meta(a_repo(2), std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(other && other->finished);
  EXPECT_TRUE(other->value);
}

TEST_F(RepositoriesTest, AStalePushIsRefusedWithNothingCommitted) {
  make();
  const auto moved = commit(1, {UpdateRef{a_repo(), "refs/heads/main", commit_id(1), commit_id(2)}});
  ASSERT_TRUE(moved.done()) << moved.why;
  EXPECT_EQ(moved.outcomes, std::vector<Outcome>{Outcome::done});
  // The same old value again is stale on node 1's view; atomic, the line
  // that would have been done is not committed either.
  const auto stale =
      commit(1, {UpdateRef{a_repo(), "refs/heads/dev", null, commit_id(5)}, UpdateRef{a_repo(), "refs/heads/main", commit_id(1), commit_id(3)}}, true);
  EXPECT_EQ(stale.result, Committed::Result::refused) << stale.why;
  EXPECT_EQ(stale.outcomes, (std::vector<Outcome>{Outcome::done, Outcome::stale}));
  const auto dev = read_ref(1, "refs/heads/dev");
  ASSERT_TRUE(dev && dev->finished);
  EXPECT_FALSE(dev->value);
  const auto main = read_ref(1, "refs/heads/main");
  ASSERT_TRUE(main && main->value);
  EXPECT_EQ(values(*main->value), std::vector<RefValue>{commit_id(2)});
}

TEST_F(RepositoriesTest, RefsAreListedInPagesAtOneHead) {
  make();
  std::vector<Operation> branches;
  for (const auto name : {"refs/heads/a", "refs/heads/b", "refs/heads/c", "refs/tags/v1"}) branches.push_back(UpdateRef{a_repo(), name, null, commit_id(4)});
  ASSERT_TRUE(commit(0, branches).done());

  std::vector<std::string> names;
  std::optional<std::string> from;
  std::optional<dagda::heads::HeadIdentity> head;
  for (int pages = 0; pages < 10; ++pages) {
    const auto page =
        call<Listing<std::pair<std::string, RefSlot>>>(world, [&](auto executor, auto done) { at(0).refs(a_repo(), from, 2, head, deadline, executor, done); });
    ASSERT_TRUE(page && page->finished) << (page ? page->why : "never answered");
    if (head) {
      EXPECT_EQ(page->at, *head);
    }
    head = page->at;
    for (const auto& [name, slot] : page->items) names.push_back(name);
    if (page->complete) break;
    ASSERT_TRUE(page->next);
    from = page->next;
  }
  EXPECT_EQ(names, (std::vector<std::string>{"refs/heads/a", "refs/heads/b", "refs/heads/c", "refs/heads/main", "refs/tags/v1"}));
  // Another repository's refs are not among them.
  const auto none = call<Listing<std::pair<std::string, RefSlot>>>(
      world, [&](auto executor, auto done) { at(0).refs(a_repo(9), std::nullopt, 10, std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(none && none->finished && none->complete);
  EXPECT_TRUE(none->items.empty());
}

TEST_F(RepositoriesTest, APackAndTheMultiPackIndexAreReadBack) {
  make();
  PackId pack{};
  pack.bytes.fill(0x70);
  PackId index{};
  index.bytes.fill(0x71);
  const auto added = commit(0, {AddPack{a_repo(), pack, {}}, SetMultiPackIndex{a_repo(), index}}, true);
  ASSERT_TRUE(added.done()) << added.why;
  const auto packs = call<Listing<std::pair<PackId, PackSlot>>>(
      world, [&](auto executor, auto done) { at(0).packs(a_repo(), std::nullopt, 10, std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(packs && packs->finished) << (packs ? packs->why : "never answered");
  ASSERT_EQ(packs->items.size(), 1u);
  EXPECT_EQ(packs->items[0].first, pack);
  EXPECT_TRUE(present(packs->items[0].second));
  const auto midx = call<Found<MidxSlot>>(world, [&](auto executor, auto done) { at(0).multi_pack_index(a_repo(), std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(midx && midx->value);
  EXPECT_EQ(values(*midx->value), std::vector<PackId>{index});
}

TEST_F(RepositoriesTest, TheReachabilityIndexIsReadBack) {
  make();
  // None before the first build.
  const auto none = call<Found<ReachSlot>>(world, [&](auto executor, auto done) { at(0).reach_index(a_repo(), std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(none && none->finished) << (none ? none->why : "never answered");
  EXPECT_FALSE(none->value);
  PackId midx{};
  midx.bytes.fill(0x72);
  PackId reach{};
  reach.bytes.fill(0x73);
  const auto built = commit(0, {SetMultiPackIndex{a_repo(), midx}, SetReachIndex{a_repo(), reach}}, true);
  ASSERT_TRUE(built.done()) << built.why;
  const auto found = call<Found<ReachSlot>>(world, [&](auto executor, auto done) { at(0).reach_index(a_repo(), std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(found && found->value);
  EXPECT_EQ(values(*found->value), std::vector<ReachValue>{ReachValue{reach}});
}

TEST_F(RepositoriesTest, AnLfsObjectStoredIsReadBackOnAnotherNode) {
  make();
  LfsOid oid{};
  oid.fill(0x50);
  // The commit claims the pieces it names: pieces no node holds are refused.
  git::PackName piece{};
  piece.fill(0x51);
  const auto unheld = commit(0, {AddLfsObject{a_repo(), oid, LfsValue{5, 4, {piece, piece}}}});
  EXPECT_FALSE(unheld.done());
  EXPECT_NE(unheld.why.find(dagda::heads::Space::data_unheld_refusal), std::string::npos) << unheld.why;
  // An object of length zero names none (pieces written: repo_lfs_store_test).
  const LfsValue bytes{};
  const auto stored = commit(0, {AddLfsObject{a_repo(), oid, bytes}});
  ASSERT_TRUE(stored.done()) << stored.why;
  std::optional<Found<LfsSlot>> got;
  for (int attempt = 0; attempt < 200; ++attempt) {
    converge(2);
    got = call<Found<LfsSlot>>(world, [&](auto executor, auto done) { at(2).lfs(a_repo(), oid, std::nullopt, deadline, executor, done); });
    if (got && got->value) break;
    dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
  }
  ASSERT_TRUE(got && got->value) << "node 2 never read the object";
  EXPECT_EQ(values(*got->value), std::vector<LfsValue>{bytes});
  // An object never stored is a finished read with no value.
  LfsOid other{};
  other.fill(0x52);
  const auto absent = call<Found<LfsSlot>>(world, [&](auto executor, auto done) { at(2).lfs(a_repo(), other, std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(absent && absent->finished);
  EXPECT_FALSE(absent->value);
}

TEST_F(RepositoriesTest, PushesAcrossASplitFoldIntoAConflictedRefThatAPushResolves) {
  make();
  nodes.network().partition({{0}, {1, 2}});
  // Node 0 alone accepts its push: no node is special (design 4.4).
  const auto alone = commit(0, {UpdateRef{a_repo(), "refs/heads/main", commit_id(1), commit_id(2)}});
  EXPECT_TRUE(alone.done()) << alone.why;
  EXPECT_EQ(alone.outcomes, std::vector<Outcome>{Outcome::done});
  const auto together = commit(1, {UpdateRef{a_repo(), "refs/heads/main", commit_id(1), commit_id(3)}});
  ASSERT_TRUE(together.done()) << together.why;
  nodes.network().heal();

  // Every node comes to hold both moves.
  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto main = eventually(i, "refs/heads/main", [](const Found<RefSlot>& found) { return found.value && conflicted(*found.value); });
    ASSERT_TRUE(main && main->value && conflicted(*main->value)) << "node " << i << " never held the conflict";
    auto held = values(*main->value);
    std::sort(held.begin(), held.end());
    EXPECT_EQ(held, (std::vector<RefValue>{commit_id(2), commit_id(3)}));
  }

  // A push from either candidate resolves it.
  const auto resolved = commit(2, {UpdateRef{a_repo(), "refs/heads/main", commit_id(2), commit_id(4)}});
  ASSERT_TRUE(resolved.done()) << resolved.why;
  const auto main = eventually(0, "refs/heads/main", [](const Found<RefSlot>& found) { return found.value && !conflicted(*found.value); });
  ASSERT_TRUE(main && main->value);
  EXPECT_EQ(values(*main->value), std::vector<RefValue>{commit_id(4)});
}

TEST_F(RepositoriesTest, ACommitOfTwoRepositoriesIsRefusedBeforeAnythingStarts) {
  EXPECT_THROW(
      at(0).commit({CreateRepo{a_repo(1), {git::ObjectFormat::sha1, "refs/heads/main"}}, CreateRepo{a_repo(2), {git::ObjectFormat::sha1, "refs/heads/main"}}},
                   false, deadline, world.io.get_executor(), [](Committed) {}),
      std::invalid_argument);
  EXPECT_THROW(at(0).commit({}, false, deadline, world.io.get_executor(), [](Committed) {}), std::invalid_argument);
}

// The callers' own executor and what each was told: first, so that both outlive
// whatever the store still holds as the nodes go.
struct Callers {
  // What `name` was told, each time.
  template <class T>
  std::function<void(T)> tells(std::string name) {
    return [this, name = std::move(name)](T answer) {
      EXPECT_FALSE(answer.finished) << name;
      told[name].push_back(answer.why);
    };
  }

  // Runs what waits on the callers' executor.
  void turn() {
    asked.restart();
    ran += asked.poll();
  }

  boost::asio::io_context asked;
  size_t ran = 0;
  std::map<std::string, std::vector<std::string>> told;
};

// The store's threads answer when they will, but an answer reaches a caller only
// when the callers' executor is run: a stop before that comes first, always.
class RepositoriesStopTest : protected Callers, public RepositoriesTest {
 protected:
  void SetUp() override { make(); }

  // One call of each kind.
  void ask_all() {
    const auto executor = asked.get_executor();
    const auto& repositories = at(0);
    repositories.meta(a_repo(), std::nullopt, deadline, executor, tells<Found<MetaSlot>>("meta"));
    repositories.ref(a_repo(), "refs/heads/main", std::nullopt, deadline, executor, tells<Found<RefSlot>>("ref"));
    repositories.refs(a_repo(), std::nullopt, 10, std::nullopt, deadline, executor, tells<Listing<std::pair<std::string, RefSlot>>>("refs"));
    repositories.packs(a_repo(), std::nullopt, 10, std::nullopt, deadline, executor, tells<Listing<std::pair<PackId, PackSlot>>>("packs"));
    repositories.live_keys(a_repo(), std::nullopt, 10, std::nullopt, deadline, executor, tells<Listing<std::string>>("live_keys"));
    repositories.caught_up(a_repo(), deadline, executor, tells<dagda::CaughtUp>("caught_up"));
    repositories.converge(a_repo(), deadline, executor, tells<Found<bool>>("converge"));
    repositories.commit({UpdateRef{a_repo(), "refs/heads/late", null, commit_id(2)}}, false, deadline, executor, [this](Committed answer) {
      // Not refused: it may yet land, and says so.
      EXPECT_EQ(answer.result, Committed::Result::failed);
      EXPECT_TRUE(answer.outcomes.empty());
      told["commit"].push_back(answer.why);
    });
  }

  void expect_each_told_once() {
    EXPECT_EQ(told.size(), 8u);
    for (const auto& [name, whys] : told) {
      const std::string why = name == "commit" ? "the node is stopping: whether the commit was made is not known" : "the node is stopping";
      EXPECT_EQ(whys, std::vector<std::string>{why}) << name;
    }
  }
};

TEST_F(RepositoriesStopTest, AStopEndsEveryCallOut) {
  ask_all();
  at(0).stop();
  EXPECT_TRUE(told.empty()) << "answered inline";
  turn();
  expect_each_told_once();
}

TEST_F(RepositoriesStopTest, ACallMadeAfterTheStopIsAnsweredWithoutTheStore) {
  at(0).stop();
  ask_all();
  EXPECT_TRUE(told.empty()) << "answered inline";
  turn();
  expect_each_told_once();
}

TEST_F(RepositoriesStopTest, WhatTheStoreAnswersAfterTheStopReachesNobody) {
  ask_all();
  at(0).stop();
  turn();
  expect_each_told_once();
  all.clear();
  // Each call's own answer comes too, after the cut.
  EXPECT_TRUE(dagda::test::run_paced(world, [&] {
    turn();
    return ran >= 2 * told.size();
  })) << "the store never answered";
  // Two for each call: the cut, then the store's own answer, which reaches nobody.
  EXPECT_EQ(ran, 2 * told.size());
  expect_each_told_once();
}

// The daemon's order: the component stopped and gone, then the store, whose
// answers wait on the callers' executor until after it has been destroyed. Run
// under ASan, it shows that they touch nothing freed.
TEST_F(RepositoriesStopTest, WhatTheStoreAnsweredIsHeardOnceItHasGoneAndReachesNobody) {
  ask_all();
  at(0).stop();
  all.clear();
  nodes.stop(0);
  ASSERT_FALSE(stores.up(0));
  EXPECT_TRUE(told.empty()) << "answered inline";
  turn();
  expect_each_told_once();
  // Two for each call: the cut, then the store's own answer as it went.
  EXPECT_EQ(ran, 2 * told.size()) << "the store's own answers did not each come once";
}

// The names of a page's entries, as refs() makes them.
const auto names_of = [](const std::string& name, const Entry&) { return std::optional<std::string>(name); };

TEST(RepositoriesPageOfTest, AnIncompletePageWithNoCursorIsRefusedNamingTheListing) {
  dagda::HeadListing<Entry> got;
  got.finished = true;
  got.page.stopped = dannan::sched::Stop::deadline;
  const std::string prefix = "0123/pack/";
  const auto page = page_of<std::string>(std::move(got), prefix, names_of);
  EXPECT_FALSE(page.finished) << "a listing stopped with nowhere to go on from was taken as a page";
  EXPECT_FALSE(page.complete);
  EXPECT_NE(page.why.find(prefix), std::string::npos) << page.why;
}

TEST(RepositoriesPageOfTest, AnIncompletePageWithACursorIsFollowed) {
  dagda::HeadListing<Entry> got;
  got.finished = true;
  got.page.stopped = dannan::sched::Stop::budget;
  const std::string prefix = "0123/pack/";
  got.page.items.push_back({prefix + "01", Entry{}});
  got.page.next.after = prefix + "01";
  const auto page = page_of<std::string>(std::move(got), prefix, names_of);
  ASSERT_TRUE(page.finished) << page.why;
  EXPECT_FALSE(page.complete);
  EXPECT_EQ(page.stopped, dannan::sched::Stop::budget);
  EXPECT_EQ(page.items, std::vector<std::string>{"01"});
  EXPECT_EQ(page.next, std::optional<std::string>("01"));
}

}  // namespace
}  // namespace ilmarinen::repo
