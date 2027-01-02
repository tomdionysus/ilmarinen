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
// quarter of the objects the named ones do, or a named one is withdrawn. While
// another node holds the repository's lease, the work is left to it. A repository with no packs, or none at all, needs nothing. After a
// push, repositories are maintained one at a time on a node, each waiting
// once, and one past the bound on waiting is left to a walk (discipline 5). A
// fetch that finds the indexes behind the packs asks for the build the same
// way; one whose build ended short is not built again for a fetch until a push
// asks, or its wait is over (discipline 2).
//
// When a node maintains which is repo_maintenance_schedule_test.cpp's; here,
// with the store beneath it: a node's start indexes what is behind and rolls
// up what is due though nobody asks, another node takes over what the lease's
// holder left when it stopped, and a deleted repository met by the walk or a
// retry is left alone.
//
// A snapshot holds the index the build named, bound to its multi-pack index,
// on every node, one view shared between loads; none before a build. The
// index is used only while every pack it covers is present; one covering a
// removed pack, or one whose bytes are no index, is not used, and the load
// still finishes, the walk running without it. A snapshot's indexes are
// behind its packs before a build and after a push, never with no packs.
//
// Neither index is named before a majority of the agreed roster holds it: a
// build on a node cut off from the others ends short, naming nothing, and the
// next build after the heal names both. A multi-pack index that cannot be used
// (no index, a pack's index, one no node holds, one not read in time) is
// skipped as a reachability index is: every node still loads the repository
// from its packs' own indexes, and the next build makes both again. A push's
// index needs only the node that took it: a push on a cut-off node is
// accepted, and the others hold its index once they are back in touch. Their
// return is what brings it, not a timer: with the store's own retries put out
// of reach the copies still land; and without waiting out a call, whether or
// not one of the checks made for them is ever answered.
//
// What equal pushes cost: every pair built over them, together, is under six
// times the last (the growth rule alone; a pair for each push would be the
// sum of them all).
//
// A stop (law 4, discipline 5) starts nothing more. The pool is not joined
// before the run on it has ended, whether the lease, a load or the commit is
// out; the run then takes no further step, its lease left to the drain before
// the stop (repo_repack_run_test.cpp) or to lapse. A store that does not
// answer, its peers silent, holds the stop no longer than its bound. The
// answer that comes after it, the store and then the pool closed in the
// daemon's order, touches nothing that has gone (run under ASan). A run asked
// for after a stop is answered at once that it ended short.

#include <gtest/gtest.h>

