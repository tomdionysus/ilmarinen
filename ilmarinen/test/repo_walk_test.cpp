//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The fetch's object walk (repo/walk.h; design, section 4.5): what
// `git rev-list --objects <wants> --not <haves>` lists for upload-pack
// (git's revision.c and list-objects.c), and partial clone's filters as
// git-rev-list(1) defines them ("--filter"): blob:none, blob:limit=<n>
// omitting blobs of n bytes or more, tree:<depth> omitting trees and blobs
// at depth <depth> or deeper below the root tree, object:type, and combine:
// listing only what every filter allows. Provided objects are listed
// whatever the filter, as git does by default.

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/protocol/v2.h"
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectFormat;
using git::ObjectId;
using git::ObjectType;

struct Entry {
  std::string mode;
  std::string name;
  ObjectId id;
};

// An in-memory repository answering a walk's lookups, counting them.
class Store {
 public:
  explicit Store(ObjectFormat format = ObjectFormat::sha1) : _format(format) {}

  ObjectId blob(const std::string& text) { return add(ObjectType::blob, text); }

  // Entries in git's order, as the caller writes them.
  ObjectId tree(const std::vector<Entry>& entries) {
    std::string content;
    for (const auto& entry : entries) {
      content += entry.mode + " " + entry.name;
      content.push_back('\0');
      content.append(reinterpret_cast<const char*>(entry.id.raw().data()), entry.id.raw().size());
    }
    return add(ObjectType::tree, content);
  }

  ObjectId commit(const ObjectId& tree, const std::vector<ObjectId>& parents, int64_t time, const std::string& message = "m") {
    std::string content = "tree " + tree.hex() + "\n";
    for (const auto& parent : parents) content += "parent " + parent.hex() + "\n";
    const std::string who = "A U Thor <author@example.com> " + std::to_string(time) + " +0000\n";
    content += "author " + who + "committer " + who + "\n" + message + "\n";
    return add(ObjectType::commit, content);
  }

  ObjectId tag(const ObjectId& object, ObjectType type, const std::string& name) {
    const std::string content = "object " + object.hex() + "\ntype " + std::string(git::type_name(type)) + "\ntag " + name +
                                "\ntagger A U Thor <author@example.com> 1700000000 +0000\n\nt\n";
    return add(ObjectType::tag, content);
  }

  // Answers every request until the walk asks for nothing more.
  void run(Walk& walk) {
    for (int round = 0; round < 100000; ++round) {
      const auto ids = walk.requests();
      if (ids.empty()) break;
      for (const auto& id : ids) answer(walk, id);
    }
  }

  // Answers one request.
  void answer(Walk& walk, const ObjectId& id) {
    ++_lookups[id];
    auto found = _objects.find(id);
    if (found == _objects.end()) {
      walk.supply(id, std::nullopt);
    } else {
      Looked looked = found->second;
      if (looked.type == ObjectType::blob) looked.content.clear();
      walk.supply(id, std::move(looked));
    }
  }

  const std::map<ObjectId, int>& lookups() const { return _lookups; }
  ObjectFormat format() const { return _format; }

 private:
  ObjectId add(ObjectType type, const std::string& text) {
    std::vector<uint8_t> bytes(text.begin(), text.end());
    const ObjectId id = git::object_id(_format, type, bytes);
    _objects[id] = Looked{type, bytes.size(), bytes};
    return id;
  }

  ObjectFormat _format;
  std::map<ObjectId, Looked> _objects;
  std::map<ObjectId, int> _lookups;
};

std::set<ObjectId> ids_of(const std::vector<Listed>& listed) {
  std::set<ObjectId> out;
  for (const auto& item : listed) out.insert(item.id);
  return out;
}

// A small history: three commits on a line, each changing one file.
//
//   c1: tree t1 { a: "one", d/ { b: "two" } }
//   c2: tree t2 { a: "one'", d/ { b: "two" } }         (a changed)
//   c3: tree t3 { a: "one'", d/ { b: "two'" } }        (b changed)
struct Line {
  Store store;
  ObjectId a1, a2, b1, b2, d1, d2, t1, t2, t3, c1, c2, c3;

