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
// the packs and builds nothing; a pack pushed after is covered by the next
// build. While another node holds the repository's lease, the work is left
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
// Neither index is named before a majority of the agreed roster holds it: a
// build on a node cut off from the others ends short, naming nothing, and the
// next build after the heal names both. A build that cannot read its packs has
// written no index, and one whose multi-pack index is too large for another
// node says so before it reads them. A multi-pack index that cannot be used
// (no index, a pack's index, one no node holds, one not read in time) is
// skipped as a reachability index is: every node still loads the repository
// from its packs' own indexes. The next build makes both again, unless the
// store says only that the index is out of reach, when it may still stand: then
// none is made, and it is used once it can be read. A push's
// index needs only the node that took it: a push on a cut-off node is
// accepted, and the others hold its index once they are back in touch. Their
// return is what brings it, not a timer: with the store's own retries put out
// of reach the copies still land; and without waiting out a call, whether or
// not one of the checks made for them is ever answered.
//
// A pack whose own index is not found, or gone with every copy, is lost: the
// repository still loads, serves its other packs and names the lost one, and a
// multi-pack index that names it is not used, since it may place in the lost
// pack an object a present one holds too. An index only out of reach fails the
// load, as it may still stand. Maintenance keeps a lost pack's record, so the
// pack is used again once its index is read; a build that needs its objects
// ends short, naming it.
//
// The lease is asked of a port (repo/work_leases.h), scripted here where its
// answer is the case: a claim decided on a stale record is asked again, at
// most `rounds` times and never by a timer (discipline 2); one that could not
// be taken ends the run short, not as left to a holder; a lease that ended
// before the commit names nothing; one that stands is given up once.

#include <gtest/gtest.h>

#include <atomic>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dagda/store/messages.h"
#include "dannan/contract/time_source.h"
#include "dannan/status/log.h"
#include "ilmarinen/repo/maintenance.h"
#include "ilmarinen/repo/reach_index.h"
#include "ilmarinen/repo/reach_view.h"
#include "ilmarinen/repo/snapshot.h"
#include "ilmarinen/repo/work_leases.h"
#include "ilmarinen/test/fixtures/scripted_work_leases.h"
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
          std::make_shared<DagdaWorkLeases>(stores.api(i), maintenance_scope), [this, i] { return members(i); }, packs.at(i), files, world.io.get_executor(),
          dannan::status::ScopedLogger(std::make_shared<dannan::status::NullSink>(), "maint")));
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
  git::ObjectId push_c4(size_t i) {
    const auto content = testing::StoredRepository::commit(r.t3, r.c3, 1700000600);
    const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(content.data()), content.size());
    std::vector<uint8_t> pack;
    git::PackWriter writer(sha1, 1, [&](std::span<const uint8_t> b) { pack.insert(pack.end(), b.begin(), b.end()); });
    writer.add_object(git::ObjectType::commit, bytes);
    writer.finish();
    const auto c4 = git::object_id(sha1, git::ObjectType::commit, bytes);
    const auto added = store_pack(i, a_repo(), pack);
    EXPECT_TRUE(added);
    if (!added) return c4;
    const auto pushed = commit(i, {*added, UpdateRef{a_repo(), "refs/heads/main", r.c3, c4}}, true);
    EXPECT_TRUE(pushed.done()) << pushed.why;
    return c4;
  }

  // A pack of `objects` alone on node 0, no ref moved.
  PackId push_loose(const std::vector<std::pair<git::ObjectType, std::string>>& objects) {
    std::vector<uint8_t> pack;
    git::PackWriter writer(sha1, static_cast<uint32_t>(objects.size()), [&](std::span<const uint8_t> b) { pack.insert(pack.end(), b.begin(), b.end()); });
    for (const auto& [type, content] : objects) writer.add_object(type, bytes_of(content));
    writer.finish();
    const auto added = store_pack(0, a_repo(), pack);
    EXPECT_TRUE(added);
    if (!added) return {};
    const auto pushed = commit(0, {*added});
    EXPECT_TRUE(pushed.done()) << pushed.why;
    return added->pack;
  }
  static std::span<const uint8_t> bytes_of(const std::string& content) { return {reinterpret_cast<const uint8_t*>(content.data()), content.size()}; }

  // One run on node 0 under the leases a test scripts.
  std::optional<Maintained> maintain_under(std::shared_ptr<WorkLeases> leases, const MaintenanceOptions& options = {}) {
    const auto scripted = Maintenance::make(
        std::move(leases), [this] { return members(0); }, packs.at(0), files, world.io.get_executor(),
        dannan::status::ScopedLogger(std::make_shared<dannan::status::NullSink>(), "maint"), options);
    return call<Maintained>(world, [&](auto executor, auto done) { scripted->maintain(repositories.at(0), a_repo(), executor, done); });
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
    stepped.packs = std::make_shared<PackStore>(std::make_shared<DagdaPackObjects>(stores.api(0)), std::make_shared<DagdaControlReads>(stores.api(0)),
                                                nodes.node(0).memory(), time, stepped.jobs.get_executor(), options);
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
    const auto kept = std::make_shared<Stepped>();
    auto& stepped = *kept;
    open(stepped);
    MaintenanceOptions options;
    options.lease = std::chrono::seconds(5);
    auto alone = Maintenance::make(
        std::make_shared<DagdaWorkLeases>(stores.api(0), maintenance_scope), [this] { return members(0); }, stepped.packs, files, world.io.get_executor(),
        dannan::status::ScopedLogger(std::make_shared<dannan::status::NullSink>(), "maint"), options);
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

  testing::StoredRepository r;
  std::vector<std::shared_ptr<Maintenance>> maintenance;
};