#include <atomic>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/thread_pool.hpp>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "dagda/store/messages.h"
#include "ilmarinen/repo/maintenance.h"
#include "ilmarinen/repo/maintenance_schedule.h"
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
  explicit MaintenanceTest(const dagda::test::SimStoreOptions& options = store_options(), std::function<void(size_t, dannan::NodeConfig&)> configure = {})
      : SimRepositories(options, 3, std::move(configure)) {
    for (size_t i = 0; i < nodes.size(); ++i)
      maintenance.push_back(Maintenance::make(
          stores.api(i), [this, i] { return members(i); }, packs.at(i), files, world.io.get_executor(),
          dannan::status::ScopedLogger(dannan::status::null_sink(), "maint")));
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
    directory::ClusterValues values;
    values.max_unnamed_packs = rule.max_unnamed_packs;
    values.growth_divisor = rule.growth_divisor;
    MaintenanceOptions options;
    options.settings = [held = std::make_shared<const directory::ClusterValues>(values)] { return held; };
    return Maintenance::make(
        stores.api(i), [this, i] { return members(i); }, packs.at(i), files, world.io.get_executor(),
        dannan::status::ScopedLogger(dannan::status::null_sink(), "maint"), options);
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

  // A schedule its test holds, stopped as the test ends: the stores' destructor
  // still runs what is posted, when this fixture's members and the test's own
  // are gone. A run in flight then is told to nobody.
  class Scheduled {
   public:
    Scheduled(std::shared_ptr<MaintenanceSchedule> made, std::shared_ptr<bool> live) : _made(std::move(made)), _live(std::move(live)) {}
    Scheduled(const Scheduled&) = delete;
    Scheduled& operator=(const Scheduled&) = delete;
    ~Scheduled() {
      _made->stop();
      *_live = false;
    }
    MaintenanceSchedule* operator->() const { return _made.get(); }

   private:
    const std::shared_ptr<MaintenanceSchedule> _made;
    const std::shared_ptr<bool> _live;
  };

  // Node `i`'s schedule over `runs`, walking `known`; each run that ended is
  // added to `ended`, which outlives it, each wait begun to `waits`.
  Scheduled schedule(size_t i, std::shared_ptr<Maintenance> runs, std::vector<std::pair<RepoId, Maintained>>& ended, MaintenanceScheduleOptions options = {}) {
    const auto live = std::make_shared<bool>(true);
    auto made = std::make_shared<MaintenanceSchedule>(
        [this, i, runs, live, &ended](const RepoId& repo, boost::asio::any_io_executor executor, std::function<void(Maintained)> done) {
          runs->maintain(repositories.at(i), repo, std::move(executor), [&ended, repo, live, done = std::move(done)](Maintained got) {
            if (!*live) return;
            ended.emplace_back(repo, got);
            done(std::move(got));
          });
        },
        [this, i, runs, live](const RepoId& repo, boost::asio::any_io_executor executor, std::function<void(MaintenanceOwed)> done) {
          runs->owed(repositories.at(i), repo, std::move(executor), [this, live, done = std::move(done)](MaintenanceOwed got) {
            if (!*live) return;
            tests.push_back(got);
            done(std::move(got));
          });
        },
        [this](std::optional<RepoId>, boost::asio::any_io_executor executor, std::function<void(RepoPage)> done) {
          boost::asio::post(executor, [done = std::move(done), page = RepoPage{true, known, true, std::nullopt, {}}] { done(page); });
        },
        [this](std::chrono::milliseconds, std::function<void()> fn) { waits.push_back(std::move(fn)); }, RepoId{}, world.io.get_executor(),
        dannan::status::ScopedLogger(dannan::status::null_sink(), "maint"), options);
    return {std::move(made), live};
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

  // A pack store on node 0 whose blocking jobs run one at a time, each only
  // when the test lets it: what the test does between two jobs happens
  // between them on every run.
  struct Stepped {
    boost::asio::io_context jobs;
    std::shared_ptr<PackStore> packs;
    std::atomic<bool> running{false};
    std::atomic<size_t> ran{0};
  };
  void open(Stepped& stepped) {
    PackStoreOptions options;
    options.piece_bytes = piece_bytes;
    stepped.packs = std::make_shared<PackStore>(
        *data_stores.at(0), *control_stores.at(0), nodes.node(0).memory(), time, stepped.jobs.get_executor(),
        [this] { return nodes.node(0).context().nodes().active().size(); }, options);
  }
  // Starts the next job, if one waits and none runs.
  void step(const std::shared_ptr<Stepped>& stepped) {
    if (stepped->running.exchange(true)) return;
    boost::asio::post(blocking, [stepped] {
      stepped->jobs.restart();
      stepped->ran += stepped->jobs.poll_one();
      stepped->running = false;
    });
  }
  // Runs what is left, so nothing of it outlives the test.
  void finish(Stepped& stepped) {
    ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !stepped.running; }));
    stepped.jobs.restart();
    stepped.jobs.poll();
  }

  // Cuts node 0 off. The simulated network ends a call to a node it cut away
  // only at the call's whole deadline, minutes for an offer, so what comes
  // next waits until node 0 counts no other node as there.
  void cut_off() { nodes.network().partition({{0}, {1, 2}}); }
  bool sees_itself_alone() { return nodes.node(0).context().nodes().active().size() == 1; }

  // A build on node 0 which is cut off from the others between two of its
  // blocking jobs, the first time `when` holds there.
  Maintained cut_off_build(const std::function<bool(const Stepped&)>& when) {
    const auto kept = outlive_stores(std::make_shared<Stepped>());
    auto& stepped = *kept;
    open(stepped);
    MaintenanceOptions options;
    options.lease = std::chrono::seconds(5);
    auto alone = Maintenance::make(
        stores.api(0), [this] { return members(0); }, stepped.packs, files, world.io.get_executor(),
        dannan::status::ScopedLogger(dannan::status::null_sink(), "maint"), options);
    auto ended = std::make_shared<std::optional<Maintained>>();
    alone->maintain(repositories.at(0), a_repo(), world.io.get_executor(), [ended](Maintained got) { *ended = std::move(got); });
    bool cut = false;
    EXPECT_TRUE(dagda::test::run_paced(world, [&] {
      if (ended->has_value()) return true;
      if (stepped.running) return false;
      if (!cut && when(stepped)) {
        cut_off();
        cut = true;
      }
      if (cut && !sees_itself_alone()) return false;
      step(kept);
      return false;
    })) << "the build never ended";
    EXPECT_TRUE(cut) << "the node was never cut off";
    finish(stepped);
    return ended->value_or(Maintained{});
  }

  // Neither index is named, then the nodes meet again and the next build
  // names both, which every node uses.
  void expect_nothing_named_then_built() {
    const auto before = loaded(0);
    ASSERT_TRUE(before);
    EXPECT_TRUE(before->multis.empty()) << "a multi-pack index too few nodes hold was named";
    EXPECT_FALSE(reach_of(0)) << "a reachability index was named";
    nodes.network().heal();
    ASSERT_TRUE(caught_up(0));
    expect_built();
  }
  void expect_built() {
    const auto ran = maintain(0);
    ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
    EXPECT_EQ(ran->built, 1u) << ran->why;
    for (size_t i = 0; i < nodes.size(); ++i) {
      const auto snapshot = loaded(i);
      ASSERT_TRUE(snapshot) << "node " << i;
      EXPECT_EQ(snapshot->multis.size(), 1u) << "node " << i;
      EXPECT_TRUE(snapshot->reach) << "node " << i << ": " << snapshot->reach_why;
    }
  }

  // The repository built, then its multi-pack index's record moved to `id`,
  // which cannot be used: every node loads it all the same, saying why it
  // walks, and the next build makes both indexes again.
  void expect_skipped(const PackId& id) {
    ASSERT_TRUE(commit(0, {SetMultiPackIndex{a_repo(), id}}).done());
    for (size_t i = 0; i < nodes.size(); ++i) {
      converge(i, a_repo());
      const auto got = call<SnapshotLoaded>(
          world, [&](auto executor, auto done) { load_snapshot(repositories.at(i), packs.at(i), a_repo(), true, deadline, executor, done); });
      ASSERT_TRUE(got) << "node " << i << " never answered";
      ASSERT_TRUE(got->finished && got->snapshot) << "node " << i << ": " << got->why;
      EXPECT_EQ(got->snapshot->packs.size(), 1u) << "node " << i;
      EXPECT_TRUE(got->snapshot->multis.empty()) << "node " << i;
      EXPECT_FALSE(got->snapshot->reach) << "node " << i;
      EXPECT_TRUE(got->snapshot->indexes_behind()) << "node " << i << ": nothing asks for the next build";
      EXPECT_NE(got->snapshot->reach_why.find(dagda::store::to_string(id)), std::string::npos) << "node " << i << ": " << got->snapshot->reach_why;
    }
    expect_built();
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
  // What a schedule here walks, what its tests of a repository said and what
  // it waits to do.
  std::vector<RepoId> known;
  std::vector<MaintenanceOwed> tests;
  std::vector<std::function<void()>> waits;
};