  explicit Line(ObjectFormat format = ObjectFormat::sha1)
      : store(format),
        a1(store.blob("one")),
        a2(store.blob("one'")),
        b1(store.blob("two")),
        b2(store.blob("two'")),
        d1(store.tree({{"100644", "b", b1}})),
        d2(store.tree({{"100644", "b", b2}})),
        t1(store.tree({{"100644", "a", a1}, {"40000", "d", d1}})),
        t2(store.tree({{"100644", "a", a2}, {"40000", "d", d1}})),
        t3(store.tree({{"100644", "a", a2}, {"40000", "d", d2}})),
        c1(store.commit(t1, {}, 1700000100)),
        c2(store.commit(t2, {c1}, 1700000200)),
        c3(store.commit(t3, {c2}, 1700000300)) {}
};

TEST(WalkTest, AWantWithNoHavesListsEverythingItReachesOnce) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.c3}, {});
  line.store.run(walk);
  ASSERT_TRUE(walk.finished());
  const std::set<ObjectId> expected{line.c1, line.c2, line.c3, line.t1, line.t2, line.t3, line.d1, line.d2, line.a1, line.a2, line.b1, line.b2};
  EXPECT_EQ(ids_of(walk.listed()), expected);
  EXPECT_EQ(walk.listed().size(), expected.size());
  EXPECT_TRUE(walk.common().empty());
}

// The count a fetch's "Enumerating objects" line shows (repo/progress.h)
// grows while the walk is under way, as git's does during rev-list's
// traversal, so a long walk sends progress before its list is complete.
TEST(WalkTest, TheCountOfObjectsFoundGrowsBeforeTheWalkFinishes) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.c3}, {});
  uint64_t before_finish = 0;
  for (int round = 0; round < 1000; ++round) {
    const auto ids = walk.requests();
    if (ids.empty()) break;
    for (const auto& id : ids) line.store.answer(walk, id);
    if (!walk.finished()) before_finish = std::max(before_finish, walk.found());
  }
  ASSERT_TRUE(walk.finished());
  EXPECT_GE(before_finish, 3u) << "the three commits are counted before the trees are walked";
  EXPECT_EQ(walk.found(), walk.listed().size());
}

TEST(WalkTest, CommitsComeFirstNewestFirstWithTheirTypes) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.c3}, {});
  line.store.run(walk);
  ASSERT_GE(walk.listed().size(), 3u);
  EXPECT_EQ(walk.listed()[0], (Listed{line.c3, ObjectType::commit}));
  EXPECT_EQ(walk.listed()[1], (Listed{line.c2, ObjectType::commit}));
  EXPECT_EQ(walk.listed()[2], (Listed{line.c1, ObjectType::commit}));
  for (const auto& item : walk.listed()) {
    if (item.id == line.d1 || item.id == line.t1) {
      EXPECT_EQ(item.type, ObjectType::tree);
    }
    if (item.id == line.a1 || item.id == line.b2) {
      EXPECT_EQ(item.type, ObjectType::blob);
    }
  }
}

TEST(WalkTest, AHaveLeavesOutItsHistoryAndWhatItsTreeHolds) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.c3}, {line.c2});
  line.store.run(walk);
  ASSERT_TRUE(walk.finished());
  // c3 and what changed: its tree, d's new tree and b's new blob. a2 is in c2's tree.
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{line.c3, line.t3, line.d2, line.b2}));
  EXPECT_EQ(walk.common(), std::vector<ObjectId>{line.c2});
}

TEST(WalkTest, WhatTheClientHoldsIsKnownForAThinPack) {
  Line line;
  Store other;
  const ObjectId stranger = other.commit(other.tree({}), {}, 1700000000);
  Walk walk(ObjectFormat::sha1, {line.c3}, {line.c2, stranger});
  line.store.run(walk);
  ASSERT_TRUE(walk.finished());
  // The have, what is below it, and what the edge's tree holds.
  for (const auto& id : {line.c2, line.c1, line.t2, line.a2, line.d1, line.b1}) EXPECT_TRUE(walk.client_has(id)) << id.hex();
  // What is sent, and a have the repository lacks.
  for (const auto& id : {line.c3, line.t3, line.d2, line.b2, stranger}) EXPECT_FALSE(walk.client_has(id)) << id.hex();
}

