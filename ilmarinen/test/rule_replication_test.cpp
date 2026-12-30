//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The system's rules R1 and R4 (TODO/ACTIVE.md, item 4b), on five simulated
// nodes, more than the copies Dagda places, so a copy on every node is told
// from the copies placement chose, and a push driven through receive-pack as
// the client sends it:
//
//   R1: any node takes a push whatever the cluster's state, and what it
//       took is then copied: a push taken on a node cut off from the rest
//       reaches Dagda's copies once it hears them, a restart of that node
//       before then included, and a node away while it was taken is paid
//       its share once it returns, with no other push, every node then
//       answering the pushed ref without being asked to converge; once landed each
//       piece is on exactly Dagda's `replication` nodes, neither one nor
//       every node;
//   R4: losing the node that took an acknowledged push, for good, loses
//       nothing: every other node serves the push whole, and the lost node's
//       copies are made again on the rest within the stated bound.
//
// The disabled ones wait on Dagda's gaps G3 and G7 (a replicated write
// proven across more nodes than its copies, and repair while a node stays
// away), on Dagda 0.9.0's bounded offer, and on G9 (how a shard commit
// reaches the shard's holders).

#include <gtest/gtest.h>

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dagda/store/distributed_store.h"
#include "dagda/store/object_id.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/push.h"
#include "ilmarinen/repo/records.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/repo/snapshot.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::repo {
namespace {

using testing::call;

const auto sha1 = git::ObjectFormat::sha1;
const git::ObjectId null = git::ObjectId::null(sha1);

// Dagda's own figures, never Ilmarinen's: the copies an object is placed on,
// and how many of them its replicated level waits for.
const size_t replication = dagda::store::DistributedStoreOptions{}.replication;
const size_t write_copies = dagda::store::DistributedStoreOptions{}.write_copies;

// The stated bound, in the world's time, within which a lost node's copies
// are made again on the rest. Provisional: Ilmarinen's own figure until
// Dagda's rules document states one, which replaces it.
constexpr uint64_t restore_bound_ms = 60000;

RepoId a_repo() {
  RepoId repo;
  repo.bytes.fill(4);
  return repo;
}

class RuleReplicationTest : public testing::SimRepositories {
 protected:
  static constexpr size_t cluster = 5;
  // Not node 0, the one the rest bootstrap from.
  static constexpr size_t writer = 1;

  RuleReplicationTest() : SimRepositories(store_options(), cluster) {}

  void SetUp() override {
    ASSERT_GT(cluster, replication) << "the cluster must be larger than the copies, or a copy on every node passes";
    ASSERT_TRUE(commit(0, {CreateRepo{a_repo(), {sha1, "refs/heads/main"}}}).done());
    for (size_t i = 1; i < nodes.size(); ++i) converge(i, a_repo());
  }

  // The push's body: one command creating main at c3, then the pack.
  std::vector<uint8_t> body() const {
    std::string out = protocol::encode_data(null.hex() + " " + r.c3.hex() + " refs/heads/main" + std::string(1, '\0') + "report-status\n");
    out += protocol::encode_flush();
    std::vector<uint8_t> bytes(out.begin(), out.end());
    bytes.insert(bytes.end(), r.pack.begin(), r.pack.end());
    return bytes;
  }

  // The pack's pieces as Dagda names them: each piece_bytes of it, hashed.
  std::vector<dagda::store::ObjectId> pieces() const {
    std::vector<dagda::store::ObjectId> out;
    for (size_t at = 0; at < r.pack.size(); at += piece_bytes) {
      const auto size = std::min<size_t>(piece_bytes, r.pack.size() - at);
      out.push_back(dagda::store::object_id(std::span<const uint8_t>(r.pack.data() + at, size)));
    }
    return out;
  }

  // The pack's index as Dagda names it: made over the pieces as a push makes it.
  dagda::store::ObjectId index_id() const {
    git::PackScanner scanner(sha1, {});
    std::vector<git::PackEntry> entries;
    scanner.feed(r.pack, entries);
    scanner.finish();
    const auto resolved = git::resolve_deltas(sha1, entries, git::memory_reader(r.pack, sha1, 1 << 20), {}, {});
    git::PackBytes bytes{r.pack.size(), piece_bytes, {}};
    for (const auto& piece : pieces()) bytes.pieces.push_back(name_of(piece));
    return dagda::store::object_id(git::index_of(sha1, resolved, bytes));
  }