TEST_F(MaintenanceTest, AMultiPackIndexOneNodeHoldsIsNotNamed) {
  make();
  // The first job reads the pack's own index, the lease already held; the
  // next writes the multi-pack index.
  const auto ran = cut_off_build([](const Stepped& stepped) { return stepped.ran == 1; });
  EXPECT_FALSE(ran.finished);
  EXPECT_EQ(ran.built, 0u);
  EXPECT_NE(ran.why.find("the multi-pack index could not be written"), std::string::npos) << ran.why;
  EXPECT_NE(ran.why.find("short of 2"), std::string::npos) << ran.why;
  expect_nothing_named_then_built();
}

TEST_F(MaintenanceTest, AReachabilityIndexOneNodeHoldsIsNotNamed) {
  make();
  const auto snapshot = loaded(0);
  ASSERT_TRUE(snapshot);
  const auto midx = dagda::store::object_id(git::multi_pack_index_of(sha1, snapshot->packs));
  // Cut off once the others hold the multi-pack index, its write over: only
  // the reachability index is left to write.
  const auto ran = cut_off_build([&](const Stepped&) { return stores.api(1).control().has(midx) && stores.api(2).control().has(midx); });
  EXPECT_FALSE(ran.finished);
  EXPECT_EQ(ran.built, 0u);
  EXPECT_NE(ran.why.find("the reachability index could not be written"), std::string::npos) << ran.why;
  EXPECT_NE(ran.why.find("short of 2"), std::string::npos) << ran.why;
  expect_nothing_named_then_built();
}

TEST_F(MaintenanceTest, AMultiPackIndexThatIsNoIndexIsSkipped) {
  make();
  ASSERT_EQ(maintain(0)->built, 1u);
  const auto written = call<IndexWritten>(world, [&](auto executor, auto done) {
    packs.at(0)->write_index(std::vector<uint8_t>{'n', 'o', 't', ' ', 'a', 'n', ' ', 'i', 'n', 'd', 'e', 'x'}, deadline, executor, done);
  });
  ASSERT_TRUE(written && written->finished) << (written ? written->why : "never answered");
  expect_skipped(written->id);
}

TEST_F(MaintenanceTest, APacksOwnIndexNamedAsAMultiPackIndexIsSkipped) {
  make();
  ASSERT_EQ(maintain(0)->built, 1u);
  const auto snapshot = loaded(0);
  ASSERT_TRUE(snapshot);
  expect_skipped(object_of(snapshot->packs.front().name));
}

TEST_F(MaintenanceTest, AMultiPackIndexNoNodeHoldsIsSkipped) {
  make();
  ASSERT_EQ(maintain(0)->built, 1u);
  expect_skipped(dagda::store::object_id(std::vector<uint8_t>{'l', 'o', 's', 't'}));
}

// Two packs, the multi-pack index over both withheld from every node: a load
// finds every object of both all the same, each where a load that has it does.
TEST_F(MaintenanceTest, WithItsMultiPackIndexWithheldALoadStillFindsEveryPackAndObject) {
  make();
  const auto c4 = push_c4(0);
  ASSERT_EQ(maintain(0)->built, 1u);
  const auto whole = loaded(0);
  ASSERT_TRUE(whole);
  ASSERT_EQ(whole->packs.size(), 2u);
  ASSERT_EQ(whole->multis.size(), 1u);
  ASSERT_EQ(whole->multis.front()->pack_names().size(), 2u);
  std::vector<git::ObjectId> ids{c4};
  for (const auto& [type, content] : r.objects)
    ids.push_back(git::object_id(sha1, type, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(content.data()), content.size())));

  ASSERT_TRUE(commit(0, {SetMultiPackIndex{a_repo(), dagda::store::object_id(std::vector<uint8_t>{'l', 'o', 's', 't'})}}).done());
  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto without = loaded(i);
    ASSERT_TRUE(without) << "node " << i;
    EXPECT_TRUE(without->multis.empty()) << "node " << i;
    ASSERT_EQ(without->packs.size(), 2u) << "node " << i;
    std::set<git::PackName> searched;
    for (const auto& id : ids) {
      const auto there = whole->locator().find(id);
      ASSERT_TRUE(there) << id.hex();
      const auto found = without->locator().find(id);
      ASSERT_TRUE(found) << "node " << i << " lost " << id.hex();
      EXPECT_EQ(*found, *there) << "node " << i << ": " << id.hex();
      searched.insert(found->pack);
    }
    EXPECT_EQ(searched.size(), 2u) << "node " << i;
    EXPECT_EQ(without->resolve("refs/heads/main"), c4) << "node " << i;
  }
}

// The multi-pack index's read never ends: the load does not wait its whole
// deadline for it, and does not fail.
TEST_F(MaintenanceTest, AMultiPackIndexNotReadInTimeIsSkipped) {
  make();
  ASSERT_EQ(maintain(0)->built, 1u);
  const auto kept = outlive_stores(std::make_shared<Stepped>());
  auto& stepped = *kept;
  open(stepped);
  auto ended = std::make_shared<std::optional<SnapshotLoaded>>();
  const auto from = world.now_ms();
  load_snapshot(repositories.at(0), stepped.packs, a_repo(), true, deadline, world.io.get_executor(), [ended](SnapshotLoaded got) { *ended = std::move(got); });
  const bool answered = dagda::test::run_paced(world, [&] {
    if (ended->has_value()) return true;
    if (!stepped.running && stepped.ran == 0) step(kept);
    return false;
  });
  const auto took = world.now_ms() - from;
  finish(stepped);
  ASSERT_TRUE(answered) << "the load never ended";
  ASSERT_TRUE((*ended)->finished && (*ended)->snapshot) << (*ended)->why;
  EXPECT_LT(took, static_cast<uint64_t>(deadline.count()));
  EXPECT_EQ((*ended)->snapshot->packs.size(), 1u);
  EXPECT_TRUE((*ended)->snapshot->multis.empty());
  EXPECT_FALSE((*ended)->snapshot->reach);
}

