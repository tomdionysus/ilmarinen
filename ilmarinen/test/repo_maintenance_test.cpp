//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A repository's indexes brought up to its packs (repo/maintenance.h;
// design, section 4.5, "The reachability index") on three simulated nodes:
// the build names a multi-pack index over every present pack and the
// reachability index built over it in one commit, which every node reads;
// the index holds what its tips reach. A second call finds them covering
// the packs and builds nothing; packs pushed after are left out of it, and found
// by their own indexes, until more than sixteen are, or they hold more than a
// quarter of the objects the named ones do, or a named one is withdrawn. While another node holds the repository's lease, the work is left
// to it. A repository with no packs, or none at all, needs nothing. After a
// push, repositories are maintained one at a time on a node, each waiting
// once, and one past the bound on waiting is dropped (discipline 5). A fetch
// that finds the indexes behind the packs asks for the build the same way;
// one whose build ended short is not built again for a fetch until a push
// asks (discipline 2).
//
// A snapshot holds the index the build named, bound to its multi-pack index,
// on every node, one view shared between loads; none before a build. The
// index is used only while every pack it covers is present; one covering a
// removed pack, or one whose bytes are no index, is not used, and the load
// still finishes, the walk running without it. A snapshot's indexes are
// behind its packs before a build and after a push, never with no packs.
//
// What equal pushes cost: every pair built over them, together, is under six
// times the last (the growth rule alone; a pair for each push would be the
// sum of them all).
//
// A stop (law 4, discipline 5) starts nothing more and tells what waited that
// it ended short. The pool is not joined before the run on it has ended,
// whether the lease, a load or the commit is out; the run then takes no step
// but to release its lease. A store that does not answer, its peers silent,
// holds the stop no longer than its bound. The answer that comes after it, the
// store and then the pool closed in the daemon's order, touches nothing that
// has gone (run under ASan).

#include <gtest/gtest.h>

#include <atomic>
#include <boost/asio/thread_pool.hpp>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "ilmarinen/repo/maintenance.h"
#include "ilmarinen/repo/reach_index.h"
#include "ilmarinen/repo/reach_view.h"
#include "ilmarinen/repo/snapshot.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::repo {
namespace {

using testing::call;

const auto sha1 = git::ObjectFormat::sha1;
const git::ObjectId null = git::ObjectId::null(sha1);

RepoId a_repo(uint8_t n = 1) {
  RepoId repo;
  repo.bytes.fill(n);
  return repo;
}

class MaintenanceTest : public testing::SimRepositories {
 protected:
  MaintenanceTest() {
    for (size_t i = 0; i < nodes.size(); ++i)
      maintenance.push_back(
          Maintenance::make(stores.api(i), packs.at(i), world.io.get_executor(), dannan::status::ScopedLogger(dannan::status::null_sink(), "maint")));
  }

  // The stored repository's pack on node 0, main at c3 and the tag v3.
  void make(const RepoId& repo = a_repo()) {
    ASSERT_TRUE(commit(0, {CreateRepo{repo, {sha1, "refs/heads/main"}}}).done());
    const auto pack = store_pack(0, repo, r.pack);
    ASSERT_TRUE(pack);
    const auto pushed = commit(0, {*pack, UpdateRef{repo, "refs/heads/main", null, r.c3}, UpdateRef{repo, "refs/tags/v3", null, r.tag}}, true);
    ASSERT_TRUE(pushed.done()) << pushed.why;
  }

  // A second pack on node `i`: c4 on c3, its tree t3, main moved to it.
  git::ObjectId push_c4(size_t i) { return push_commit(i, r.c3, 1700000600); }