TEST_F(MaintenanceTest, AMultiPackIndexOneNodeHoldsIsNotNamed) {
  make();
  // The first job reads the pack's own index, the lease already held; the pack
  // is read from this node's own store, and the write that follows meets no peer.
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

// Control objects nothing names stay until collection, so a build that cannot
// read its packs must not have written one.
TEST_F(MaintenanceTest, ABuildThatCannotReadItsPacksWritesNoIndex) {
  make();
  const auto snapshot = loaded(1);
  ASSERT_TRUE(snapshot);
  const auto midx = dagda::store::object_id(git::multi_pack_index_of(sha1, snapshot->packs));
  const auto pieces = snapshot->packs.front().index->pack_bytes().pieces;
  ASSERT_FALSE(pieces.empty());
  for (const auto& piece : pieces) pack_objects.at(1)->answer(object_of(piece), ObjectAnswer::unreachable);

  const auto short_run = maintain(1);
  ASSERT_TRUE(short_run) << "never answered";
  EXPECT_FALSE(short_run->finished);
  EXPECT_NE(short_run->why.find("the reachability index could not be built"), std::string::npos) << short_run->why;
  for (size_t i = 0; i < nodes.size(); ++i) EXPECT_FALSE(stores.api(i).control().has(midx)) << "node " << i << " holds an index nothing names";

  for (const auto& piece : pieces) pack_objects.at(1)->forget(object_of(piece));
  const auto ran = maintain(1);
  ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
  EXPECT_EQ(ran->built, 1u);
  EXPECT_TRUE(stores.api(1).control().has(midx));
}

// An index no other node would take is refused before the packs are read, which
// here they could not be.
TEST_F(MaintenanceTest, AMultiPackIndexTooLargeIsRefusedBeforeThePacksAreRead) {
  make();
  const auto snapshot = loaded(1);
  ASSERT_TRUE(snapshot);
  const auto bytes = git::multi_pack_index_of(sha1, snapshot->packs);
  for (const auto& piece : snapshot->packs.front().index->pack_bytes().pieces) pack_objects.at(1)->answer(object_of(piece), ObjectAnswer::unreachable);
  PackStoreOptions options;
  options.piece_bytes = piece_bytes;
  options.max_index_bytes = bytes.size() - 1;
  const auto small = std::make_shared<PackStore>(pack_objects.at(1), control_reads.at(1), nodes.node(1).memory(), time, blocking.get_executor(), options);
  const auto limited = Maintenance::make(
      std::make_shared<DagdaWorkLeases>(stores.api(1), maintenance_scope), [this] { return members(1); }, small, files, world.io.get_executor(),
      dannan::status::ScopedLogger(std::make_shared<dannan::status::NullSink>(), "maint"));
  const auto ran = call<Maintained>(world, [&](auto executor, auto done) { limited->maintain(repositories.at(1), a_repo(), executor, done); });
  ASSERT_TRUE(ran) << "never answered";
  EXPECT_FALSE(ran->finished);
  EXPECT_NE(ran->why.find("the multi-pack index could not be written"), std::string::npos) << ran->why;
  EXPECT_NE(ran->why.find("another node takes in one object"), std::string::npos) << ran->why;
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
  const auto lost = dagda::store::object_id(std::vector<uint8_t>{'l', 'o', 's', 't'});
  // Dagda's own read says only that no node it reached has it.
  for (const auto& reads : control_reads) reads->answer(lost, ObjectAnswer::not_found);
  expect_skipped(lost);
}

// A multi-pack index on a node out of reach still stands: the repository is
// served without it, none is made over it, and once its holder is heard it is
// used as it was, nothing built.
TEST_F(MaintenanceTest, AMultiPackIndexOutOfReachIsNotMadeAgain) {
  make();
  ASSERT_EQ(maintain(0)->built, 1u);
  converge(1, a_repo());
  const auto named =
      call<Found<MidxSlot>>(world, [&](auto executor, auto done) { repositories.at(1)->multi_pack_index(a_repo(), std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(named && named->finished && named->value);
  const PackId multi = values(*named->value).front();
  control_reads.at(1)->answer(multi, ObjectAnswer::unreachable);

  const auto without = loaded(1);
  ASSERT_TRUE(without) << "the repository was not served";
  EXPECT_EQ(without->packs.size(), 1u);
  EXPECT_TRUE(without->multis.empty());
  EXPECT_NE(without->multis_unread.find("not found on any node this one can reach"), std::string::npos) << without->multis_unread;
  const auto ran = maintain(1);
  ASSERT_TRUE(ran) << "never answered";
  EXPECT_FALSE(ran->finished) << "work still owed was called done";
  EXPECT_EQ(ran->built, 0u);
  EXPECT_NE(ran->why.find("may still stand"), std::string::npos) << ran->why;

  control_reads.at(1)->forget(multi);
  const auto again = maintain(1);
  ASSERT_TRUE(again && again->finished) << (again ? again->why : "never answered");
  EXPECT_EQ(again->built, 0u) << "it was built again though it stood";
  const auto with = loaded(1);
  ASSERT_TRUE(with);
  EXPECT_EQ(with->multis.size(), 1u);
  EXPECT_TRUE(with->multis_unread.empty()) << with->multis_unread;
}

TEST_F(MaintenanceTest, AMultiPackIndexWhoseEveryCopyIsLostIsMadeAgain) {
  make();
  ASSERT_EQ(maintain(0)->built, 1u);
  const auto lost = dagda::store::object_id(std::vector<uint8_t>{'l', 'o', 's', 't'});
  for (const auto& reads : control_reads) reads->answer(lost, ObjectAnswer::gone);
  expect_skipped(lost);
}

// The older pack lost to node 1, both ways a store can say so: the newer is
// served, the lost one named, and the multi-pack index over both not used.
TEST_F(MaintenanceTest, ALostPackIsLeftOutAndNamedAndTheOthersAreServed) {
  make();
  const auto c4 = push_c4(0);
  ASSERT_EQ(maintain(0)->built, 1u);
  const auto whole = loaded(0);
  ASSERT_TRUE(whole);
  ASSERT_EQ(whole->packs.size(), 2u);
  const auto newer = whole->packs.front().name;
  const auto lost = object_of(whole->packs.back().name);
  for (const auto answer : {ObjectAnswer::gone, ObjectAnswer::not_found}) {
    SCOPED_TRACE(answer == ObjectAnswer::gone ? "gone" : "not found");
    control_reads.at(1)->answer(lost, answer);
    const auto left = loaded(1);
    ASSERT_TRUE(left) << "the repository was not served";
    ASSERT_EQ(left->packs.size(), 1u);
    EXPECT_EQ(left->packs.front().name, newer);
    ASSERT_EQ(left->lost.size(), 1u);
    EXPECT_EQ(left->lost.front().id, lost);
    EXPECT_FALSE(left->lost.front().why.empty());
    EXPECT_EQ(left->lost_text(), "the repository has lost pack " + dagda::store::to_string(lost));
    EXPECT_TRUE(left->multis.empty()) << "a multi-pack index that names the lost pack was used";
    EXPECT_FALSE(left->reach);
    EXPECT_EQ(left->resolve("refs/heads/main"), c4);
    EXPECT_TRUE(left->locator().find(c4));
    EXPECT_FALSE(left->locator().find(r.c3)) << "an object of the lost pack was placed";
  }
}

TEST_F(MaintenanceTest, APackOnlyOutOfReachStillFailsTheLoad) {
  make();
  push_c4(0);
  const auto whole = loaded(0);
  ASSERT_TRUE(whole);
  ASSERT_EQ(whole->packs.size(), 2u);
  const auto away = object_of(whole->packs.back().name);
  control_reads.at(1)->answer(away, ObjectAnswer::unreachable);
  converge(1, a_repo());
  const auto got =
      call<SnapshotLoaded>(world, [&](auto executor, auto done) { load_snapshot(repositories.at(1), packs.at(1), a_repo(), true, deadline, executor, done); });
  ASSERT_TRUE(got) << "never answered";
  EXPECT_FALSE(got->finished) << "a pack that may still stand was left out";
  EXPECT_NE(got->why.find(dagda::store::to_string(away)), std::string::npos) << got->why;
}

// c4 is in two packs and the multi-pack index names it in one: with that one
// lost, it is found in the other.
TEST_F(MaintenanceTest, AnObjectALostPackSharesIsFoundInThePackPresent) {
  make();
  const auto c4 = push_c4(0);
  push_loose({{git::ObjectType::commit, testing::StoredRepository::commit(r.t3, r.c3, 1700000600)}, {git::ObjectType::blob, "beside c4"}});
  ASSERT_EQ(maintain(0)->built, 1u);
  const auto whole = loaded(0);
  ASSERT_TRUE(whole);
  ASSERT_EQ(whole->packs.size(), 3u);
  ASSERT_EQ(whole->multis.size(), 1u);
  const auto named = whole->locator().find(c4);
  ASSERT_TRUE(named);
  control_reads.at(1)->answer(object_of(named->pack), ObjectAnswer::gone);

  const auto left = loaded(1);
  ASSERT_TRUE(left) << "the repository was not served";
  EXPECT_EQ(left->packs.size(), 2u);
  const auto found = left->locator().find(c4);
  ASSERT_TRUE(found) << "an object a present pack holds was not found";
  EXPECT_FALSE(found->pack == named->pack);
  EXPECT_TRUE(left->locator().find(r.c3));
}

TEST_F(MaintenanceTest, ALostPacksRecordIsKeptAndItIsUsedOnceItIsRead) {
  make();
  const std::string beside = "in no commit";
  const auto lost = push_loose({{git::ObjectType::blob, beside}});
  control_reads.at(1)->answer(lost, ObjectAnswer::gone);
  converge(1, a_repo());
  const auto ran = maintain(1);
  ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
  EXPECT_EQ(ran->built, 1u) << "the packs left were not covered";
  const auto without = loaded(1);
  ASSERT_TRUE(without);
  EXPECT_EQ(without->packs.size(), 1u);
  EXPECT_EQ(without->multis.size(), 1u) << "the index over the packs left is not used";
  ASSERT_EQ(without->lost.size(), 1u) << "the lost pack's record was withdrawn";
  EXPECT_EQ(without->lost.front().id, lost);

  control_reads.at(1)->forget(lost);
  const auto with = loaded(1);
  ASSERT_TRUE(with);
  EXPECT_EQ(with->packs.size(), 2u);
  EXPECT_TRUE(with->lost.empty());
  EXPECT_TRUE(with->lost_text().empty()) << with->lost_text();
  EXPECT_TRUE(with->locator().find(git::object_id(sha1, git::ObjectType::blob, bytes_of(beside))));
}

TEST_F(MaintenanceTest, ABuildThatNeedsALostPackEndsShortNamingIt) {
  make();
  push_c4(0);
  const auto whole = loaded(0);
  ASSERT_TRUE(whole);
  ASSERT_EQ(whole->packs.size(), 2u);
  const auto lost = object_of(whole->packs.back().name);
  control_reads.at(1)->answer(lost, ObjectAnswer::gone);
  converge(1, a_repo());
  const auto ran = maintain(1);
  ASSERT_TRUE(ran) << "never answered";
  EXPECT_FALSE(ran->finished) << "work still owed was called done";
  EXPECT_EQ(ran->built, 0u);
  EXPECT_NE(ran->why.find("the repository has lost pack " + dagda::store::to_string(lost)), std::string::npos) << ran->why;
  const auto after = loaded(1);
  ASSERT_TRUE(after);
  EXPECT_EQ(after->lost.size(), 1u) << "the lost pack's record was withdrawn";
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
  const auto kept = std::make_shared<Stepped>();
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
  HoldingTransport(std::shared_ptr<dannan::net::Transport> inner, std::shared_ptr<Hold> hold, const dannan::contract::TimeSource* time)
      : _inner(std::move(inner)), _hold(std::move(hold)), _time(time) {}
  void listen() override { _inner->listen(); }
  void start() override { _inner->start(); }
  uint16_t bound_port() const override { return _inner->bound_port(); }
  void stop_serving() override { _inner->stop_serving(); }
  void stop_calling() override { _inner->stop_calling(); }
  std::shared_ptr<dannan::net::CallHandle> call(const dannan::membership::NodeRecord& peer, dannan::net::MessageType type, dannan::net::Bytes payload,
                                                dannan::sched::FrameType frame, boost::asio::any_io_executor executor, dannan::net::Client::Done done,
                                                dannan::net::CallWatch watch = {}) override {
    if (_hold->takes(type)) return std::make_shared<dannan::net::CallHandle>(_time);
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
  const dannan::contract::TimeSource* const _time;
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
                        [this, hold](size_t i, dannan::NodeConfig& config) {
                          // Every membership pass is over before the others are back, so both returns are told.
                          config.exchange_budget = std::chrono::milliseconds(100);
                          if (i != 0) return;
                          config.transport = [hold, time = nodes.network().time(),
                                              transport = config.transport](dannan::net::TransportHooks hooks) -> std::shared_ptr<dannan::net::Transport> {
                            return std::make_shared<HoldingTransport>(transport(std::move(hooks)), hold, time);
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
  const auto ran = maintain(1);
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

TEST_F(MaintenanceTest, ALeaseThatStandsIsAskedForByTheRepositorysNameAndGivenUpOnce) {
  make();
  const auto leases = std::make_shared<ilmarinen::testing::ScriptedWorkLeases>();
  const auto ran = maintain_under(leases);
  ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
  EXPECT_EQ(ran->built, 1u);
  EXPECT_EQ(leases->asked, std::vector<std::string>{maintenance_lease(a_repo())});
  EXPECT_EQ(*leases->given_up, 1u);
}

TEST_F(MaintenanceTest, ALeaseThatEndedBeforeTheCommitNamesNothing) {
  make();
  const auto leases = std::make_shared<ilmarinen::testing::ScriptedWorkLeases>();
  leases->answer({{.stands_for = 0}});
  const auto ran = maintain_under(leases);
  ASSERT_TRUE(ran) << "never answered";
  EXPECT_FALSE(ran->finished);
  EXPECT_EQ(ran->built, 0u);
  EXPECT_NE(ran->why.find("no longer stands: its term ended"), std::string::npos) << ran->why;
  EXPECT_EQ(*leases->given_up, 0u) << "a lease already lost was given up";
  const auto snapshot = loaded(0);
  ASSERT_TRUE(snapshot);
  EXPECT_TRUE(snapshot->multis.empty());
  EXPECT_FALSE(reach_of(0));
}

TEST_F(MaintenanceTest, AClaimDecidedOnAStaleRecordIsAskedAgain) {
  make();
  using Outcome = LeaseTaken::Outcome;
  const auto leases = std::make_shared<ilmarinen::testing::ScriptedWorkLeases>();
  leases->answer({{.outcome = Outcome::ask_again}, {.outcome = Outcome::held}});
  const auto ran = maintain_under(leases);
  ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
  EXPECT_EQ(ran->built, 1u);
  EXPECT_EQ(leases->asked.size(), 2u);
}

TEST_F(MaintenanceTest, AClaimAlwaysDecidedOnAStaleRecordEndsShortAfterItsRounds) {
  make();
  const auto leases = std::make_shared<ilmarinen::testing::ScriptedWorkLeases>();
  leases->answer({{.outcome = LeaseTaken::Outcome::ask_again}});
  MaintenanceOptions options;
  options.rounds = 3;
  const auto ran = maintain_under(leases, options);
  ASSERT_TRUE(ran) << "never answered";
  EXPECT_FALSE(ran->finished);
  EXPECT_FALSE(ran->held_elsewhere);
  EXPECT_EQ(leases->asked.size(), 3u);
}

TEST_F(MaintenanceTest, ALeaseThatCannotBeTakenIsNotWorkLeftToAHolder) {
  make();
  const auto leases = std::make_shared<ilmarinen::testing::ScriptedWorkLeases>();
  leases->answer({{.outcome = LeaseTaken::Outcome::unavailable, .why = "too few members answered"}});
  const auto ran = maintain_under(leases);
  ASSERT_TRUE(ran) << "never answered";
  EXPECT_FALSE(ran->finished) << "work still owed was called done";
  EXPECT_FALSE(ran->held_elsewhere);
  EXPECT_NE(ran->why.find("too few members answered"), std::string::npos) << ran->why;
  EXPECT_EQ(leases->asked.size(), 1u);
}

TEST_F(MaintenanceTest, MaintenanceWithNoLeasesIsRefusedAtStart) { EXPECT_THROW(maintain_under(nullptr), std::invalid_argument); }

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
  auto bounded = Maintenance::make(
      std::make_shared<DagdaWorkLeases>(stores.api(0), maintenance_scope), [this] { return members(0); }, packs.at(0), files, world.io.get_executor(),
      dannan::status::ScopedLogger(std::make_shared<dannan::status::NullSink>(), "maint"), options);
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
  auto failing = Maintenance::make(
      std::make_shared<DagdaWorkLeases>(stores.api(0), maintenance_scope), [this] { return members(0); }, packs.at(0), files, world.io.get_executor(),
      dannan::status::ScopedLogger(std::make_shared<dannan::status::NullSink>(), "maint"), options);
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
