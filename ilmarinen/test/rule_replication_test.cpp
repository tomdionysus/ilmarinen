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
//   R1: a push is acknowledged only once each of its pieces is on Dagda's
//       write_copies of nodes (its replicated level) and its index on
//       Dagda's metadata_write_copies, and once landed each is
//       on exactly Dagda's `replication` nodes, neither one nor every node;
//   R4: losing the node that took an acknowledged push, for good, loses
//       nothing: every other node serves the push whole, and the lost node's
//       copies are made again on the rest within the stated bound.
//
// These wait on Dagda's gaps G3 and G7 (a replicated write proven across more
// nodes than its copies, and repair while a node stays away), and R1 on
// Ilmarinen's own push level: the pieces are written `persisted`
// (repo/pack_store.cpp, write_pieces) and the index needs one holder
// (repo/pack_store.h, index_holders): one node's disk at the answer.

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
const size_t metadata_write_copies = dagda::store::DistributedStoreOptions{}.metadata_write_copies;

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

  testing::StoredRepository r;
};

// R1: at the answer, each piece is on Dagda's replicated level already, and
// the index on Dagda's CONTROL write copies.
TEST_F(RuleReplicationTest, APushIsOnDagdasWriteCopiesWhenItIsAcknowledged) {
  const auto pushed = push(writer);
  ASSERT_TRUE(pushed && pushed->finished && pushed->committed && pushed->committed->done()) << (pushed ? pushed->why : "never answered");
  const auto all = pieces();
  for (size_t p = 0; p < all.size(); ++p)
    EXPECT_GE(holders(all[p]).size(), write_copies) << "piece " << p << " of " << all.size()
                                                    << " was acknowledged on fewer nodes than Dagda's replicated level";
  // The index names the pieces: a node that serves the push reads it first.
  const auto index = index_id();
  size_t indexed = 0;
  for (size_t i = 0; i < nodes.size(); ++i)
    if (nodes.up(i) && stores.up(i) && stores.api(i).control().has(index)) ++indexed;
  EXPECT_GE(indexed, metadata_write_copies) << "the index was acknowledged on fewer nodes than Dagda's CONTROL write copies";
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
  for (size_t i = 0; i < nodes.size(); ++i)
    if (i != writer) EXPECT_TRUE(serves_the_push(i));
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
  for (size_t i = 0; i < nodes.size(); ++i)
    if (i != gone) EXPECT_TRUE(serves_the_push(i));
}

}  // namespace
}  // namespace ilmarinen::repo