  // A pack of `count` objects on node `i`: commits, one on the other from
  // `parent`, main's tip, with the tree t3; main is moved to the last.
  git::ObjectId push_commit(size_t i, const git::ObjectId& parent, int64_t when, uint32_t count = 1) {
    std::vector<uint8_t> pack;
    git::PackWriter writer(sha1, count, [&](std::span<const uint8_t> b) { pack.insert(pack.end(), b.begin(), b.end()); });
    auto c4 = parent;
    for (uint32_t n = 0; n < count; ++n) {
      const auto content = testing::StoredRepository::commit(r.t3, c4, when + n);
      const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(content.data()), content.size());
      writer.add_object(git::ObjectType::commit, bytes);
      c4 = git::object_id(sha1, git::ObjectType::commit, bytes);
    }
    writer.finish();
    const auto added = store_pack(i, a_repo(), pack);
    EXPECT_TRUE(added);
    if (!added) return c4;
    const auto pushed = commit(i, {*added, UpdateRef{a_repo(), "refs/heads/main", parent, c4}}, true);
    EXPECT_TRUE(pushed.done()) << pushed.why;
    return c4;
  }

  std::shared_ptr<Maintenance> with_rule(size_t i, IndexRule rule) {
    MaintenanceOptions options;
    options.index = rule;
    return Maintenance::make(stores.api(i), packs.at(i), world.io.get_executor(), dannan::status::ScopedLogger(dannan::status::null_sink(), "maint"), options);
  }

  // What one run on node 0 under `rule` built.
  size_t built_under(IndexRule rule) {
    const auto running = with_rule(0, rule);
    const auto ran = call<Maintained>(world, [&](auto executor, auto done) { running->maintain(repositories.at(0), a_repo(), executor, done); });
    EXPECT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
    return ran ? ran->built : 0;
  }

  std::optional<Maintained> maintain(size_t i, const RepoId& repo = a_repo()) {
    return call<Maintained>(world, [&](auto executor, auto done) { maintenance.at(i)->maintain(repositories.at(i), repo, executor, done); });
  }

  // The repository as node `i` holds it once it has its peers' heads.
  std::shared_ptr<const Snapshot> loaded(size_t i) {
    converge(i, a_repo());
    const auto got = call<SnapshotLoaded>(
        world, [&](auto executor, auto done) { load_snapshot(repositories.at(i), packs.at(i), a_repo(), true, deadline, executor, done); });
    if (!got || !got->finished) return nullptr;
    return got->snapshot;
  }

  // The reachability index node `i` names, read from its own control store:
  // the build offered it to every node.
  std::optional<ReachIndex> reach_of(size_t i) {
    const auto found =
        call<Found<ReachSlot>>(world, [&](auto executor, auto done) { repositories.at(i)->reach_index(a_repo(), std::nullopt, deadline, executor, done); });
    if (!found || !found->finished || !found->value) return std::nullopt;
    const auto id = values(*found->value).front().index;
    const auto bytes = stores.api(i).control().get(id);
    if (!bytes) return std::nullopt;
    return parse_reach_index(*bytes);
  }

  // The bytes of the pair node 0 names: both indexes, as stored.
  size_t pair_bytes() {
    const auto midx =
        call<Found<MidxSlot>>(world, [&](auto executor, auto done) { repositories.at(0)->multi_pack_index(a_repo(), std::nullopt, deadline, executor, done); });
    const auto reach =
        call<Found<ReachSlot>>(world, [&](auto executor, auto done) { repositories.at(0)->reach_index(a_repo(), std::nullopt, deadline, executor, done); });
    if (!midx || !midx->value || !reach || !reach->value) {
      ADD_FAILURE() << "no pair is named";
      return 0;
    }
    const auto midx_bytes = stores.api(0).control().get(values(*midx->value).front());
    const auto reach_bytes = stores.api(0).control().get(values(*reach->value).front().index);
    if (!midx_bytes || !reach_bytes) {
      ADD_FAILURE() << "the pair is not held";
      return 0;
    }
    return midx_bytes->size() + reach_bytes->size();
  }

  testing::StoredRepository r;
  std::vector<std::shared_ptr<Maintenance>> maintenance;
};