TEST(WalkTest, AHaveTheRepositoryLacksIsNotCommon) {
  Line line;
  Store other;
  const ObjectId stranger = other.commit(other.tree({}), {}, 1700000000);
  Walk walk(ObjectFormat::sha1, {line.c3}, {stranger, line.c1});
  line.store.run(walk);
  ASSERT_TRUE(walk.finished());
  EXPECT_EQ(walk.common(), std::vector<ObjectId>{line.c1});
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{line.c2, line.c3, line.t2, line.t3, line.a2, line.d2, line.b2}));
}

TEST(WalkTest, AWantOfTheHaveListsNothing) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.c3}, {line.c3});
  line.store.run(walk);
  ASSERT_TRUE(walk.finished());
  EXPECT_TRUE(walk.listed().empty());
}

TEST(WalkTest, AMissingWantIsRefused) {
  Line line;
  Store other;
  const ObjectId stranger = other.blob("elsewhere");
  Walk walk(ObjectFormat::sha1, {stranger}, {});
  EXPECT_THROW(line.store.run(walk), WalkError);
}

TEST(WalkTest, AnObjectAWantReachesThatIsMissingIsRefused) {
  Store store;
  Store other;
  const ObjectId lost = other.blob("lost");
  const ObjectId tree = store.tree({{"100644", "f", lost}});
  const ObjectId commit = store.commit(tree, {}, 1700000000);
  Walk walk(ObjectFormat::sha1, {commit}, {});
  EXPECT_THROW(store.run(walk), WalkError);
}

TEST(WalkTest, AnEntryOfTheWrongTypeIsRefused) {
  Store store;
  const ObjectId blob = store.blob("not a tree");
  const ObjectId tree = store.tree({{"40000", "d", blob}});
  const ObjectId commit = store.commit(tree, {}, 1700000000);
  Walk walk(ObjectFormat::sha1, {commit}, {});
  EXPECT_THROW(store.run(walk), WalkError);
}

TEST(WalkTest, AnIdOfAnotherFormatIsRefused) {
  Line line;
  Line wide(ObjectFormat::sha256);
  EXPECT_THROW(Walk(ObjectFormat::sha1, {wide.c3}, {}), WalkError);
  EXPECT_THROW(Walk(ObjectFormat::sha1, {line.c3}, {wide.c1}), WalkError);
}

TEST(WalkTest, ASha256RepositoryIsWalkedAlike) {
  Line line(ObjectFormat::sha256);
  Walk walk(ObjectFormat::sha256, {line.c3}, {line.c2});
  line.store.run(walk);
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{line.c3, line.t3, line.d2, line.b2}));
}

TEST(WalkTest, EachObjectIsLookedUpOnce) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.c3, line.c2}, {line.c1});
  line.store.run(walk);
  ASSERT_TRUE(walk.finished());
  for (const auto& [id, count] : line.store.lookups()) EXPECT_EQ(count, 1) << id.hex();
}

TEST(WalkTest, AMergeBringsTheBranchTheClientLacks) {
  // base <- left, base <- right, merge(left, right); the client has left.
  Store store;
  const ObjectId shared = store.blob("shared");
  const ObjectId l = store.blob("left");
  const ObjectId r = store.blob("right");
  const ObjectId base_tree = store.tree({{"100644", "s", shared}});
  const ObjectId left_tree = store.tree({{"100644", "l", l}, {"100644", "s", shared}});
  const ObjectId right_tree = store.tree({{"100644", "r", r}, {"100644", "s", shared}});
  const ObjectId merge_tree = store.tree({{"100644", "l", l}, {"100644", "r", r}, {"100644", "s", shared}});
  const ObjectId base = store.commit(base_tree, {}, 1700000000);
  const ObjectId left = store.commit(left_tree, {base}, 1700000100);
  const ObjectId right = store.commit(right_tree, {base}, 1700000200);
  const ObjectId merge = store.commit(merge_tree, {left, right}, 1700000300);
  Walk walk(ObjectFormat::sha1, {merge}, {left});
  store.run(walk);
  ASSERT_TRUE(walk.finished());
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{merge, right, merge_tree, right_tree, r}));
}