// The deadline passes between two steps of a load, whichever two: the load
// answers all the same, finished or saying why.
TEST_F(MaintenanceTest, ALoadWhoseDeadlinePassesBetweenAnyTwoStepsStillAnswers) {
  make();
  ASSERT_EQ(maintain(0)->built, 1u);
  // Short, as each turn waits one out in real time.
  constexpr std::chrono::milliseconds brief{1000};
  bool whole = false;
  for (size_t steps = 1; !whole; ++steps) {
    ASSERT_LT(steps, 100u) << "a load of one pack never ran to its end";
    boost::asio::io_context own;
    auto ended = std::make_shared<std::optional<SnapshotLoaded>>();
    const auto until = world.now_ms() + static_cast<uint64_t>(brief.count()) + 1;
    load_snapshot(repositories.at(0), packs.at(0), a_repo(), true, brief, own.get_executor(), [ended](SnapshotLoaded got) { *ended = std::move(got); });
    size_t ran = 0;
    const bool answered = dagda::test::run_paced(world, [&] {
      if (ran < steps || world.now_ms() > until) {
        own.restart();
        ran += own.poll_one();
      }
      return ended->has_value();
    });
    EXPECT_TRUE(answered) << "the deadline passed after step " << steps << " and the load never answered";
    whole = !answered || ran < steps;
    own.restart();
    own.poll();
  }
}

TEST_F(MaintenanceTest, APushOnACutOffNodeIsAcceptedAndItsIndexReachesTheOthers) {
  make();
  ASSERT_TRUE(caught_up(0));
  // Nothing owed on any node, so no check is under way for the cut to lose:
  // that case is OwedCopiesTest's.
  ASSERT_NO_FATAL_FAILURE(landed({}, {}));
  cut_off();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return sees_itself_alone(); })) << "node 0 never saw the others gone";
  const auto c4 = push_c4(0);
  const auto snapshot = loaded(0);
  ASSERT_TRUE(snapshot);
  ASSERT_EQ(snapshot->packs.size(), 2u);
  ASSERT_EQ(snapshot->resolve("refs/heads/main"), c4);
  std::vector<dagda::store::ObjectId> indexes;
  for (const auto& pack : snapshot->packs)
    if (pack.index->find(c4)) indexes.push_back(object_of(pack.name));
  ASSERT_EQ(indexes.size(), 1u);
  EXPECT_FALSE(stores.api(1).control().has(indexes.front()));
  EXPECT_FALSE(stores.api(2).control().has(indexes.front()));
  nodes.network().heal();
  // No node loads the repository here: the copies come of themselves.
  landed(indexes, {});
}

// One presence check, the first made once armed, kept from the network: never
// sent and never answered, as a call is whose frame or reply was lost. The
// caller's own deadline is all that ends it.
struct Hold {
  std::atomic<bool> armed{false};
  std::atomic<bool> held{false};
  bool takes(dannan::net::MessageType type) {
    if (type != dagda::store::message::have_object || !armed.exchange(false)) return false;
    held = true;
    return true;
  }
};
class HoldingTransport final : public dannan::net::Transport {
 public:
  HoldingTransport(std::shared_ptr<dannan::net::Transport> inner, std::shared_ptr<Hold> hold) : _inner(std::move(inner)), _hold(std::move(hold)) {}
  void listen() override { _inner->listen(); }
  void start() override { _inner->start(); }
  uint16_t bound_port() const override { return _inner->bound_port(); }
  void stop_serving() override { _inner->stop_serving(); }
  void stop_calling() override { _inner->stop_calling(); }
  std::shared_ptr<dannan::net::CallHandle> call(const dannan::membership::NodeRecord& peer, dannan::net::MessageType type, dannan::net::Bytes payload,
                                                dannan::sched::FrameType frame, boost::asio::any_io_executor executor, dannan::net::Client::Done done,
                                                dannan::net::CallWatch watch = {}) override {
    if (_hold->takes(type)) return std::make_shared<dannan::net::CallHandle>();
    return _inner->call(peer, type, std::move(payload), frame, std::move(executor), std::move(done), watch);
  }
  std::shared_ptr<dannan::net::CallHandle> call(const dannan::net::Endpoint& endpoint, dannan::net::MessageType type, dannan::net::Bytes payload,
                                                dannan::sched::FrameType frame, boost::asio::any_io_executor executor, dannan::net::Client::Done done,
                                                dannan::net::CallWatch watch = {}) override {
    return _inner->call(endpoint, type, std::move(payload), frame, std::move(executor), std::move(done), watch);
  }
  bool send(const dannan::identity::NodeId& peer, dannan::net::Lane lane, const dannan::net::Message& message, dannan::sched::FrameType frame,
            bool best_effort = false) override {
    return _inner->send(peer, lane, message, frame, best_effort);
  }
  size_t broadcast(const dannan::net::Message& message) override { return _inner->broadcast(message); }
  size_t broadcast_best_effort(const dannan::net::Message& message, dannan::sched::FrameType frame) override {
    return _inner->broadcast_best_effort(message, frame);
  }
  size_t broadcast_notify(const dannan::net::Message& message, dannan::sched::FrameType frame) override { return _inner->broadcast_notify(message, frame); }
  bool has_route(const dannan::identity::NodeId& peer, dannan::net::Lane lane) const override { return _inner->has_route(peer, lane); }
  void close_route(const dannan::identity::NodeId& peer, dannan::net::Lane lane, const std::string& why) override { _inner->close_route(peer, lane, why); }
  void note_peer(const dannan::membership::NodeRecord& peer) override { _inner->note_peer(peer); }
  void set_maintained_peers(std::function<std::vector<dannan::membership::NodeRecord>()> peers) override { _inner->set_maintained_peers(std::move(peers)); }
  void invalidate_identity_association(const dannan::membership::IdentityReset& reset) override { _inner->invalidate_identity_association(reset); }
  dannan::net::ClientStats stats() const override { return _inner->stats(); }
  dannan::net::WorkStats work_stats() const override { return _inner->work_stats(); }
  std::optional<std::chrono::milliseconds> peer_latency(const dannan::identity::NodeId& peer) const override { return _inner->peer_latency(peer); }
  std::map<dannan::identity::NodeId, std::chrono::milliseconds> peer_latencies() const override { return _inner->peer_latencies(); }
  std::optional<dannan::net::Purpose> path_of(const dannan::identity::NodeId& peer, dannan::net::Lane lane) const override {
    return _inner->path_of(peer, lane);
  }
  size_t release_stalled(const std::optional<dannan::identity::NodeId>& peer) override { return _inner->release_stalled(peer); }
  size_t stalled() const override { return _inner->stalled(); }