// Node 0's maintenance and pack store on a pool of their own, as the daemon
// runs them, held at one step just before the call to the store goes out.
class MaintenanceStopTest : public MaintenanceTest {
 protected:
  void SetUp() override { held = let_go.get_future().share(); }

  // The run is held the first time it comes to `at`. Every step has `each`,
  // and a stop waits at most `bound`.
  void hold_at(MaintenanceStep at, std::chrono::milliseconds each = deadline, std::chrono::milliseconds bound = deadline / 2) {
    MaintenanceOptions options;
    options.lease = options.load = options.build = each;
    options.stop = bound;
    options.stepped = [this, at](MaintenanceStep step) {
      {
        std::lock_guard lock(mutex);
        steps.push_back(step);
      }
      if (step != at || reached.exchange(true)) return;
      held.wait();
    };
    PackStoreOptions pieces;
    pieces.piece_bytes = piece_bytes;
    stored_in = std::make_shared<PackStore>(stores.api(0), nodes.node(0).memory(), time, pool->get_executor(), pieces);
    stopped = Maintenance::make(stores.api(0), stored_in, pool->get_executor(), dannan::status::ScopedLogger(dannan::status::null_sink(), "maint"), options);
  }

  // Asks for a run of a_repo() and brings it to the held step.
  bool brought_there() {
    EXPECT_TRUE(stopped->after_push(repositories.at(0), a_repo(), [this](Maintained out) { ended = std::move(out); }));
    return dagda::test::run_paced(world, [&] { return reached.load(); });
  }

  // Stops, lets the held call go out and joins the pool with the world
  // running. What the join found is read only after it: how long it took by
  // the world's time, or none when it never ended.
  std::optional<std::chrono::milliseconds> stop_and_join() {
    const auto from = time.now();
    stopped->stop();
    stored_in->stop();
    let_go.set_value();
    std::atomic<bool> joined{false};
    bool ended_by_then = false;
    std::thread joiner([&] {
      pool->join();
      ended_by_then = ended.has_value();
      joined = true;
    });
    const bool in_time = dagda::test::run_paced(world, [&] { return joined.load(); });
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(time.now() - from);
    joiner.join();
    EXPECT_TRUE(ended_by_then) << "the pool was joined with the run still out";
    if (!in_time) return std::nullopt;
    return took;
  }

  std::vector<MaintenanceStep> stepped() {
    std::lock_guard lock(mutex);
    return steps;
  }

  std::mutex mutex;
  std::vector<MaintenanceStep> steps;
  std::atomic<bool> reached{false};
  std::promise<void> let_go;
  std::shared_future<void> held;
  // Written on the pool, read once it is joined.
  std::optional<Maintained> ended;
  std::optional<boost::asio::thread_pool> pool{std::in_place, 2};
  std::shared_ptr<PackStore> stored_in;
  std::shared_ptr<Maintenance> stopped;
};

TEST_F(MaintenanceStopTest, AStopWithTheLeaseBeingTakenReleasesItAndLoadsNothing) {
  make();
  hold_at(MaintenanceStep::acquire);
  ASSERT_TRUE(brought_there());
  ASSERT_TRUE(stop_and_join());
  ASSERT_TRUE(ended);
  EXPECT_FALSE(ended->finished);
  EXPECT_EQ(ended->why, "the node is stopping");
  EXPECT_EQ(stepped(), (std::vector{MaintenanceStep::acquire, MaintenanceStep::release}));
}

TEST_F(MaintenanceStopTest, AStopWithALoadOutBuildsNothing) {
  make();
  hold_at(MaintenanceStep::load);
  ASSERT_TRUE(brought_there());
  ASSERT_TRUE(stop_and_join());
  ASSERT_TRUE(ended);
  EXPECT_FALSE(ended->finished);
  EXPECT_EQ(ended->built, 0u);
  EXPECT_EQ(stepped(), (std::vector{MaintenanceStep::acquire, MaintenanceStep::load, MaintenanceStep::release}));
}