TEST(WalkTest, ACommitReachedFirstFromTheWantIsLeftOutOnceAHaveReachesIt) {
  // A skewed clock: the want's side reaches `old` while it still looks
  // wanted, and the have's older side reaches it after; git's limit_list
  // leaves it out all the same.
  Store store;
  const ObjectId empty = store.tree({});
  const ObjectId root = store.commit(empty, {}, 1700000000);
  const ObjectId old = store.commit(store.tree({{"100644", "o", store.blob("o")}}), {root}, 1700000500);
  const ObjectId mid = store.commit(store.tree({{"100644", "m", store.blob("m")}}), {old}, 1700000100);
  const ObjectId have = store.commit(empty, {mid}, 1700000200);
  const ObjectId want_tree = store.tree({{"100644", "w", store.blob("w")}});
  const ObjectId want = store.commit(want_tree, {old}, 1700000900);
  Walk walk(ObjectFormat::sha1, {want}, {have});
  store.run(walk);
  ASSERT_TRUE(walk.finished());
  const auto listed = ids_of(walk.listed());
  EXPECT_TRUE(listed.count(want));
  EXPECT_FALSE(listed.count(old));
  EXPECT_FALSE(listed.count(root));
}

TEST(WalkTest, AWantedTagBringsWhatItTags) {
  Line line;
  const ObjectId tag = line.store.tag(line.c2, ObjectType::commit, "v1");
  Walk walk(ObjectFormat::sha1, {tag}, {line.c1});
  line.store.run(walk);
  ASSERT_TRUE(walk.finished());
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{tag, line.c2, line.t2, line.a2}));
  for (const auto& item : walk.listed()) {
    if (item.id == tag) {
      EXPECT_EQ(item.type, ObjectType::tag);
    }
  }
}

TEST(WalkTest, AHaveThatIsATagCountsAsWhatItTags) {
  Line line;
  const ObjectId tag = line.store.tag(line.c2, ObjectType::commit, "v1");
  Walk walk(ObjectFormat::sha1, {line.c3}, {tag});
  line.store.run(walk);
  EXPECT_EQ(walk.common(), std::vector<ObjectId>{tag});
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{line.c3, line.t3, line.d2, line.b2}));
}

TEST(WalkTest, AWantedTreeOrBlobIsListedWithWhatItHolds) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.t1, line.b2}, {});
  line.store.run(walk);
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{line.t1, line.a1, line.d1, line.b1, line.b2}));
}

TEST(WalkTest, AGitlinkIsNotFollowed) {
  Store store;
  Store elsewhere;
  const ObjectId submodule = elsewhere.commit(elsewhere.tree({}), {}, 1700000000);
  const ObjectId file = store.blob("f");
  const ObjectId tree = store.tree({{"100644", "f", file}, {"160000", "sub", submodule}});
  const ObjectId commit = store.commit(tree, {}, 1700000000);
  Walk walk(ObjectFormat::sha1, {commit}, {});
  store.run(walk);
  ASSERT_TRUE(walk.finished());
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{commit, tree, file}));
  EXPECT_FALSE(store.lookups().count(submodule));
}

TEST(WalkTest, AWalkPastItsBoundIsRefused) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.c3}, {}, {}, WalkLimits{5});
  EXPECT_THROW(line.store.run(walk), WalkError);
}