  // The push, fed to node `i` whole, and its answer; the world is stepped no
  // further than the answer.
  std::optional<Pushed> push(size_t i) {
    std::shared_ptr<Push> pushing;
    for (int attempt = 0; attempt < 50 && !pushing; ++attempt) {
      const auto got = call<PushStarted>(world, [&](auto executor, auto done) {
        Push::start(repositories.at(i), packs.at(i), blocking.get_executor(), a_repo(), spool, files, entropy, false, {}, deadline, executor, done);
      });
      if (got && got->push)
        pushing = got->push;
      else
        converge(i, a_repo());
    }
    if (!pushing) return std::nullopt;
    const auto fed = call<std::optional<std::string>>(world, [&](auto executor, auto done) { pushing->feed(body(), executor, done); });
    if (!fed || *fed) return std::nullopt;
    return call<Pushed>(world, [&](auto executor, auto done) { pushing->finish(deadline, executor, done); });
  }

  // The nodes up that hold `id`.
  std::vector<size_t> holders(const dagda::store::ObjectId& id) {
    std::vector<size_t> out;
    for (size_t i = 0; i < nodes.size(); ++i)
      if (nodes.up(i) && stores.up(i) && stores.api(i).objects().has(id)) out.push_back(i);
    return out;
  }

  // Steps the world until every piece has `count` holders up, or the bound
  // has passed in the world's time; what is short, empty once nothing is.
  std::string wait_for_copies(size_t count, uint64_t bound_ms) {
    std::string short_of;
    const auto look = [&] {
      short_of.clear();
      const auto all = pieces();
      for (size_t p = 0; p < all.size(); ++p)
        if (const auto held = holders(all[p]).size(); held != count) short_of += " piece " + std::to_string(p) + " on " + std::to_string(held) + ";";
      return short_of.empty();
    };
    const auto until = world.now_ms() + bound_ms;
    (void)dagda::test::run_paced(world, [&] { return look() || world.now_ms() >= until; }, std::chrono::minutes(10));
    (void)look();
    return short_of;
  }

  // Node `i` lost for good, with its store: what Ilmarinen held of it goes
  // first, so nothing reaches the store after it has closed.
  void lose(size_t i) {
    packs.at(i).reset();
    repositories.at(i).reset();
    nodes.stop(i);
  }

  // Whether node `i` serves main at c3 with every object of the push found.
  ::testing::AssertionResult serves_the_push(size_t i) {
    for (int attempt = 0; attempt < 100; ++attempt) {
      converge(i, a_repo());
      const auto got = call<SnapshotLoaded>(
          world, [&](auto executor, auto done) { load_snapshot(repositories.at(i), packs.at(i), a_repo(), true, deadline, executor, done); });
      if (got && got->snapshot && got->snapshot->resolve("refs/heads/main") == r.c3) {
        for (const auto& id : {r.c1, r.c2, r.c3, r.blob1, r.blob3})
          if (!got->snapshot->locator().find(id)) return ::testing::AssertionFailure() << "node " << i << " has main at c3 but not " << id.hex();
        return ::testing::AssertionSuccess();
      }
      dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
    }
    return ::testing::AssertionFailure() << "node " << i << " never served the push";
  }

  // Steps the world until every node holds the index, or the bound has
  // passed in the world's time; the nodes lacking it, empty once none does.
  std::string wait_for_index(uint64_t bound_ms) {
    const auto index = index_id();
    std::string lacking;
    const auto look = [&] {
      lacking.clear();
      for (size_t i = 0; i < nodes.size(); ++i)
        if (!stores.up(i) || !stores.api(i).control().has(index)) lacking += " node " + std::to_string(i) + ";";
      return lacking.empty();
    };
    const auto until = world.now_ms() + bound_ms;
    (void)dagda::test::run_paced(world, [&] { return look() || world.now_ms() >= until; }, std::chrono::minutes(10));
    (void)look();
    return lacking;
  }

  // Whether node `i`'s own head of the repository's shard has main at c3 now,
  // read once: the ref record only, apart from the pieces and the index (LDC,
  // 2026-12-29), and nothing here asks the node to converge. Read once, at
  // the bound, never repeated on the way to it: a read may itself start
  // Dagda's repair on demand and hide what the case is for (LDC, 2026-12-30).
  bool has_the_ref(size_t i) {
    const auto got = call<Found<RefSlot>>(
        world, [&](auto executor, auto done) { repositories.at(i)->ref(a_repo(), "refs/heads/main", std::nullopt, deadline, executor, done); });
    if (!got || !got->finished || !got->value) return false;
    const auto held = values(*got->value);
    return std::find(held.begin(), held.end(), RefValue(r.c3)) != held.end();
  }