TEST_F(MaintenanceStopTest, AStopWithTheCommitOutKeepsItAndLoadsNoMore) {
  make();
  hold_at(MaintenanceStep::commit);
  ASSERT_TRUE(brought_there());
  ASSERT_TRUE(stop_and_join());
  ASSERT_TRUE(ended);
  EXPECT_EQ(ended->built, 1u);
  EXPECT_EQ(stepped(),
            (std::vector{MaintenanceStep::acquire, MaintenanceStep::load, MaintenanceStep::build, MaintenanceStep::commit, MaintenanceStep::release}));
  EXPECT_TRUE(reach_of(0)) << "the commit that was out named the pair";
}

TEST_F(MaintenanceStopTest, SilentPeersHoldAStopNoLongerThanItsBound) {
  make();
  constexpr std::chrono::milliseconds each{8000};
  hold_at(MaintenanceStep::commit, each, each / 4);
  ASSERT_TRUE(brought_there());
  nodes.network().partition({{0}, {1, 2}});
  const auto out_since = time.now();
  const auto took = stop_and_join();
  // The store answers by its deadline, on a pool that is joined and still
  // there, as the daemon keeps it until its store has stopped.
  EXPECT_TRUE(dagda::test::run_paced(world, [&] { return time.now() - out_since > each * 5 / 4; }));
  ASSERT_TRUE(took);
  EXPECT_LT(*took, each / 2);
  ASSERT_TRUE(ended);
  EXPECT_FALSE(ended->finished);
}

TEST_F(MaintenanceStopTest, AnAnswerAfterTheBoundTouchesNothingThatHasGone) {
  make();
  constexpr std::chrono::milliseconds each{8000};
  hold_at(MaintenanceStep::commit, each, each / 4);
  ASSERT_TRUE(brought_there());
  nodes.network().partition({{0}, {1, 2}});
  const auto out_since = time.now();
  const auto took = stop_and_join();
  ASSERT_TRUE(took);
  ASSERT_LT(*took, each / 2) << "the run was not let go, so no answer is late";

  // The daemon's order (tools/ilmarinend.cpp, on_stop): the store stops, the
  // pool goes, then the store. A stop waits on the world, so it has a thread.
  stopped.reset();
  stored_in.reset();
  maintenance.at(0).reset();
  packs.at(0).reset();
  repositories.at(0).reset();
  std::atomic<bool> closed{false};
  std::thread closer([&] {
    stores.node(0).stop();
    closed = true;
  });
  EXPECT_TRUE(dagda::test::run_paced(world, [&] { return closed.load(); }));
  closer.join();
  pool.reset();
  nodes.stop(0);
  EXPECT_TRUE(dagda::test::run_paced(world, [&] { return time.now() - out_since > each * 5 / 4; }));
  ASSERT_TRUE(ended);
  EXPECT_FALSE(ended->finished);
}

TEST_F(MaintenanceStopTest, AStopDropsWhatWaitsAndTakesNothingMore) {
  make();
  hold_at(MaintenanceStep::acquire);
  ASSERT_TRUE(brought_there());
  std::optional<Maintained> waited;
  ASSERT_TRUE(stopped->after_push(repositories.at(0), a_repo(2), [&](Maintained out) { waited = std::move(out); }));
  ASSERT_TRUE(stop_and_join());
  ASSERT_TRUE(waited);
  EXPECT_FALSE(waited->finished);
  EXPECT_EQ(waited->why, "the node is stopping");
  EXPECT_EQ(stepped(), (std::vector{MaintenanceStep::acquire, MaintenanceStep::release})) << "the one that waited was begun";
  EXPECT_FALSE(stopped->after_push(repositories.at(0), a_repo()));
  EXPECT_FALSE(stopped->after_fetch(repositories.at(0), a_repo(3)));
}