TEST(WalkTest, HavesGivenLaterListWhatHavesGivenFirstDo) {
  Line l;
  Walk first(ObjectFormat::sha1, {l.c3}, {l.c1});
  l.store.run(first);
  Walk later(ObjectFormat::sha1, {l.c3}, haves_later);
  l.store.run(later);
  EXPECT_TRUE(later.settled());
  EXPECT_FALSE(later.finished());
  later.give_haves({l.c1});
  l.store.run(later);
  ASSERT_TRUE(later.finished());
  EXPECT_EQ(later.listed(), first.listed());
  EXPECT_EQ(later.common(), first.common());
  // A walk given its haves first is settled once it has its shallow answer, and takes no more.
  EXPECT_TRUE(first.settled());
  EXPECT_THROW(first.give_haves({l.c2}), std::logic_error);
  EXPECT_THROW(later.give_haves({l.c2}), std::logic_error);
}

TEST(WalkTest, HavesGivenBeforeTheWalkIsSettledAreALogicError) {
  Line l;
  Walk walk(ObjectFormat::sha1, {l.c3}, haves_later);
  EXPECT_FALSE(walk.settled());
  EXPECT_THROW(walk.give_haves({l.c1}), std::logic_error);
}

TEST(WalkTest, AnAnswerNotAskedForIsALogicError) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.c3}, {});
  EXPECT_THROW(walk.supply(line.c1, std::nullopt), std::logic_error);
  const auto first = walk.requests();
  ASSERT_EQ(first, std::vector<ObjectId>{line.c3});
  EXPECT_TRUE(walk.requests().empty());  // owed, not asked again
  EXPECT_FALSE(walk.finished());
}

std::vector<protocol::Filter> filter(const char* spec) { return protocol::parse_filter(spec); }

TEST(WalkFilterTest, BlobNoneListsNoBlobsButEveryTree) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.c3}, {}, filter("blob:none"));
  line.store.run(walk);
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{line.c1, line.c2, line.c3, line.t1, line.t2, line.t3, line.d1, line.d2}));
}

TEST(WalkFilterTest, BlobNoneStillListsAWantedBlob) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.b1}, {}, filter("blob:none"));
  line.store.run(walk);
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{line.b1}));
}

TEST(WalkFilterTest, BlobLimitLeavesOutBlobsOfTheLimitOrMore) {
  Store store;
  const ObjectId small = store.blob("1234");
  const ObjectId exact = store.blob("12345");
  const ObjectId large = store.blob("123456");
  const ObjectId tree = store.tree({{"100644", "e", exact}, {"100644", "l", large}, {"100644", "s", small}});
  const ObjectId commit = store.commit(tree, {}, 1700000000);
  Walk walk(ObjectFormat::sha1, {commit}, {}, filter("blob:limit=5"));
  store.run(walk);
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{commit, tree, small}));
}

TEST(WalkFilterTest, TreeZeroListsCommitsOnly) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.c3}, {}, filter("tree:0"));
  line.store.run(walk);
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{line.c1, line.c2, line.c3}));
}

TEST(WalkFilterTest, TreeOneListsTheRootTrees) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.c3}, {}, filter("tree:1"));
  line.store.run(walk);
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{line.c1, line.c2, line.c3, line.t1, line.t2, line.t3}));
}

TEST(WalkFilterTest, TreeTwoListsWhatTheRootTreesHold) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.c3}, {}, filter("tree:2"));
  line.store.run(walk);
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{line.c1, line.c2, line.c3, line.t1, line.t2, line.t3, line.a1, line.a2, line.d1, line.d2}));
}

TEST(WalkFilterTest, TreeDepthCountsATreeAtItsShallowestPlace) {
  // The same tree is a root's child and deeper: tree:2 lists it from where it is shallow.
  Store store;
  const ObjectId leaf = store.blob("leaf");
  const ObjectId shared = store.tree({{"100644", "f", leaf}});
  const ObjectId deep = store.tree({{"40000", "s", shared}});
  const ObjectId root = store.tree({{"40000", "a", deep}, {"40000", "b", shared}});
  const ObjectId commit = store.commit(root, {}, 1700000000);
  Walk walk(ObjectFormat::sha1, {commit}, {}, filter("tree:3"));
  store.run(walk);
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{commit, root, deep, shared, leaf}));
}

