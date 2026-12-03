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

namespace ilmarinen::repo {
namespace {

using git::ObjectFormat;
using git::ObjectId;
using git::ObjectType;

const git::PackName midx_name{3, 1, 4};

// An in-memory repository in packs; pack numbers as a multi-pack index
// gives them, newest first, so the pack written first has the highest.
class Store {
 public:
  ObjectId blob(const std::string& text) { return add(ObjectType::blob, text); }

  ObjectId tree(const std::vector<std::pair<std::string, ObjectId>>& entries) {
    std::string content;
    for (const auto& [name, id] : entries) {
      const bool is_tree = _objects.at(id).looked.type == ObjectType::tree;
      content += std::string(is_tree ? "40000 " : "100644 ") + name;
      content.push_back('\0');
      content.append(reinterpret_cast<const char*>(id.raw().data()), id.raw().size());
    }
    return add(ObjectType::tree, content);
  }

  ObjectId commit(const ObjectId& tree, const std::vector<ObjectId>& parents, int64_t time) {
    std::string content = "tree " + tree.hex() + "\n";
    for (const auto& parent : parents) content += "parent " + parent.hex() + "\n";
    const std::string who = "A U Thor <author@example.com> " + std::to_string(time) + " +0000\n";
    content += "author " + who + "committer " + who + "\n" + std::to_string(time) + "\n";
    return add(ObjectType::commit, content);
  }

  ObjectId tag(const ObjectId& object, const std::string& name) {
    const std::string content = "object " + object.hex() + "\ntype " + std::string(git::type_name(_objects.at(object).looked.type)) + "\ntag " + name +
                                "\ntagger A U Thor <author@example.com> 1700000000 +0000\n\nt\n";
    return add(ObjectType::tag, content);
  }

  // Later objects go in a newer pack.
  void next_pack() { --_pack; }
  void forget(const ObjectId& id) { _forgotten.insert(id); }

  git::PackIndex midx() const {
    std::vector<git::IndexEntry> entries;
    std::vector<git::PackName> packs;
    for (uint32_t pack = 0; pack <= 100 - _pack; ++pack) packs.push_back(git::PackName{static_cast<uint8_t>(pack + 1)});
    for (const auto& [id, object] : _objects)
      if (!_forgotten.contains(id)) entries.push_back({id, object.looked.type, object.looked.size, object.pack - _pack, object.offset});
    return git::PackIndex::parse(git::encode_multi_pack_index(ObjectFormat::sha1, packs, entries));
  }

  // Answers every request; counts reads by id.
  void run(ReachBuilder& builder, bool answer = true) {
    for (int round = 0; round < 100000; ++round) {
      const auto ids = builder.requests();
      if (ids.empty()) break;
      for (const auto& id : ids) {
        ++reads[id];
        if (answer) {
          builder.supply(id, _objects.at(id).looked);
        } else {
          builder.supply(id, std::nullopt);
        }
      }
    }
  }

  // What `id` reaches, itself included, as a plain walk finds it.
  std::set<ObjectId> reach(const ObjectId& id) const {
    std::set<ObjectId> out;
    std::vector<ObjectId> todo{id};
    while (!todo.empty()) {
      const auto at = todo.back();
      todo.pop_back();
      const auto found = _objects.find(at);
      if (found == _objects.end() || _forgotten.contains(at) || !out.insert(at).second) continue;
      const auto& looked = found->second.looked;
      if (looked.type == ObjectType::commit) {
        const auto commit = git::parse_commit(ObjectFormat::sha1, looked.content);
        todo.push_back(commit.tree);
        todo.insert(todo.end(), commit.parents.begin(), commit.parents.end());
      } else if (looked.type == ObjectType::tree) {
        for (const auto& entry : git::parse_tree(ObjectFormat::sha1, looked.content)) todo.push_back(entry.id);
      } else if (looked.type == ObjectType::tag) {
        todo.push_back(git::parse_tag(ObjectFormat::sha1, looked.content).object);
      }
    }
    return out;
  }

  ObjectType type(const ObjectId& id) const { return _objects.at(id).looked.type; }

  std::map<ObjectId, int> reads;

 private:
  struct Stored {
    Looked looked;
    uint32_t pack;
    uint64_t offset;
  };

  ObjectId add(ObjectType type, const std::string& text) {
    std::vector<uint8_t> bytes(text.begin(), text.end());
    const ObjectId id = git::object_id(ObjectFormat::sha1, type, bytes);
    if (!_objects.contains(id)) _objects.emplace(id, Stored{Looked{type, bytes.size(), bytes}, _pack, 12 + 10 * _next++});
    return id;
  }

  std::map<ObjectId, Stored> _objects;
  std::set<ObjectId> _forgotten;
  uint32_t _pack = 100;
  uint64_t _next = 0;
};

// A history: a first-parent line of 250 commits, each changing one file of
// a shared tree; a side branch of 3 merged at commit 120; a lightweight tip
// at commit 50, an annotated tag at commit 30, a tag of a tree. In two
// packs, the line past 200 newer.
struct History {
  Store store;
  std::vector<ObjectId> line;
  ObjectId side = ObjectId::null(ObjectFormat::sha1);
  ObjectId tag_commit = ObjectId::null(ObjectFormat::sha1);
  ObjectId tag_tree = ObjectId::null(ObjectFormat::sha1);
  std::vector<ObjectId> tips;

  History() {
    const auto shared = store.blob("shared");
    const auto sub = store.tree({{"s", shared}});
    for (int at = 0; at < 250; ++at) {
      if (at == 200) store.next_pack();
      const auto tree = store.tree({{"f", store.blob("v" + std::to_string(at))}, {"sub", sub}});
      std::vector<ObjectId> parents;
      if (at > 0) parents.push_back(line.back());
      if (at == 120) parents.push_back(side);
      if (at == 100) {
        // The side branch, from commit 99.
        ObjectId below = line.back();
        for (int s = 0; s < 3; ++s) below = store.commit(store.tree({{"side", store.blob("side" + std::to_string(s))}}), {below}, 5000 + s);
        side = below;
      }
      line.push_back(store.commit(tree, parents, 1000 + at));
    }
    tag_commit = store.tag(line[30], "v0.3");
    tag_tree = store.tag(sub, "subtree");
    tips = {line.back(), line[50], tag_commit, tag_tree};
  }
};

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