TEST_F(MaintenanceTest, ABuildNamesBothIndexesOverEveryPackAndEveryNodeReadsThem) {
  make();
  const auto ran = maintain(0);
  ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
  EXPECT_EQ(ran->built, 1u);
  EXPECT_FALSE(ran->held_elsewhere);

  const auto snapshot = loaded(2);
  ASSERT_TRUE(snapshot);
  ASSERT_EQ(snapshot->multis.size(), 1u);
  const auto* midx = snapshot->multis.front();
  EXPECT_EQ(midx->pack_names(), std::vector<git::PackName>{snapshot->packs.front().name});
  const auto index = reach_of(2);
  ASSERT_TRUE(index);
  const auto midx_slot =
      call<Found<MidxSlot>>(world, [&](auto executor, auto done) { repositories.at(2)->multi_pack_index(a_repo(), snapshot->at, deadline, executor, done); });
  ASSERT_TRUE(midx_slot && midx_slot->value);
  EXPECT_EQ(index->midx, name_of(values(*midx_slot->value).front()));

  const ReachView view(*index, midx, index->midx);
  std::set<git::ObjectId> reached;
  const auto bitmap = view.bitmap(*view.position(r.tag));
  ASSERT_TRUE(bitmap);
  for (uint32_t at = 0; at < view.objects(); ++at)
    if (bitmap->test(at)) reached.insert(view.object(at).id);
  EXPECT_EQ(reached, (std::set<git::ObjectId>{r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3, r.tag}));
}

TEST_F(MaintenanceTest, IndexesCoveringThePacksAreNotBuiltAgain) {
  make();
  ASSERT_EQ(maintain(0)->built, 1u);
  converge(1, a_repo());
  const auto again = maintain(1);
  ASSERT_TRUE(again && again->finished) << (again ? again->why : "never answered");
  EXPECT_EQ(again->built, 0u);
}

TEST_F(MaintenanceTest, APackPushedAfterIsCoveredByTheNextBuild) {
  make();
  ASSERT_EQ(maintain(0)->built, 1u);
  converge(1, a_repo());
  const auto c4 = push_c4(1);
  const auto strict = with_rule(1, {.max_unnamed_packs = 0});
  const auto ran = call<Maintained>(world, [&](auto executor, auto done) { strict->maintain(repositories.at(1), a_repo(), executor, done); });
  ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
  EXPECT_EQ(ran->built, 1u);

  const auto snapshot = loaded(0);
  ASSERT_TRUE(snapshot);
  ASSERT_EQ(snapshot->packs.size(), 2u);
  const auto index = reach_of(0);
  ASSERT_TRUE(index);
  const git::PackIndex* midx = nullptr;
  for (const auto* multi : snapshot->multis)
    if (multi->pack_names().size() == 2) midx = multi;
  ASSERT_TRUE(midx) << "no multi-pack index names both packs";
  const ReachView view(*index, midx, index->midx);
  ASSERT_TRUE(view.position(c4));
  const auto bitmap = view.bitmap(*view.position(c4));
  ASSERT_TRUE(bitmap);
  EXPECT_EQ(bitmap->count(), 10u);  // c4, c1 to c3, t1 to t3, blob1 to blob3
}

TEST_F(MaintenanceTest, PacksAreLeftUnnamedUpToTheBoundAndTheNextIsBuiltFor) {
  make();
  ASSERT_EQ(maintain(0)->built, 1u);
  const IndexRule by_packs{.max_unnamed_packs = 16, .growth_divisor = 0};
  auto tip = r.c3;
  for (int n = 1; n <= 16; ++n) {
    tip = push_commit(0, tip, 1700000600 + n);
    ASSERT_EQ(built_under(by_packs), 0u) << n << " packs unnamed";
  }
  const auto behind = loaded(0);
  ASSERT_TRUE(behind && behind->reach) << (behind ? behind->reach_why : "not loaded");
  EXPECT_FALSE(with_rule(0, by_packs)->due(*behind));
  EXPECT_TRUE(behind->locator().find(tip));
  EXPECT_FALSE(behind->reach->position(tip));

  tip = push_commit(0, tip, 1700000700);
  EXPECT_TRUE(with_rule(0, by_packs)->due(*loaded(0)));
  EXPECT_EQ(built_under(by_packs), 1u);
  const auto after = loaded(0);
  ASSERT_TRUE(after && after->reach);
  EXPECT_FALSE(after->indexes_behind());
  EXPECT_TRUE(after->reach->position(tip));
}