TEST(WalkFilterTest, ObjectTypeListsOnlyThatType) {
  Line line;
  Walk trees(ObjectFormat::sha1, {line.c3}, {}, filter("object:type=tree"));
  line.store.run(trees);
  EXPECT_EQ(ids_of(trees.listed()), (std::set<ObjectId>{line.c3, line.t1, line.t2, line.t3, line.d1, line.d2}));
  Line again;
  Walk blobs(ObjectFormat::sha1, {again.c2}, {again.c1}, filter("object:type=blob"));
  again.store.run(blobs);
  EXPECT_EQ(ids_of(blobs.listed()), (std::set<ObjectId>{again.c2, again.a2}));
}

// A walk that lists no tree and no blob has no use for the edges' trees: it
// reads commits alone (what a v0 want's reachability check asks of it).
TEST(WalkFilterTest, ACommitsOnlyWalkReadsNoTree) {
  Line l;
  Walk walk(ObjectFormat::sha1, {l.c3}, {l.c1}, filter("object:type=commit"));
  l.store.run(walk);
  ASSERT_TRUE(walk.finished());
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{l.c3, l.c2}));
  for (const auto& tree : {l.t1, l.t2, l.t3, l.d1, l.d2}) EXPECT_EQ(l.store.lookups().count(tree), 0u) << tree.hex();
}

TEST(WalkFilterTest, CombineListsWhatEveryFilterAllows) {
  Line line;
  Walk walk(ObjectFormat::sha1, {line.c3}, {}, filter("combine:tree:2+blob:limit=4"));
  line.store.run(walk);
  // a1 "one" is 3 bytes; a2 "one'" is 4; b1 and b2 are below depth 2.
  EXPECT_EQ(ids_of(walk.listed()), (std::set<ObjectId>{line.c1, line.c2, line.c3, line.t1, line.t2, line.t3, line.d1, line.d2, line.a1}));
}

// Shallow fetches, as git's upload-pack answers them (upload-pack.c, deepen,
// deepen_by_rev_list, send_shallow and send_unshallow; shallow.c,
// get_shallow_commits and get_shallow_commits_by_rev_list): wanted commits
// are depth 1, commits at the depth become shallow, a client's shallow
// commit passed on the way is unshallowed and its parents sent.
//
//   c1 <- c2 <- c3 <- c4 <- c5, each with its own file, a minute apart.
struct History {
  Store store;
  std::vector<ObjectId> c;  // c[1] to c[5]; c[0] unused
  std::vector<ObjectId> t;

  History() : c(6, ObjectId::null(ObjectFormat::sha1)), t(6, ObjectId::null(ObjectFormat::sha1)) {
    std::vector<Entry> entries;
    for (int i = 1; i <= 5; ++i) {
      entries.push_back({"100644", "f" + std::to_string(i), store.blob("file " + std::to_string(i))});
      t[i] = store.tree(entries);
      c[i] = store.commit(t[i], i == 1 ? std::vector<ObjectId>{} : std::vector<ObjectId>{c[i - 1]}, date(i));
    }
  }
  static int64_t date(int i) { return 1700000000 + 60 * i; }
};

std::set<ObjectId> commits_of(const std::vector<Listed>& listed) {
  std::set<ObjectId> out;
  for (const auto& item : listed)
    if (item.type == ObjectType::commit) out.insert(item.id);
  return out;
}

Deepen depth(uint32_t n, std::vector<ObjectId> shallows = {}) {
  Deepen d;
  d.depth = n;
  d.shallows = std::move(shallows);
  return d;
}

TEST(WalkShallowTest, DepthOneSendsTheWantedCommitAloneAndMakesItShallow) {
  History h;
  Walk walk(ObjectFormat::sha1, {h.c[5]}, {}, {}, {}, depth(1));
  h.store.run(walk);
  ASSERT_TRUE(walk.finished());
  EXPECT_EQ(commits_of(walk.listed()), (std::set<ObjectId>{h.c[5]}));
  EXPECT_EQ(walk.shallow(), std::vector<ObjectId>{h.c[5]});
  EXPECT_TRUE(walk.unshallow().empty());
  // Its whole tree goes: five files.
  EXPECT_EQ(walk.listed().size(), 1u + 1u + 5u);
}