  // What R1 owes, paid within the bound from now: every piece on Dagda's
  // copies, the index on every node (CONTROL goes everywhere), and every node
  // serving the push. `what` says after what. The ref commit's spreading is
  // its own case (LDC, 2026-12-30).
  void expect_paid(const std::string& what) {
    const auto short_of = wait_for_copies(replication, restore_bound_ms);
    EXPECT_TRUE(short_of.empty()) << "in " << restore_bound_ms << " ms of the world's time after " << what << ", not on " << replication << " of " << cluster
                                  << " nodes:" << short_of;
    const auto lacking = wait_for_index(restore_bound_ms);
    EXPECT_TRUE(lacking.empty()) << "in " << restore_bound_ms << " ms after " << what << ", the index is not on" << lacking;
    for (size_t i = 0; i < nodes.size(); ++i) EXPECT_TRUE(serves_the_push(i));
  }

  testing::StoredRepository r;
};

// R1: a node cut off from every other takes a push and acknowledges it
// (Tom, 2026-12-02 and 2026-12-29: a node accepts pushes whatever the
// cluster's state); once it hears them again, what it owes is paid: within
// the bound every piece is on Dagda's copies, the index on every node (CONTROL
// goes everywhere), and every node serves the push.
// Disabled until Dagda 0.9.0, a gap in the rules gate: on 0.8.6
// Control::offer asks each peer in turn, a 30 s probe and then 300 s of puts,
// with no caller deadline, so a node cut off from four answers the push past
// its deadline (red at acceptance, 1366 s, 12-29; Dagda's reading confirms
// it). 0.9.0's offer(ids, deadline) asks every peer at once within the
// deadline and names those it owes; at that pin the push passes what is left
// of its own, less a margin to answer, and this case is enabled.
TEST_F(RuleReplicationTest, DISABLED_APushTakenOnANodeCutOffIsCopiedOnceItHearsTheRest) {
  for (size_t i = 0; i < nodes.size(); ++i)
    if (i != writer) nodes.network().block(writer, i);
  const auto pushed = push(writer);
  ASSERT_TRUE(pushed && pushed->finished && pushed->committed && pushed->committed->done()) << (pushed ? pushed->why : "never answered");
  nodes.network().heal();
  expect_paid("the split healed");
}

// R1, the same with the node that took the push restarted before the heal,
// its disk kept (LDC, 2026-12-29): what it owes survives the restart.
// Disabled until Dagda 0.9.0's bounded offer, as the case above.
TEST_F(RuleReplicationTest, DISABLED_APushTakenOnANodeCutOffAndRestartedBeforeTheHealIsCopiedOnceItHearsTheRest) {
  for (size_t i = 0; i < nodes.size(); ++i)
    if (i != writer) nodes.network().block(writer, i);
  const auto pushed = push(writer);
  ASSERT_TRUE(pushed && pushed->finished && pushed->committed && pushed->committed->done()) << (pushed ? pushed->why : "never answered");
  packs.at(writer).reset();
  repositories.at(writer).reset();
  nodes.stop(writer);
  nodes.start(writer, false);
  nodes.network().heal();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return stores.up(writer) && testing::everyone_knows_everyone(nodes); }));
  open_on(writer);
  expect_paid("the writer's restart and the heal");
}

// R1, the forge's own case (LDC, 2026-12-29): a node is away while a push
// is taken and its index offered; it returns, and within the bound what
// was owed to it is paid with no other push.
TEST_F(RuleReplicationTest, WhatANodeAwayDuringAPushMissedIsPaidOnceItReturns) {
  constexpr size_t away = 3;
  packs.at(away).reset();
  repositories.at(away).reset();
  nodes.stop(away);
  const auto pushed = push(writer);
  ASSERT_TRUE(pushed && pushed->finished && pushed->committed && pushed->committed->done()) << (pushed ? pushed->why : "never answered");
  nodes.start(away, false);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return stores.up(away) && testing::everyone_knows_everyone(nodes); }));
  open_on(away);
  expect_paid("node " + std::to_string(away) + " returned");
}