TEST_F(MaintenanceTest, PacksHoldingMoreThanAQuarterOfTheNamedObjectsAreBuiltFor) {
  make();
  ASSERT_EQ(r.objects.size(), 14u);  // a quarter is three and a half
  ASSERT_EQ(maintain(0)->built, 1u);
  const auto one = push_commit(0, r.c3, 1700000601);
  const auto two = push_commit(0, one, 1700000602);
  const auto three = push_commit(0, two, 1700000603);
  EXPECT_EQ(built_under({}), 0u);
  push_commit(0, three, 1700000604);
  EXPECT_EQ(built_under({}), 1u);
}

TEST_F(MaintenanceTest, EqualPushesWriteUnderSixTimesTheLastPair) {
  make();  // ten objects
  const IndexRule by_growth{.max_unnamed_packs = 1000};
  ASSERT_EQ(built_under(by_growth), 1u);
  size_t last = pair_bytes();
  size_t written = last;
  auto tip = r.c3;
  for (int n = 1; n <= 40; ++n) {
    tip = push_commit(0, tip, 1700000600 + 100 * n, 10);
    if (built_under(by_growth) == 0) continue;
    last = pair_bytes();
    written += last;
  }
  const auto after = loaded(0);
  ASSERT_TRUE(after && after->reach) << (after ? after->reach_why : "not loaded");
  EXPECT_GT(after->reach->objects(), 300u) << "the pair was not kept up";
  EXPECT_LT(written, 6 * last);
}

TEST_F(MaintenanceTest, ANamedPackWithdrawnIsBuiltFor) {
  make();
  ASSERT_EQ(maintain(0)->built, 1u);
  const auto first = loaded(0);
  ASSERT_TRUE(first);
  push_c4(0);
  ASSERT_FALSE(maintenance.at(0)->due(*loaded(0)));
  ASSERT_TRUE(commit(0, {RemovePack{a_repo(), object_of(first->packs.front().name)}}).done());
  const auto withdrawn = loaded(0);
  ASSERT_TRUE(withdrawn);
  EXPECT_TRUE(maintenance.at(0)->due(*withdrawn));
}

TEST_F(MaintenanceTest, WhileAnotherNodeHoldsTheLeaseTheWorkIsLeftToIt) {
  make();
  const auto held = call<dagda::lease::Acquisition>(
      world, [&](auto executor, auto done) { stores.api(1).leases().acquire(maintenance_scope, maintenance_lease(a_repo()), deadline, executor, done); });
  ASSERT_TRUE(held && held->outcome == dagda::lease::Acquisition::Outcome::taken) << (held ? held->why : "never answered");
  dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(500));

  const auto ran = maintain(0);
  ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
  EXPECT_TRUE(ran->held_elsewhere);
  EXPECT_EQ(ran->built, 0u);
}

TEST_F(MaintenanceTest, EveryNodesSnapshotHoldsTheBuiltIndexBoundToItsMultiPackIndex) {
  make();
  const auto before = loaded(1);
  ASSERT_TRUE(before);
  EXPECT_FALSE(before->reach);
  EXPECT_EQ(before->reach_why, "");

  ASSERT_EQ(maintain(0)->built, 1u);
  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto snapshot = loaded(i);
    ASSERT_TRUE(snapshot);
    ASSERT_TRUE(snapshot->reach) << "node " << i << ": " << snapshot->reach_why;
    ASSERT_EQ(snapshot->multis.size(), 1u);
    const auto midx_slot =
        call<Found<MidxSlot>>(world, [&](auto executor, auto done) { repositories.at(i)->multi_pack_index(a_repo(), snapshot->at, deadline, executor, done); });
    ASSERT_TRUE(midx_slot && midx_slot->value);
    EXPECT_EQ(snapshot->reach->midx(), name_of(values(*midx_slot->value).front()));
    const auto bitmap = snapshot->reach->bitmap(*snapshot->reach->position(r.c3));
    ASSERT_TRUE(bitmap);
    EXPECT_EQ(bitmap->count(), 9u);  // c1 to c3, t1 to t3, blob1 to blob3
  }
  // A second load is served the view the first bound.
  EXPECT_EQ(loaded(2)->reach.get(), loaded(2)->reach.get());
}

