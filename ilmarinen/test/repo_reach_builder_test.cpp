//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Building the reachability index (repo/reach_builder.h; design, section
// 4.5): the order is the packs oldest first, each by offset; the
// commit-graph holds every commit a tip reaches with its tree, parents
// (outside for one the repository lacks), time and generation; the selected
// are the tip commits, annotated tag tips and one first-parent commit in a
// hundred by first-parent depth; every bitmap is exactly what its object
// reaches, as a plain walk of the objects finds it; only trees, commits and
// tags are read, each commit once; the index is one its parser and a
// ReachView accept; and a repository the index cannot be built over is
// refused.

#include <gtest/gtest.h>

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/git/commit.h"
#include "ilmarinen/git/object.h"
#include "ilmarinen/git/tree.h"
#include "ilmarinen/repo/reach_builder.h"
#include "ilmarinen/repo/reach_view.h"
#include "ilmarinen/test/fixtures/reach_history.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectFormat;
using git::ObjectId;
using git::ObjectType;
using testing::History;
using testing::midx_name;
using testing::Store;

ReachIndex build(Store& store, const git::PackIndex& midx, const std::vector<ObjectId>& tips) {
  ReachBuilder builder(&midx, midx_name, tips);
  store.run(builder);
  EXPECT_TRUE(builder.finished());
  return builder.index();
}

TEST(ReachBuilderTest, EveryBitmapIsExactlyWhatItsObjectReaches) {
  History history;
  const auto midx = history.store.midx();
  const auto index = build(history.store, midx, history.tips);
  const ReachView view(index, &midx, midx_name);
  std::set<ObjectId> selected;
  for (const auto& bitmap : index.bitmaps) {
    const auto id = view.object(bitmap.position).id;
    selected.insert(id);
    std::set<ObjectId> reached;
    for (const uint32_t at : decode_bitmap(bitmap.coded, view.objects()).positions()) reached.insert(view.object(at).id);
    EXPECT_EQ(reached, history.store.reach(id)) << id.hex();
  }
  // The tip commits, the tags, and first-parent depths 100 and 200.
  const std::set<ObjectId> expected{history.line[249], history.line[50], history.tag_commit, history.tag_tree, history.line[99], history.line[199]};
  EXPECT_EQ(selected, expected);
}

TEST(ReachBuilderTest, TheCommitGraphHoldsEveryCommitWithItsGeneration) {
  History history;
  const auto midx = history.store.midx();
  const auto index = build(history.store, midx, history.tips);
  const ReachView view(index, &midx, midx_name);
  // 250 on the line, 3 on the side.
  ASSERT_EQ(index.commits.size(), 253u);
  const auto commit_of = [&](const ObjectId& id) { return index.commits[*view.commit_at(*view.position(id))]; };
  EXPECT_EQ(commit_of(history.line[0]).generation, 1u);
  EXPECT_EQ(commit_of(history.line[99]).generation, 100u);
  EXPECT_EQ(commit_of(history.side).generation, 103u);
  // Commit 120 merges the side (103) into commit 119 (120).
  EXPECT_EQ(commit_of(history.line[120]).generation, 121u);
  EXPECT_EQ(commit_of(history.line[120]).parents.size(), 2u);
  EXPECT_EQ(commit_of(history.line[249]).generation, 250u);
  EXPECT_EQ(commit_of(history.line[7]).time, 1007u);
  EXPECT_EQ(view.object(commit_of(history.line[7]).tree).type, ObjectType::tree);
  EXPECT_EQ(view.object(index.commits[commit_of(history.line[7]).parents[0]].position).id, history.line[6]);
}

TEST(ReachBuilderTest, TheOrderIsThePacksOldestFirstEachByOffset) {
  History history;
  const auto midx = history.store.midx();
  const auto index = build(history.store, midx, history.tips);
  ASSERT_EQ(index.order.size(), midx.size());
  for (size_t at = 1; at < index.order.size(); ++at) {
    const auto before = midx.entry(index.order[at - 1]);
    const auto after = midx.entry(index.order[at]);
    EXPECT_TRUE(before.pack > after.pack || (before.pack == after.pack && before.offset < after.offset)) << at;
  }
}

TEST(ReachBuilderTest, OnlyCommitsTreesAndTagsAreReadEachCommitOnce) {
  History history;
  const auto midx = history.store.midx();
  build(history.store, midx, history.tips);
  for (const auto& [id, count] : history.store.reads) {
    EXPECT_NE(history.store.type(id), ObjectType::blob);
    if (history.store.type(id) == ObjectType::commit) {
      EXPECT_EQ(count, 1) << id.hex();
    }
  }
}

TEST(ReachBuilderTest, TheIndexParsesBackAndAShallowHistoryEndsOutside) {
  Store store;
  const auto root = store.commit(store.tree({{"a", store.blob("a")}}), {}, 1);
  const auto top = store.commit(store.tree({{"b", store.blob("b")}}), {root}, 2);
  store.forget(root);
  const auto midx = store.midx();
  const auto index = build(store, midx, {top});
  ASSERT_EQ(index.commits.size(), 1u);
  EXPECT_EQ(index.commits[0].parents, (std::vector<uint32_t>{reach_outside}));
  EXPECT_EQ(index.commits[0].generation, 1u);
  EXPECT_EQ(parse_reach_index(encode_reach_index(index)), index);
}

TEST(ReachBuilderTest, ARepositoryTheIndexCannotBeBuiltOverIsRefused) {
  Store store;
  const auto file = store.blob("x");
  const auto tree = store.tree({{"x", file}});
  const auto top = store.commit(tree, {}, 1);
  const auto stray = store.blob("not in the index");
  store.forget(stray);
  auto midx = store.midx();
  EXPECT_THROW(ReachBuilder(&midx, midx_name, {stray}), ReachBuildError);
  {
    ReachBuilder builder(&midx, midx_name, {top});
    EXPECT_THROW(store.run(builder, false), ReachBuildError);
  }
  // A tree naming a blob the repository lacks.
  store.forget(file);
  midx = store.midx();
  ReachBuilder builder(&midx, midx_name, {top});
  EXPECT_THROW(store.run(builder), ReachBuildError);
  EXPECT_THROW(ReachBuilder(nullptr, midx_name, {top}), std::invalid_argument);
  EXPECT_THROW(ReachBuilder(&midx, midx_name, {top}, ReachBuildLimits{0, 100}), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::repo