 private:
  const std::shared_ptr<dannan::net::Transport> _inner;
  const std::shared_ptr<Hold> _hold;
};

// What a node owes is paid as soon as those it owes are back, and one call that
// is never answered delays no copy that does not need its answer.
class OwedCopiesTest : public MaintenanceTest {
 protected:
  OwedCopiesTest() : OwedCopiesTest(std::make_shared<Hold>()) {}
  // A call's own deadline, and the longest the copies may take once the others
  // are back, in the world's time: far more than they need, and far less than
  // a wait for one lost call.
  static constexpr std::chrono::milliseconds call_deadline{30000};
  static constexpr uint64_t in_time_ms = 15000;

  // A push on node 0 while it is cut off, then the others back: whether node 2
  // holds the push's index in time, one check held on the way if `silent`.
  void node_two_is_paid(bool silent) {
    using Kind = dannan::RosterChange::Kind;
    make();
    ASSERT_TRUE(caught_up(0));
    // Nothing owed and no copy under way, so the cut catches no such call.
    ASSERT_NO_FATAL_FAILURE(landed({}, {}));
    // Dannan 0.14.2 tells of no return whose departure it had not yet told, so
    // the others come back only once node 0's watchers know both gone.
    auto gone = std::make_shared<std::set<dannan::identity::NodeId>>();
    auto& roster = nodes.node(0).context().nodes();
    const auto watch = roster.watch(world.io.get_executor(), [gone](dannan::RosterChange change) {
      if (change.kind == Kind::left) gone->insert(change.node.id);
    });
    cut_off();
    const bool told = dagda::test::run_paced(world, [&] { return sees_itself_alone() && gone->size() == 2; });
    roster.unwatch(watch);
    ASSERT_TRUE(told) << "node 0's watchers were told of " << gone->size() << " gone";
    const auto c4 = push_c4(0);
    const auto snapshot = loaded(0);
    ASSERT_TRUE(snapshot);
    std::vector<dagda::store::ObjectId> indexes;
    for (const auto& pack : snapshot->packs)
      if (pack.index->find(c4)) indexes.push_back(object_of(pack.name));
    ASSERT_EQ(indexes.size(), 1u);
    ASSERT_GT(stores.node(0).store().owed_count(), 0u) << "no DATA is owed, so no check is made";
    ASSERT_GT(stores.node(0).store().control_owed_count(), 0u) << "the index is not owed";
    _hold->armed = silent;
    nodes.network().heal();
    ASSERT_TRUE(dagda::test::run_paced(world, [&] { return nodes.node(0).context().nodes().active().size() == nodes.size(); }))
        << "node 0 never saw the others back";
    const auto from = world.now_ms();
    ASSERT_TRUE(dagda::test::run_paced(world, [&] { return stores.api(2).control().has(indexes.front()); })) << "node 2 never held the index";
    const auto took = world.now_ms() - from;
    EXPECT_EQ(_hold->held.load(), silent) << "whether a check was held";
    EXPECT_LT(took, in_time_ms) << "ms of the world's time from the others' return to node 2 holding the index";
  }

 private:
  explicit OwedCopiesTest(const std::shared_ptr<Hold>& hold)
      : MaintenanceTest(no_timers(),
                        [hold](size_t i, dannan::NodeConfig& config) {
                          // Every membership pass is over before the others are back, so both returns are told.
                          config.exchange_budget = std::chrono::milliseconds(100);
                          if (i != 0) return;
                          config.transport = [hold,
                                              transport = config.transport](dannan::net::TransportHooks hooks) -> std::shared_ptr<dannan::net::Transport> {
                            return std::make_shared<HoldingTransport>(transport(std::move(hooks)), hold);
                          };
                        }),
        _hold(hold) {}
  // The stores' own retries out of reach, so a return alone brings the copies.
  static dagda::test::SimStoreOptions no_timers() {
    auto out = store_options();
    out.configure = [](size_t, dagda::NodeOptions& options) {
      options.store.control_call = call_deadline;
      options.store.owed_retry = std::chrono::hours(1);
      options.store.prompt_retry = std::chrono::hours(1);
    };
    return out;
  }

  const std::shared_ptr<Hold> _hold;
};

TEST_F(OwedCopiesTest, ArePaidWhenTheOthersAreBack) { node_two_is_paid(false); }

// Red on Dagda 0.8.6: its owed pass makes one check at a time, so a check that
// is never answered delays every copy behind it by control_call. Dagda 0.9.0
// mends the owed pass: enabled at that repin, when it must pass, and never
// deleted (Lir, 2026-12-21).
TEST_F(OwedCopiesTest, DISABLED_ArePaidThoughOneCheckIsNeverAnswered) { node_two_is_paid(true); }