TEST_F(MaintenanceTest, AnIndexCoveringAPackNoLongerPresentIsNotUsed) {
  make();
  ASSERT_EQ(maintain(0)->built, 1u);
  const auto first = loaded(0);
  ASSERT_TRUE(first && first->reach);
  const auto covered = object_of(first->packs.front().name);
  push_c4(0);
  ASSERT_TRUE(commit(0, {RemovePack{a_repo(), covered}}).done());

  const auto snapshot = loaded(1);
  ASSERT_TRUE(snapshot);
  ASSERT_EQ(snapshot->packs.size(), 1u);
  EXPECT_FALSE(snapshot->reach);
  EXPECT_NE(snapshot->reach_why.find("no longer present"), std::string::npos) << snapshot->reach_why;
}

TEST_F(MaintenanceTest, AnIndexThatIsNoIndexLeavesTheLoadFinishedToWalk) {
  make();
  ASSERT_EQ(maintain(0)->built, 1u);
  const auto written = call<IndexWritten>(world, [&](auto executor, auto done) {
    packs.at(0)->write_index(std::vector<uint8_t>{'n', 'o', 't', ' ', 'I', 'L', 'R', 'X'}, deadline, executor, done);
  });
  ASSERT_TRUE(written && written->finished) << (written ? written->why : "never answered");
  ASSERT_TRUE(commit(0, {SetReachIndex{a_repo(), written->id}}).done());
  const auto found =
      call<Found<ReachSlot>>(world, [&](auto executor, auto done) { repositories.at(0)->reach_index(a_repo(), std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(found && found->value);
  ASSERT_EQ(values(*found->value).size(), 1u);

  const auto snapshot = loaded(0);
  ASSERT_TRUE(snapshot);
  EXPECT_EQ(snapshot->packs.size(), 1u);
  EXPECT_FALSE(snapshot->reach);
  EXPECT_NE(snapshot->reach_why, "");
}

TEST_F(MaintenanceTest, ARepositoryWithNoPacksOrNoneAtAllNeedsNothing) {
  ASSERT_TRUE(commit(0, {CreateRepo{a_repo(), {sha1, "refs/heads/main"}}}).done());
  const auto empty = maintain(0);
  ASSERT_TRUE(empty && empty->finished) << (empty ? empty->why : "never answered");
  EXPECT_EQ(empty->built, 0u);

  uint8_t other = 2;
  while (shard_of(a_repo(other), shards) != shard_of(a_repo(), shards)) ++other;
  const auto absent = maintain(0, a_repo(other));
  ASSERT_TRUE(absent && absent->finished) << (absent ? absent->why : "never answered");
  EXPECT_EQ(absent->built, 0u);
}

TEST_F(MaintenanceTest, AfterAPushRepositoriesRunOneAtATimeAndTheWaitIsBounded) {
  make(a_repo(1));
  make(a_repo(2));
  MaintenanceOptions options;
  options.waiting = 1;
  auto bounded =
      Maintenance::make(stores.api(0), packs.at(0), world.io.get_executor(), dannan::status::ScopedLogger(dannan::status::null_sink(), "maint"), options);
  std::vector<std::pair<RepoId, Maintained>> ended;
  const auto told = [&](const RepoId& repo) { return [&ended, repo](Maintained got) { ended.emplace_back(repo, std::move(got)); }; };
  // The first starts at once, the second waits, a third is past the bound;
  // the second asked twice waits once and tells both.
  EXPECT_TRUE(bounded->after_push(repositories.at(0), a_repo(1), told(a_repo(1))));
  EXPECT_TRUE(bounded->after_push(repositories.at(0), a_repo(2), told(a_repo(2))));
  EXPECT_TRUE(bounded->after_push(repositories.at(0), a_repo(2), told(a_repo(2))));
  EXPECT_FALSE(bounded->after_push(repositories.at(0), a_repo(3)));
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return ended.size() == 3; }));
  EXPECT_EQ(ended[0].first, a_repo(1));
  EXPECT_EQ(ended[1].first, a_repo(2));
  EXPECT_EQ(ended[2].first, a_repo(2));
  for (const auto& [repo, got] : ended) {
    EXPECT_TRUE(got.finished) << got.why;
    EXPECT_EQ(got.built, 1u);
  }
}