// R1, the ref half of the case above (LDC, 2026-12-30): with a node away
// during the push and returned, every node answers main at c3 when asked,
// within the bound, and nothing asks any node to converge. The shard spaces
// are every-node (design 4.2), so every node is a holder of the commit. The
// world runs the whole bound with nothing read, then each node is read once,
// as Dagda's own G9 case does. The bound is the rules gate's stated one,
// restore_bound_ms.
// Disabled, a gap in the rules gate: a shard commit reaches the shard's
// holders only by converge; asked of Dagda, G9 (0.9.0): a failed head offer
// is dropped, owed by nobody, and an accepted one does not refresh the
// current view a read with no `at` is answered from. Red 12-30: in 60 s of
// the world's time no node but the writer held it, the three never away
// included.
TEST_F(RuleReplicationTest, DISABLED_EveryNodeAnswersTheRefOfAPushMadeWhileOneWasAway) {
  constexpr size_t away = 3;
  packs.at(away).reset();
  repositories.at(away).reset();
  nodes.stop(away);
  const auto pushed = push(writer);
  ASSERT_TRUE(pushed && pushed->finished && pushed->committed && pushed->committed->done()) << (pushed ? pushed->why : "never answered");
  nodes.start(away, false);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return stores.up(away) && testing::everyone_knows_everyone(nodes); }));
  open_on(away);
  (void)dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(restore_bound_ms));
  // Dagda's own word on the offer, for G9: the nodes' log keeps every level, debug included. A
  // zero means something only beside a count that shows debug reaching the log at all: every
  // debug record, and those of Dagda's heads, whose messages alone begin "metadata ".
  const auto debug = nodes.log->lines(dannan::status::LogLevel::debug);
  const auto heads_debug = std::count_if(debug.begin(), debug.end(), [](const std::string& line) { return line.starts_with("metadata "); });
  const auto deferred = nodes.log->count(dannan::status::LogLevel::debug, "metadata head offer deferred");
  for (size_t i = 0; i < nodes.size(); ++i)
    EXPECT_TRUE(has_the_ref(i)) << "node " << i << " did not answer main at c3 " << restore_bound_ms << " ms of the world's time after node " << away
                                << " returned; head offers deferred in the nodes' log: " << deferred << " (debug records " << debug.size()
                                << ", of them Dagda's heads " << heads_debug << ")";
}

// R1: once landed, each piece is on exactly Dagda's copies: not one node,
// and not every node.
TEST_F(RuleReplicationTest, DISABLED_APushLandsOnDagdasCopiesNotOnEveryNode) {
  const auto pushed = push(writer);
  ASSERT_TRUE(pushed && pushed->committed && pushed->committed->done()) << (pushed ? pushed->why : "never answered");
  const auto short_of = wait_for_copies(replication, restore_bound_ms);
  EXPECT_TRUE(short_of.empty()) << "not on " << replication << " of " << cluster << " nodes:" << short_of;
}

// R4: the node that took the push is lost the moment it answers; every other
// node serves the push whole.
TEST_F(RuleReplicationTest, DISABLED_AnAcknowledgedPushSurvivesLosingTheNodeThatTookIt) {
  const auto pushed = push(writer);
  ASSERT_TRUE(pushed && pushed->committed && pushed->committed->done()) << (pushed ? pushed->why : "never answered");
  lose(writer);
  for (size_t i = 0; i < nodes.size(); ++i) {
    if (i != writer) {
      EXPECT_TRUE(serves_the_push(i));
    }
  }
}

// R4: a node holding copies is lost for good; within the stated bound its
// copies are made again on the rest, and every node left serves the push.
TEST_F(RuleReplicationTest, DISABLED_ALostNodesCopiesAreMadeAgainOnTheRestWithinTheBound) {
  const auto pushed = push(writer);
  ASSERT_TRUE(pushed && pushed->committed && pushed->committed->done()) << (pushed ? pushed->why : "never answered");
  ASSERT_EQ(wait_for_copies(replication, restore_bound_ms), "");
  // A holder of the first piece other than node 0.
  const auto held = holders(pieces().front());
  const auto lost = std::find_if(held.begin(), held.end(), [](size_t i) { return i != 0; });
  ASSERT_NE(lost, held.end());
  const size_t gone = *lost;
  lose(gone);
  const auto short_of = wait_for_copies(replication, restore_bound_ms);
  EXPECT_TRUE(short_of.empty()) << "node " << gone << " lost; in " << restore_bound_ms << " ms of the world's time the pieces were not back on " << replication
                                << " nodes:" << short_of;
  for (size_t i = 0; i < nodes.size(); ++i) {
    if (i != gone) {
      EXPECT_TRUE(serves_the_push(i));
    }
  }
}

}  // namespace
}  // namespace ilmarinen::repo