// Node 0's maintenance and pack store on a pool of their own, as the daemon
// runs them, held at one step just before the call to the store goes out.
class MaintenanceStopTest : public MaintenanceTest {
 protected:
  void SetUp() override { held = let_go.get_future().share(); }
  // As the daemon stops, whether the case came to its own stop or not: what
  // was made stopped, the held step let go and the pool joined, so nothing
  // more runs there to reach what this fixture holds. The pool itself goes
  // only after the stores (outlive_stores).
  void TearDown() override {
    if (joined) return;
    if (stopped) stopped->stop();
    if (stored_in) stored_in->stop();
    release();
    (void)join();
  }
  void release() {
    if (!released.exchange(true)) let_go.set_value();
  }
  // Joins the pool with the world running; whether it ended in the world's time.
  bool join() {
    std::atomic<bool> done{false};
    std::thread joiner([&] {
      pool->join();
      done = true;
    });
    const bool in_time = dagda::test::run_paced(world, [&] { return done.load(); });
    joiner.join();
    joined = true;
    return in_time;
  }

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
    stored_in = std::make_shared<PackStore>(
        *data_stores.at(0), *control_stores.at(0), nodes.node(0).memory(), time, pool->get_executor(),
        [this] { return nodes.node(0).context().nodes().active().size(); }, pieces);
    stopped = Maintenance::make(
        stores.api(0), [this] { return members(0); }, stored_in, files, pool->get_executor(),
        dannan::status::ScopedLogger(dannan::status::null_sink(), "maint"), options);
  }

  // Asks for a run of a_repo() and brings it to the held step.
  bool brought_there() {
    stopped->maintain(repositories.at(0), a_repo(), pool->get_executor(), [this](Maintained out) { ended = std::move(out); });
    return dagda::test::run_paced(world, [&] { return reached.load(); });
  }

  // Stops, lets the held call go out and joins the pool with the world
  // running. What the join found is read only after it: how long it took by
  // the world's time, or none when it never ended.
  std::optional<std::chrono::milliseconds> stop_and_join() {
    const auto from = time.now();
    stopped->stop();
    stored_in->stop();
    release();
    const bool in_time = join();
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(time.now() - from);
    EXPECT_TRUE(ended.has_value()) << "the pool was joined with the run still out";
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
  std::atomic<bool> released{false};
  std::shared_future<void> held;
  // Written on the pool, read once it is joined.
  std::optional<Maintained> ended;
  // Kept by the base until its stores have stopped: they answer on it, and a
  // run's halt bound made a timer there (the stores' answer may drop the run).
  std::shared_ptr<boost::asio::thread_pool> pool = outlive_stores(std::make_shared<boost::asio::thread_pool>(2));
  bool joined = false;
  std::shared_ptr<PackStore> stored_in;
  std::shared_ptr<Maintenance> stopped;
};

TEST_F(MaintenanceStopTest, AStopWithTheLeaseBeingTakenLoadsNothing) {
  make();
  hold_at(MaintenanceStep::acquire);
  ASSERT_TRUE(brought_there());
  ASSERT_TRUE(stop_and_join());
  ASSERT_TRUE(ended);
  EXPECT_FALSE(ended->finished);
  EXPECT_EQ(ended->why, "maintenance stopped");
  EXPECT_EQ(stepped(), (std::vector{MaintenanceStep::acquire}));
}

TEST_F(MaintenanceStopTest, AStopWithALoadOutBuildsNothing) {
  make();
  hold_at(MaintenanceStep::load);
  ASSERT_TRUE(brought_there());
  ASSERT_TRUE(stop_and_join());
  ASSERT_TRUE(ended);
  EXPECT_FALSE(ended->finished);
  EXPECT_EQ(ended->built, 0u);
  EXPECT_EQ(stepped(), (std::vector{MaintenanceStep::acquire, MaintenanceStep::load}));
}

TEST_F(MaintenanceStopTest, AStopWithTheCommitOutKeepsItAndLoadsNoMore) {
  make();
  hold_at(MaintenanceStep::commit);
  ASSERT_TRUE(brought_there());
  ASSERT_TRUE(stop_and_join());
  ASSERT_TRUE(ended);
  EXPECT_EQ(ended->built, 1u);
  EXPECT_EQ(stepped(), (std::vector{MaintenanceStep::acquire, MaintenanceStep::load, MaintenanceStep::build, MaintenanceStep::commit}));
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
  // pool, joined, goes, then the store. A stop waits on the world, so it has a
  // thread. The pool's own end is the fixture's, after the stores.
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
  nodes.stop(0);
  EXPECT_TRUE(dagda::test::run_paced(world, [&] { return time.now() - out_since > each * 5 / 4; }));
  ASSERT_TRUE(ended);
  EXPECT_FALSE(ended->finished);
}

TEST_F(MaintenanceStopTest, ARunAskedForAfterAStopIsAnsweredAndCallsNothing) {
  make();
  hold_at(MaintenanceStep::acquire);
  ASSERT_TRUE(brought_there());
  stopped->stop();
  std::optional<Maintained> late;
  std::optional<MaintenanceOwed> owed;
  stopped->maintain(repositories.at(0), a_repo(), pool->get_executor(), [&](Maintained out) { late = std::move(out); });
  stopped->owed(repositories.at(0), a_repo(), pool->get_executor(), [&](MaintenanceOwed out) { owed = std::move(out); });
  ASSERT_TRUE(stop_and_join()) << "a second stop is the first";
  ASSERT_TRUE(late);
  EXPECT_FALSE(late->finished);
  EXPECT_EQ(late->why, "maintenance stopped");
  ASSERT_TRUE(owed);
  EXPECT_FALSE(owed->finished);
  EXPECT_EQ(stepped(), (std::vector{MaintenanceStep::acquire})) << "the late one was begun";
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
  EXPECT_FALSE(behind->build_due(by_packs));
  EXPECT_TRUE(behind->locator().find(tip));
  EXPECT_FALSE(behind->reach->position(tip));

  tip = push_commit(0, tip, 1700000700);
  const auto past = loaded(0);
  ASSERT_TRUE(past);
  EXPECT_TRUE(past->build_due(by_packs));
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
  const auto pushed = loaded(0);
  ASSERT_TRUE(pushed);
  ASSERT_FALSE(pushed->build_due({}));
  ASSERT_TRUE(commit(0, {RemovePack{a_repo(), object_of(first->packs.front().name)}}).done());
  const auto withdrawn = loaded(0);
  ASSERT_TRUE(withdrawn);
  EXPECT_TRUE(withdrawn->build_due({}));
}