TEST_F(MaintenanceTest, ASnapshotSaysWhenItsIndexesAreBehindItsPacks) {
  ASSERT_TRUE(commit(0, {CreateRepo{a_repo(), {sha1, "refs/heads/main"}}}).done());
  const auto empty = loaded(0);
  ASSERT_TRUE(empty);
  EXPECT_FALSE(empty->indexes_behind());

  const auto pack = store_pack(0, a_repo(), r.pack);
  ASSERT_TRUE(pack);
  ASSERT_TRUE(commit(0, {*pack, UpdateRef{a_repo(), "refs/heads/main", null, r.c3}}, true).done());
  const auto unbuilt = loaded(1);
  ASSERT_TRUE(unbuilt);
  EXPECT_TRUE(unbuilt->indexes_behind());

  ASSERT_EQ(maintain(0)->built, 1u);
  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto built = loaded(i);
    ASSERT_TRUE(built && built->reach) << "node " << i;
    EXPECT_FALSE(built->indexes_behind()) << "node " << i;
  }

  push_c4(2);
  const auto pushed = loaded(0);
  ASSERT_TRUE(pushed && pushed->reach);
  EXPECT_EQ(pushed->packs.size(), 2u);
  EXPECT_TRUE(pushed->indexes_behind());
}

TEST_F(MaintenanceTest, AFetchFindingTheIndexesBehindHasThemBuilt) {
  make();
  std::optional<Maintained> got;
  EXPECT_TRUE(maintenance.at(1)->after_fetch(repositories.at(1), a_repo(), [&](Maintained m) { got = std::move(m); }));
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return got.has_value(); }));
  EXPECT_TRUE(got->finished) << got->why;
  EXPECT_EQ(got->built, 1u);
  const auto snapshot = loaded(2);
  ASSERT_TRUE(snapshot);
  EXPECT_FALSE(snapshot->indexes_behind());
}

TEST_F(MaintenanceTest, ABuildThatEndedShortIsNotRepeatedForAFetchUntilAPushAsks) {
  make();
  MaintenanceOptions options;
  options.reach.reader.max_object_size = 1;  // every object past the bound: the build cannot read one
  auto failing =
      Maintenance::make(stores.api(0), packs.at(0), world.io.get_executor(), dannan::status::ScopedLogger(dannan::status::null_sink(), "maint"), options);
  std::vector<Maintained> ended;
  const auto told = [&ended](Maintained got) { ended.push_back(std::move(got)); };

  EXPECT_TRUE(failing->after_fetch(repositories.at(0), a_repo(), told));
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return ended.size() == 1; }));
  EXPECT_FALSE(ended[0].finished);

  EXPECT_FALSE(failing->after_fetch(repositories.at(0), a_repo(), told));
  EXPECT_TRUE(failing->after_push(repositories.at(0), a_repo(), told));
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return ended.size() == 2; }));
  EXPECT_FALSE(ended[1].finished);
  EXPECT_FALSE(failing->after_fetch(repositories.at(0), a_repo(), told));
}

}  // namespace
}  // namespace ilmarinen::repo