TEST(WalkShallowTest, DepthTwoMakesTheSecondCommitShallow) {
  History h;
  Walk walk(ObjectFormat::sha1, {h.c[5]}, {}, {}, {}, depth(2));
  h.store.run(walk);
  EXPECT_EQ(commits_of(walk.listed()), (std::set<ObjectId>{h.c[5], h.c[4]}));
  EXPECT_EQ(walk.shallow(), std::vector<ObjectId>{h.c[4]});
}

TEST(WalkShallowTest, ADepthPastTheHistoryMakesNothingShallow) {
  History h;
  Walk walk(ObjectFormat::sha1, {h.c[5]}, {}, {}, {}, depth(9));
  h.store.run(walk);
  EXPECT_EQ(commits_of(walk.listed()).size(), 5u);
  EXPECT_TRUE(walk.shallow().empty());
}

TEST(WalkShallowTest, ADepthIsCountedAlongTheShortestPath) {
  // m's parents are a and b; a's parent is b. At depth 2 both a and b are shallow, b once.
  Store store;
  const ObjectId tree = store.tree({{"100644", "f", store.blob("f")}});
  const ObjectId root = store.commit(tree, {}, 1700000000);
  const ObjectId b = store.commit(tree, {root}, 1700000100);
  const ObjectId a = store.commit(tree, {b}, 1700000200);
  const ObjectId m = store.commit(tree, {a, b}, 1700000300);
  Walk walk(ObjectFormat::sha1, {m}, {}, {}, {}, depth(2));
  store.run(walk);
  EXPECT_EQ(commits_of(walk.listed()), (std::set<ObjectId>{m, a, b}));
  EXPECT_EQ(std::set<ObjectId>(walk.shallow().begin(), walk.shallow().end()), (std::set<ObjectId>{a, b}));
  EXPECT_EQ(walk.shallow().size(), 2u);
}

TEST(WalkShallowTest, DeepeningPastAClientShallowCommitUnshallowsIt) {
  // The client cloned at depth 2: it has c5 and c4, shallow at c4.
  History h;
  Walk walk(ObjectFormat::sha1, {h.c[5]}, {h.c[5]}, {}, {}, depth(4, {h.c[4]}));
  h.store.run(walk);
  ASSERT_TRUE(walk.finished());
  EXPECT_EQ(walk.unshallow(), std::vector<ObjectId>{h.c[4]});
  EXPECT_EQ(walk.shallow(), std::vector<ObjectId>{h.c[2]});
  EXPECT_EQ(commits_of(walk.listed()), (std::set<ObjectId>{h.c[3], h.c[2]}));
}

TEST(WalkShallowTest, AClientShallowCommitAtTheDepthStaysShallowUnannounced) {
  History h;
  Walk walk(ObjectFormat::sha1, {h.c[5]}, {h.c[5]}, {}, {}, depth(2, {h.c[4]}));
  h.store.run(walk);
  EXPECT_TRUE(walk.shallow().empty());
  EXPECT_TRUE(walk.unshallow().empty());
  EXPECT_TRUE(walk.listed().empty());
}

TEST(WalkShallowTest, DeepenRelativeCountsFromTheClientsShallowCommits) {
  History h;
  Deepen d = depth(1, {h.c[4]});
  d.relative = true;
  Walk walk(ObjectFormat::sha1, {h.c[5]}, {h.c[5]}, {}, {}, d);
  h.store.run(walk);
  EXPECT_EQ(walk.unshallow(), std::vector<ObjectId>{h.c[4]});
  EXPECT_EQ(walk.shallow(), std::vector<ObjectId>{h.c[3]});
  EXPECT_EQ(commits_of(walk.listed()), (std::set<ObjectId>{h.c[3]}));
}