TEST_F(MaintenanceTest, WhileAnotherNodeHoldsTheLeaseTheWorkIsLeftToIt) {
  make();
  const auto held = call<dagda::lease::Acquisition>(
      world, [&](auto executor, auto done) { stores.api(1).leases().acquire(maintenance_scope, maintenance_lease(a_repo()), deadline, executor, done); });
  ASSERT_TRUE(held && held->outcome == dagda::lease::Acquisition::Outcome::taken) << (held ? held->why : "never answered");
  // Waits 500 ms for the store's work to spread: Dagda 0.8.6 gives no report that its threads' work is done.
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
  std::vector<std::pair<RepoId, Maintained>> ended;
  MaintenanceScheduleOptions options;
  options.waiting = 1;
  const auto bounded = schedule(0, maintenance.at(0), ended, options);
  // The first starts at once, the second waits, a third is past the bound;
  // the second asked twice waits once.
  bounded->after_push(a_repo(1));
  bounded->after_push(a_repo(2));
  bounded->after_push(a_repo(2));
  bounded->after_push(a_repo(3));
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return ended.size() == 2; }));
  // Proved by waiting 500 ms: Dagda 0.8.6 gives no report that its threads' work is done, so nothing more happening is shown by waiting.
  dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(500));
  ASSERT_EQ(ended.size(), 2u);
  EXPECT_EQ(ended[0].first, a_repo(1));
  EXPECT_EQ(ended[1].first, a_repo(2));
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
  std::vector<std::pair<RepoId, Maintained>> ended;
  const auto asked = schedule(1, maintenance.at(1), ended);
  asked->after_fetch(a_repo());
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return ended.size() == 1; }));
  EXPECT_TRUE(ended[0].second.finished) << ended[0].second.why;
  EXPECT_EQ(ended[0].second.built, 1u);
  const auto snapshot = loaded(2);
  ASSERT_TRUE(snapshot);
  EXPECT_FALSE(snapshot->indexes_behind());
}

TEST_F(MaintenanceTest, ABuildThatEndedShortIsNotRepeatedForAFetchUntilAPushAsks) {
  make();
  MaintenanceOptions options;
  options.reach.reader.max_object_size = 1;  // every object past the bound: the build cannot read one
  auto failing = Maintenance::make(
      stores.api(0), [this] { return members(0); }, packs.at(0), files, world.io.get_executor(),
      dannan::status::ScopedLogger(dannan::status::null_sink(), "maint"), options);
  std::vector<std::pair<RepoId, Maintained>> ended;
  const auto asked = schedule(0, failing, ended);

  asked->after_fetch(a_repo());
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return ended.size() == 1; }));
  EXPECT_FALSE(ended[0].second.finished);

  asked->after_fetch(a_repo());
  // Proved by waiting 500 ms: Dagda 0.8.6 gives no report that its threads' work is done, so nothing more happening is shown by waiting.
  dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(500));
  EXPECT_EQ(ended.size(), 1u);
  asked->after_push(a_repo());
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return ended.size() == 2; }));
  EXPECT_FALSE(ended[1].second.finished);
  asked->after_fetch(a_repo());
  // Proved by waiting 500 ms: Dagda 0.8.6 gives no report that its threads' work is done, so nothing more happening is shown by waiting.
  dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(500));
  EXPECT_EQ(ended.size(), 2u);
}

TEST_F(MaintenanceTest, ANodesStartIndexesWhatIsBehindThoughNobodyAsks) {
  make(a_repo(1));
  make(a_repo(2));
  ASSERT_EQ(maintain(0, a_repo(2))->built, 1u);
  converge(1, a_repo(1));
  converge(1, a_repo(2));
  known = {a_repo(1), a_repo(2)};
  std::vector<std::pair<RepoId, Maintained>> ended;
  const auto walking = schedule(1, maintenance.at(1), ended);
  walking->start();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !waits.empty(); })) << "the walk never ended";
  ASSERT_EQ(ended.size(), 1u) << "only the first is behind";
  EXPECT_EQ(ended[0].first, a_repo(1));
  EXPECT_EQ(ended[0].second.built, 1u) << ended[0].second.why;
}

TEST_F(MaintenanceTest, AWalkRollsUpACoveredRepositoryWhoseRepackIsDue) {
  make();
  push_c4(0);
  ASSERT_EQ(maintain(0)->built, 1u);
  const auto covered = loaded(0);
  ASSERT_TRUE(covered);
  ASSERT_EQ(covered->packs.size(), 2u);
  ASSERT_FALSE(covered->indexes_behind()) << "a fetch would ask";
  MaintenanceOptions options;
  options.repack.auto_packs = 1;
  options.repack.geometric_factor = 1000;  // the pack of one commit is out of progression beside the first
  options.repack.spool = spool;
  auto rolling = Maintenance::make(
      stores.api(0), [this] { return members(0); }, packs.at(0), files, world.io.get_executor(),
      dannan::status::ScopedLogger(dannan::status::null_sink(), "maint"), options);
  known = {a_repo()};
  std::vector<std::pair<RepoId, Maintained>> ended;
  const auto walking = schedule(0, rolling, ended);
  walking->start();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !waits.empty(); })) << "the walk never ended";
  ASSERT_EQ(ended.size(), 1u);
  EXPECT_TRUE(ended[0].second.finished) << ended[0].second.why;
  EXPECT_EQ(ended[0].second.repacked, 1u) << ended[0].second.why;
  EXPECT_EQ(ended[0].second.left, RepackLeft::nothing);
  const auto after = loaded(1);
  ASSERT_TRUE(after);
  EXPECT_EQ(after->packs.size(), 1u);
}

