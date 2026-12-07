//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The walk's commits (repo/walk.h; design, section 4.5, "The reachability
// index"): "A shallow fetch, or a filter other than blob:none, walks, and
// the commit-graph answers its commits without reading them." A walk given
// the reachability index lists exactly what it lists without one, reading
// no commit the index holds; a commit the index lacks (pushed since its
// build) is read as before. And Lir's order (2026-12-03), "a walk that
// still comes near the idle limit is a bug to fix": commits read are read a
// generation at a time, the parents of every commit queued asked together,
// not one commit per round trip.

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "ilmarinen/repo/reach_builder.h"
#include "ilmarinen/repo/reach_view.h"
#include "ilmarinen/repo/walk.h"
#include "ilmarinen/test/fixtures/reach_history.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectFormat;
using git::ObjectId;
using git::ObjectType;
using testing::History;
using testing::midx_name;
using testing::Store;

// The index over everything `store` holds now, from `tips`, bound to its
// multi-pack index.
std::shared_ptr<const ReachView> graph_of(Store& store, const std::vector<ObjectId>& tips) {
  auto midx = std::make_shared<const git::PackIndex>(store.midx());
  ReachBuilder builder(midx.get(), midx_name, tips);
  store.run(builder);
  EXPECT_TRUE(builder.finished());
  return std::make_shared<const ReachView>(builder.index(), midx, midx_name);
}

size_t commits_read(const Store& store) {
  size_t count = 0;
  for (const auto& [id, n] : store.reads)
    if (store.type(id) == ObjectType::commit) count += static_cast<size_t>(n);
  return count;
}

struct Walked {
  std::vector<Listed> listed;
  std::vector<ObjectId> common, shallow, unshallow;
  size_t commits_read = 0;
};

Walked walk(Store& store, std::shared_ptr<const ReachView> graph, std::vector<ObjectId> wants, std::vector<ObjectId> haves,
            std::vector<protocol::Filter> filter = {}, Deepen deepen = {}) {
  store.reads.clear();
  Walk w(ObjectFormat::sha1, std::move(wants), std::move(haves), std::move(filter), {}, std::move(deepen), std::move(graph));
  store.run(w);
  EXPECT_TRUE(w.finished());
  return {w.listed(), w.common(), w.shallow(), w.unshallow(), commits_read(store)};
}

void expect_same(const Walked& with, const Walked& without) {
  EXPECT_EQ(with.listed, without.listed);
  EXPECT_EQ(with.common, without.common);
  EXPECT_EQ(with.shallow, without.shallow);
  EXPECT_EQ(with.unshallow, without.unshallow);
}

TEST(WalkGraph, AWalkGivenTheIndexListsTheSameAndReadsNoCommit) {
  History h;
  const auto graph = graph_of(h.store, h.tips);
  const auto without = walk(h.store, nullptr, {h.line.back()}, {});
  const auto with = walk(h.store, graph, {h.line.back()}, {});
  expect_same(with, without);
  EXPECT_GT(without.commits_read, 250u);
  EXPECT_EQ(with.commits_read, 0u);
}

TEST(WalkGraph, HavesAndAFilterWalkTheSameOverTheIndex) {
  History h;
  const auto graph = graph_of(h.store, h.tips);
  const std::vector<protocol::Filter> filter{{protocol::Filter::Kind::tree_depth, 1}};
  const auto without = walk(h.store, nullptr, {h.line.back(), h.tag_commit}, {h.line[180], h.line[60]}, filter);
  const auto with = walk(h.store, graph, {h.line.back(), h.tag_commit}, {h.line[180], h.line[60]}, filter);
  expect_same(with, without);
  EXPECT_EQ(with.commits_read, 0u);
}

TEST(WalkGraph, AShallowFetchSettlesTheSameOverTheIndex) {
  History h;
  const auto graph = graph_of(h.store, h.tips);
  Deepen by_depth;
  by_depth.depth = 10;
  expect_same(walk(h.store, graph, {h.line.back()}, {}, {}, by_depth), walk(h.store, nullptr, {h.line.back()}, {}, {}, by_depth));
  Deepen by_not;
  by_not.not_tips = {h.line[110]};
  const auto without = walk(h.store, nullptr, {h.line.back()}, {}, {}, by_not);
  const auto with = walk(h.store, graph, {h.line.back()}, {}, {}, by_not);
  expect_same(with, without);
  EXPECT_EQ(with.commits_read, 0u);
}

// Commits pushed since the index was built are read; below them, the index
// answers.
TEST(WalkGraph, ACommitNewerThanTheIndexIsReadAndItsHistoryIsNot) {
  History h;
  const auto graph = graph_of(h.store, h.tips);
  h.store.next_pack();
  auto tip = h.line.back();
  std::vector<ObjectId> newer;
  for (int at = 0; at < 3; ++at) {
    tip = h.store.commit(h.store.tree({{"f", h.store.blob("new" + std::to_string(at))}}), {tip}, 9000 + at);
    newer.push_back(tip);
  }
  const auto without = walk(h.store, nullptr, {tip}, {h.line[200]});
  const auto with = walk(h.store, graph, {tip}, {h.line[200]});
  expect_same(with, without);
  EXPECT_EQ(with.commits_read, newer.size());
}

// Two lines of 40 commits each, merged at the tip, none in an index: the
// walk reads both lines a generation per round, so about 40 rounds, where
// one commit per round would take 80.
TEST(WalkGraph, CommitsReadAreAskedAGenerationAtATime) {
  Store store;
  const auto tree = store.tree({{"f", store.blob("f")}});
  ObjectId left = store.commit(tree, {}, 1000);
  ObjectId right = left;
  for (int at = 1; at <= 40; ++at) {
    left = store.commit(store.tree({{"l", store.blob("l" + std::to_string(at))}}), {left}, 1000 + 2 * at);
    right = store.commit(store.tree({{"r", store.blob("r" + std::to_string(at))}}), {right}, 1001 + 2 * at);
  }
  const auto merge = store.commit(tree, {left, right}, 5000);
  Walk w(ObjectFormat::sha1, {merge}, {});
  int rounds = 0;
  for (; rounds < 1000; ++rounds) {
    const auto ids = w.requests();
    if (ids.empty()) break;
    bool commit = false;
    for (const auto& id : ids) {
      commit = commit || store.type(id) == ObjectType::commit;
      ++store.reads[id];
      w.supply(id, store.looked(id));
    }
    if (!commit) break;
  }
  EXPECT_LE(rounds, 45) << "commits asked one per round";
  store.run(w);
  ASSERT_TRUE(w.finished());
}

}  // namespace
}  // namespace ilmarinen::repo