TEST(WalkShallowTest, InfiniteDepthUnshallowsEverything) {
  History h;
  Walk walk(ObjectFormat::sha1, {h.c[5]}, {h.c[5]}, {}, {}, depth(protocol::infinite_depth, {h.c[4]}));
  h.store.run(walk);
  EXPECT_EQ(walk.unshallow(), std::vector<ObjectId>{h.c[4]});
  EXPECT_TRUE(walk.shallow().empty());
  EXPECT_EQ(commits_of(walk.listed()), (std::set<ObjectId>{h.c[3], h.c[2], h.c[1]}));
}

TEST(WalkShallowTest, DeepenSinceCutsOlderCommits) {
  History h;
  Deepen d;
  d.since = History::date(3);
  Walk walk(ObjectFormat::sha1, {h.c[5]}, {}, {}, {}, d);
  h.store.run(walk);
  EXPECT_EQ(commits_of(walk.listed()), (std::set<ObjectId>{h.c[5], h.c[4], h.c[3]}));
  EXPECT_EQ(walk.shallow(), std::vector<ObjectId>{h.c[3]});
}

TEST(WalkShallowTest, DeepenNotCutsWhatItsTipsReach) {
  History h;
  Deepen d;
  d.not_tips = {h.c[2]};
  Walk walk(ObjectFormat::sha1, {h.c[5]}, {}, {}, {}, d);
  h.store.run(walk);
  EXPECT_EQ(commits_of(walk.listed()), (std::set<ObjectId>{h.c[5], h.c[4], h.c[3]}));
  EXPECT_EQ(walk.shallow(), std::vector<ObjectId>{h.c[3]});
}

TEST(WalkShallowTest, DeepenSinceSelectingNothingIsRefused) {
  History h;
  Deepen d;
  d.since = History::date(9);
  Walk walk(ObjectFormat::sha1, {h.c[5]}, {}, {}, {}, d);
  EXPECT_THROW(h.store.run(walk), WalkError);
}

TEST(WalkShallowTest, AClientShallowCommitCutsTheWalkWithoutADeepen) {
  History h;
  Deepen d;
  d.shallows = {h.c[4]};
  Walk walk(ObjectFormat::sha1, {h.c[5]}, {}, {}, {}, d);
  h.store.run(walk);
  EXPECT_EQ(commits_of(walk.listed()), (std::set<ObjectId>{h.c[5], h.c[4]}));
  EXPECT_TRUE(walk.shallow().empty());
  EXPECT_TRUE(walk.unshallow().empty());
}

// Protocol v0 answers a shallow fetch before it negotiates (upload-pack.c,
// receive_needs then get_common_commits): the walk settles its shallow
// answer without the haves, then takes them.
TEST(WalkShallowTest, AShallowAnswerIsSettledBeforeTheHavesAreGiven) {
  History h;
  Walk walk(ObjectFormat::sha1, {h.c[5]}, haves_later, {}, {}, depth(4, {h.c[4]}));
  h.store.run(walk);
  ASSERT_TRUE(walk.settled());
  EXPECT_FALSE(walk.finished());
  EXPECT_EQ(walk.unshallow(), std::vector<ObjectId>{h.c[4]});
  EXPECT_EQ(walk.shallow(), std::vector<ObjectId>{h.c[2]});
  walk.give_haves({h.c[5]});
  h.store.run(walk);
  ASSERT_TRUE(walk.finished());
  EXPECT_EQ(commits_of(walk.listed()), (std::set<ObjectId>{h.c[3], h.c[2]}));
}

TEST(WalkShallowTest, AClientShallowCommitNotHereIsIgnoredAndOneNotACommitRefused) {
  History h;
  Store other;
  const ObjectId stranger = other.commit(other.tree({}), {}, 1700000000);
  Walk ignored(ObjectFormat::sha1, {h.c[5]}, {}, {}, {}, depth(1, {stranger}));
  h.store.run(ignored);
  EXPECT_EQ(ignored.shallow(), std::vector<ObjectId>{h.c[5]});
  EXPECT_TRUE(ignored.unshallow().empty());
  Walk refused(ObjectFormat::sha1, {h.c[5]}, {}, {}, {}, depth(1, {h.t[1]}));
  EXPECT_THROW(h.store.run(refused), WalkError);
}

}  // namespace
}  // namespace ilmarinen::repo