TEST_F(MaintenanceTest, WhatTheLeasesHolderLeftWhenItStoppedIsDoneByTheNodeThatFoundItHeld) {
  make();
  const auto held = call<dagda::lease::Acquisition>(
      world, [&](auto executor, auto done) { stores.api(1).leases().acquire(maintenance_scope, maintenance_lease(a_repo()), deadline, executor, done); });
  ASSERT_TRUE(held && held->outcome == dagda::lease::Acquisition::Outcome::taken) << (held ? held->why : "never answered");
  // Waits 500 ms for the store's work to spread: Dagda 0.8.6 gives no report that its threads' work is done.
  dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(500));
  std::vector<std::pair<RepoId, Maintained>> ended;
  const auto asked = schedule(0, maintenance.at(0), ended);
  asked->after_push(a_repo());
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return ended.size() == 1; }));
  ASSERT_TRUE(ended[0].second.held_elsewhere);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !waits.empty(); })) << "left to the holder for ever";
  ASSERT_EQ(waits.size(), 1u);

  // Its holder is gone with nothing built, and its lease with it.
  ASSERT_TRUE(held->lease);
  const auto released = call<dagda::lease::Release>(world, [&](auto executor, auto done) {
    stores.api(1).leases().release(maintenance_scope, maintenance_lease(a_repo()), *held->lease, deadline, executor, done);
  });
  ASSERT_TRUE(released && released->released) << (released ? released->why : "never answered");
  // A majority holds the release; the lease is asked for on node 0's own copy.
  ASSERT_TRUE(dagda::test::run_paced(world, [&] {
    const auto copy = stores.api(0).leases().read(maintenance_scope, maintenance_lease(a_repo()));
    return copy && copy->epoch > held->lease->epoch;
  })) << "node 0 never heard of the release";
  waits.front()();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return ended.size() == 2; }));
  EXPECT_EQ(ended[1].second.built, 1u) << ended[1].second.why;
}

TEST_F(MaintenanceTest, WhatANodeHadQueuedWhenItStoppedIsDoneByAnothersDailyWalk) {
  std::vector<std::pair<RepoId, Maintained>> ended;
  const auto walking = schedule(1, maintenance.at(1), ended);
  walking->start();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return waits.size() == 1; })) << "the walk never ended";
  ASSERT_TRUE(tests.empty()) << "there is no repository yet";

  // Made and pushed after that walk, to a node that stops before it has run
  // anything.
  make();
  known = {a_repo()};
  converge(1, a_repo());
  {
    std::vector<std::pair<RepoId, Maintained>> never;
    const auto stopping = schedule(0, maintenance.at(0), never);
    stopping->after_push(a_repo());
    stopping->stop();
    // Proved by waiting 500 ms: Dagda 0.8.6 gives no report that its threads' work is done, so nothing more happening is shown by waiting.
    dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(500));
    ASSERT_TRUE(never.empty());
  }
  ASSERT_EQ(waits.size(), 1u);
  const auto daily = waits.front();
  daily();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return ended.size() == 1; })) << "forgotten with the node that stopped";
  EXPECT_EQ(ended[0].second.built, 1u) << ended[0].second.why;
}

TEST_F(MaintenanceTest, ADeletedRepositoryIsOwedNothing) {
  make();
  ASSERT_TRUE(commit(0, {DeleteRepo{a_repo()}}).done());
  known = {a_repo()};
  std::vector<std::pair<RepoId, Maintained>> ended;
  const auto walking = schedule(0, maintenance.at(0), ended);
  walking->start();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !waits.empty(); })) << "the walk never ended";
  ASSERT_EQ(tests.size(), 1u);
  EXPECT_TRUE(tests[0].finished) << tests[0].why;
  EXPECT_FALSE(tests[0].owed);
  EXPECT_TRUE(ended.empty());
}

TEST_F(MaintenanceTest, ADeletedRepositoryMetByARetryIsLeftAloneWithNoError) {
  make();
  MaintenanceOptions options;
  options.reach.reader.max_object_size = 1;  // every object past the bound: the build ends short
  auto failing = Maintenance::make(
      stores.api(0), [this] { return members(0); }, packs.at(0), files, world.io.get_executor(),
      dannan::status::ScopedLogger(dannan::status::null_sink(), "maint"), options);
  std::vector<std::pair<RepoId, Maintained>> ended;
  const auto asked = schedule(0, failing, ended);
  asked->after_push(a_repo());
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return ended.size() == 1; }));
  ASSERT_FALSE(ended[0].second.finished);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !waits.empty(); })) << "no retry was armed";
  ASSERT_EQ(waits.size(), 1u);
  ASSERT_EQ(asked->standing().retrying, 1u);

  ASSERT_TRUE(commit(0, {DeleteRepo{a_repo()}}).done());
  waits.front()();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !tests.empty(); })) << "the retry never came";
  ASSERT_EQ(tests.size(), 1u);
  EXPECT_TRUE(tests[0].finished) << tests[0].why;
  EXPECT_FALSE(tests[0].owed);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return asked->standing().retrying == 0; })) << "still tried again";
  EXPECT_TRUE(asked->standing().parked.empty());
  EXPECT_EQ(ended.size(), 1u) << "built after its deletion";
  EXPECT_EQ(waits.size(), 1u) << "another retry armed";
}

}  // namespace
}  // namespace ilmarinen::repo
