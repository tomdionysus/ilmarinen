//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A fetch answered from the reachability index (repo/reach_select.h;
// design, section 4.5): with every want bitmapped it sends the union of the
// wants' bitmaps less the union of the haves', each object once, in stored
// order; a have without a bitmap is walked back over the commit-graph to
// the bitmapped commits it reaches, the trees of the commits passed read
// for what no bitmap covers, so nothing the client holds is sent; a tree
// that cannot be read errs on the side of sending; blob:none leaves out the
// blobs; a shallow fetch or another filter is left to the walk; the client
// holds what its haves reach; and the selection is bounded as the walk is.
//
// What a push left outside the index (TODO/2026-12-27-clone-walk.md) is read
// down to the first objects inside, and the bitmaps give the rest, as git's
// pack-bitmap.c does: a fetch reads what is outside, never the history. A
// want missing, or missing below one, fails the fetch; a have missing is
// passed over.

#include <gtest/gtest.h>

#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/repo/reach_builder.h"
#include "ilmarinen/repo/reach_select.h"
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

protocol::Filter filter_of(protocol::Filter::Kind kind, uint64_t value = 0) {
  protocol::Filter filter;
  filter.kind = kind;
  filter.value = value;
  return filter;
}

// The history of repo/reach_builder_test.cpp with its index built: bitmaps
// at line 249, 50, 99 and 199, and the two tags.
struct Indexed {
  mutable History history;
  std::shared_ptr<const ReachView> view;

  Indexed() {
    auto midx = std::make_shared<const git::PackIndex>(history.store.midx());
    ReachBuilder builder(midx.get(), midx_name, history.tips);
    history.store.run(builder);
    EXPECT_TRUE(builder.finished());
    view = std::make_shared<const ReachView>(builder.index(), midx, midx_name);
  }

  std::optional<ReachSelection> select(const std::vector<ObjectId>& wants, const std::vector<ObjectId>& haves, std::vector<protocol::Filter> filter = {},
                                       Deepen deepen = {}, WalkLimits limits = {}, bool answer = true) const {
    ReachSelect selecting(view, wants, haves, filter, deepen, limits);
    if (!selecting.answers()) return std::nullopt;
    history.store.reads.clear();
    history.store.run(selecting, answer);
    EXPECT_TRUE(selecting.finished());
    return selecting.take();
  }

  std::set<ObjectId> reach(const ObjectId& id) const { return history.store.reach(id); }
};

std::set<ObjectId> ids_of(const std::vector<Listed>& listed) {
  std::set<ObjectId> out;
  for (const auto& item : listed) out.insert(item.id);
  return out;
}

std::set<ObjectId> less(std::set<ObjectId> from, const std::set<ObjectId>& out) {
  for (const auto& id : out) from.erase(id);
  return from;
}

const ObjectId absent = git::object_id(ObjectFormat::sha1, ObjectType::blob, std::vector<uint8_t>{'n', 'o', 'n', 'e'});

TEST(ReachSelectTest, WantsAllBitmappedSendWhatTheyReachLessWhatTheHavesReachEachOnceInStoredOrder) {
  const Indexed indexed;
  const auto& line = indexed.history.line;
  const auto clone = indexed.select({line[249], indexed.history.tag_commit}, {});
  ASSERT_TRUE(clone);
  auto everything = indexed.reach(line[249]);
  for (const auto& id : indexed.reach(indexed.history.tag_commit)) everything.insert(id);
  EXPECT_EQ(ids_of(clone->listed), everything);
  EXPECT_EQ(clone->listed.size(), everything.size());

  const auto fetch = indexed.select({line[249]}, {line[199]});
  ASSERT_TRUE(fetch);
  EXPECT_EQ(ids_of(fetch->listed), less(indexed.reach(line[249]), indexed.reach(line[199])));
  // Stored order, each with its type.
  for (size_t at = 0; at < fetch->listed.size(); ++at) {
    EXPECT_EQ(fetch->listed[at].type, indexed.history.store.type(fetch->listed[at].id));
    if (at > 0) {
      EXPECT_LT(*indexed.view->position(fetch->listed[at - 1].id), *indexed.view->position(fetch->listed[at].id));
    }
  }
}

TEST(ReachSelectTest, AHaveWithoutABitmapIsWalkedBackToTheBitmappedCommitsItReaches) {
  const Indexed indexed;
  const auto& line = indexed.history.line;
  // Commit 150 has no bitmap; below it, through the merge at 120 and the
  // side branch, the bitmapped commit 99.
  const auto fetch = indexed.select({line[249]}, {line[150]});
  ASSERT_TRUE(fetch);
  // Exactly what the client lacks.
  EXPECT_EQ(ids_of(fetch->listed), less(indexed.reach(line[249]), indexed.reach(line[150])));
  // Only trees were read, and none a bitmap covers: not commit 99's, nor the shared subtree.
  const auto covered = indexed.reach(line[99]);
  EXPECT_FALSE(indexed.history.store.reads.empty());
  for (const auto& [id, count] : indexed.history.store.reads) {
    EXPECT_EQ(indexed.history.store.type(id), ObjectType::tree) << id.hex();
    EXPECT_EQ(count, 1) << id.hex();
    EXPECT_FALSE(covered.count(id)) << id.hex();
  }
  EXPECT_TRUE(fetch->client_has(line[150]));
  EXPECT_TRUE(fetch->client_has(line[120]));
  EXPECT_TRUE(fetch->client_has(indexed.history.side));

  // A have tree without a bitmap is read for what it holds.
  const auto tree = indexed.view->object(indexed.view->commits()[*indexed.view->commit_at(*indexed.view->position(line[240]))].tree).id;
  const auto by_tree = indexed.select({line[249]}, {tree});
  ASSERT_TRUE(by_tree);
  EXPECT_EQ(ids_of(by_tree->listed), less(indexed.reach(line[249]), indexed.reach(tree)));
}

TEST(ReachSelectTest, ATreeThatCannotBeReadErrsOnTheSideOfSending) {
  const Indexed indexed;
  const auto& line = indexed.history.line;
  const auto exact = less(indexed.reach(line[249]), indexed.reach(line[150]));
  const auto fetch = indexed.select({line[249]}, {line[150]}, {}, {}, {}, false);
  ASSERT_TRUE(fetch);
  const auto sent = ids_of(fetch->listed);
  for (const auto& id : exact) EXPECT_TRUE(sent.count(id)) << id.hex();
  EXPECT_GT(sent.size(), exact.size());
  // Still nothing a bitmap covers, and no commit the have reaches.
  for (const auto& id : indexed.reach(line[99])) EXPECT_FALSE(sent.count(id)) << id.hex();
  for (const auto& id : indexed.reach(line[150])) {
    if (indexed.history.store.type(id) == ObjectType::commit) {
      EXPECT_FALSE(sent.count(id)) << id.hex();
    }
  }
}

TEST(ReachSelectTest, AHaveTheRepositoryLacksIsPassedOver) {
  const Indexed indexed;
  const auto& line = indexed.history.line;
  const auto clone = indexed.select({line[249]}, {absent});
  ASSERT_TRUE(clone);
  EXPECT_EQ(ids_of(clone->listed), indexed.reach(line[249]));
  EXPECT_FALSE(clone->client_has(absent));
  const auto fetch = indexed.select({line[249]}, {absent, line[199]});
  ASSERT_TRUE(fetch);
  EXPECT_EQ(ids_of(fetch->listed), less(indexed.reach(line[249]), indexed.reach(line[199])));
}

TEST(ReachSelectTest, TheClientHoldsWhatItsHavesReachAndNothingElse) {
  const Indexed indexed;
  const auto& line = indexed.history.line;
  const auto fetch = indexed.select({line[249]}, {line[199]});
  ASSERT_TRUE(fetch);
  for (const auto& id : indexed.reach(line[199])) EXPECT_TRUE(fetch->client_has(id)) << id.hex();
  for (const auto& item : fetch->listed) EXPECT_FALSE(fetch->client_has(item.id)) << item.id.hex();
  EXPECT_FALSE(fetch->client_has(absent));
  const auto clone = indexed.select({line[249]}, {});
  ASSERT_TRUE(clone);
  EXPECT_FALSE(clone->client_has(line[0]));
}

TEST(ReachSelectTest, BlobNoneLeavesOutEveryBlob) {
  const Indexed indexed;
  const auto& line = indexed.history.line;
  const auto none = filter_of(protocol::Filter::Kind::blob_none);
  for (const auto& filter : {std::vector<protocol::Filter>{none}, std::vector<protocol::Filter>{none, none}}) {
    const auto fetch = indexed.select({line[249], indexed.history.tag_tree}, {line[199]}, filter);
    ASSERT_TRUE(fetch);
    std::set<ObjectId> expected;
    auto reached = indexed.reach(line[249]);
    for (const auto& id : indexed.reach(indexed.history.tag_tree)) reached.insert(id);
    for (const auto& id : less(reached, indexed.reach(line[199])))
      if (indexed.history.store.type(id) != ObjectType::blob) expected.insert(id);
    EXPECT_EQ(ids_of(fetch->listed), expected);
  }
}

TEST(ReachSelectTest, AShallowFetchOrAnotherFilterIsLeftToTheWalk) {
  const Indexed indexed;
  const auto& line = indexed.history.line;
  EXPECT_FALSE(indexed.select({line[249]}, {}, {filter_of(protocol::Filter::Kind::blob_limit, 10)}));
  EXPECT_FALSE(indexed.select({line[249]}, {}, {filter_of(protocol::Filter::Kind::tree_depth, 1)}));
  EXPECT_FALSE(indexed.select({line[249]}, {}, {filter_of(protocol::Filter::Kind::blob_none), filter_of(protocol::Filter::Kind::tree_depth, 1)}));
  Deepen depth;
  depth.depth = 1;
  EXPECT_FALSE(indexed.select({line[249]}, {}, {}, depth));
  Deepen shallow;
  shallow.shallows = {line[10]};
  EXPECT_FALSE(indexed.select({line[249]}, {}, {}, shallow));
  Deepen since;
  since.since = 1100;
  EXPECT_FALSE(indexed.select({line[249]}, {}, {}, since));
  Deepen not_tips;
  not_tips.not_tips = {line[50]};
  EXPECT_FALSE(indexed.select({line[249]}, {}, {}, not_tips));
}

// The indexed history with pushes after the index was built: `next` changes
// one file on line 249; `merged` joins it to a commit on line 150, which has
// no bitmap; `tag` is an annotated tag of `merged`.
struct Pushed : Indexed {
  ObjectId blob = history.store.blob("pushed");
  ObjectId sub = history.store.tree({{"s", history.store.blob("shared")}});
  ObjectId tree = history.store.tree({{"f", blob}, {"sub", sub}});
  ObjectId next = history.store.commit(tree, {history.line[249]}, 2000);
  ObjectId other_blob = history.store.blob("other");
  ObjectId other_tree = history.store.tree({{"f", other_blob}, {"sub", sub}});
  ObjectId other = history.store.commit(other_tree, {history.line[150]}, 2001);
  ObjectId merged = history.store.commit(tree, {next, other}, 2002);
  ObjectId tag = history.store.tag(merged, "v1");

  // Selects, and expects each object the client lacks sent once, with its type.
  ReachSelection expect_sent(const std::vector<ObjectId>& wants, const std::vector<ObjectId>& haves) const {
    std::set<ObjectId> expected;
    for (const auto& id : wants) expected.merge(reach(id));
    for (const auto& id : haves) expected = less(std::move(expected), reach(id));
    auto selection = select(wants, haves);
    EXPECT_TRUE(selection) << "left to the walk";
    if (!selection) return {};
    EXPECT_EQ(ids_of(selection->listed), expected);
    EXPECT_EQ(selection->listed.size(), expected.size()) << "an object is sent twice";
    for (const auto& item : selection->listed) EXPECT_EQ(item.type, history.store.type(item.id)) << item.id.hex();
    for (const auto& id : haves)
      for (const auto& held : reach(id)) EXPECT_TRUE(selection->client_has(held)) << held.hex();
    for (const auto& item : selection->listed) EXPECT_FALSE(selection->client_has(item.id)) << item.id.hex();
    return std::move(*selection);
  }

  std::set<ObjectId> read() const {
    std::set<ObjectId> out;
    for (const auto& [id, count] : history.store.reads) {
      EXPECT_EQ(count, 1) << id.hex();
      out.insert(id);
    }
    return out;
  }
};

TEST(ReachSelectTest, ACloneOfACommitPushedAfterTheIndexReadsOnlyWhatIsOutside) {
  const Pushed pushed;
  const auto clone = pushed.expect_sent({pushed.next}, {});
  EXPECT_EQ(pushed.read(), (std::set<ObjectId>{pushed.next, pushed.tree, pushed.blob}));
  // The newest first, then what the packs store in their order.
  ASSERT_FALSE(clone.listed.empty());
  EXPECT_EQ(clone.listed.front().id, pushed.next);
}

TEST(ReachSelectTest, AHaveOutsideTheIndexGivesAllItReaches) {
  const Pushed pushed;
  const auto& line = pushed.history.line;
  pushed.expect_sent({pushed.merged}, {pushed.next});
  pushed.expect_sent({pushed.next}, {pushed.other});
  pushed.expect_sent({pushed.merged}, {line[199]});
  pushed.expect_sent({pushed.merged}, {pushed.other, line[199]});
  pushed.expect_sent({line[249]}, {pushed.other});
  // The client is up to date: nothing is sent, and what it has is read once.
  EXPECT_TRUE(pushed.expect_sent({pushed.merged}, {pushed.merged}).listed.empty());
}

TEST(ReachSelectTest, AMergeOutsideOfLinesInsideAndATagOfItAreSentWhole) {
  const Pushed pushed;
  pushed.expect_sent({pushed.tag}, {});
  // Line 150 is below line 249, whose bitmap gives it: none of the line is read.
  for (const auto& id : pushed.read()) EXPECT_FALSE(pushed.view->position(id)) << id.hex();
  const auto inside = pushed.history.store.tag(pushed.history.line[249], "late");
  pushed.expect_sent({inside}, {});
  EXPECT_EQ(pushed.read(), std::set<ObjectId>{inside});
}

TEST(ReachSelectTest, AWantInsideWithoutABitmapIsWalkedToTheBitmappedOnes) {
  const Pushed pushed;
  const auto& line = pushed.history.line;
  pushed.expect_sent({line[150]}, {});
  const auto covered = pushed.reach(line[99]);
  for (const auto& id : pushed.read()) {
    EXPECT_EQ(pushed.history.store.type(id), ObjectType::tree) << id.hex();
    EXPECT_FALSE(covered.contains(id)) << id.hex();
  }
  pushed.expect_sent({line[150]}, {line[120]});
  pushed.expect_sent({line[249], line[200]}, {});
}

TEST(ReachSelectTest, BlobNoneLeavesOutTheBlobsOutsideButNotOneWanted) {
  const Pushed pushed;
  const auto none = std::vector<protocol::Filter>{filter_of(protocol::Filter::Kind::blob_none)};
  std::set<ObjectId> expected;
  for (const auto& id : pushed.reach(pushed.merged))
    if (pushed.history.store.type(id) != ObjectType::blob) expected.insert(id);
  const auto clone = pushed.select({pushed.merged}, {}, none);
  ASSERT_TRUE(clone);
  EXPECT_EQ(ids_of(clone->listed), expected);
  expected.insert(pushed.blob);
  const auto wanted = pushed.select({pushed.merged, pushed.blob}, {}, none);
  ASSERT_TRUE(wanted);
  EXPECT_EQ(ids_of(wanted->listed), expected);
}

TEST(ReachSelectTest, AnObjectLostAtOrBelowAWantFailsTheFetchNamingIt) {
  const auto refused = [](const Pushed& pushed, const std::vector<ObjectId>& wants, const ObjectId& named) {
    try {
      pushed.select(wants, {});
      ADD_FAILURE() << "sent without " << named.hex();
    } catch (const WalkError& e) {
      EXPECT_NE(std::string(e.what()).find(named.hex()), std::string::npos) << e.what();
    }
  };
  refused(Pushed(), {absent}, absent);
  for (const auto lost : {&Pushed::next, &Pushed::tree, &Pushed::blob}) {
    Pushed pushed;
    pushed.history.store.lose(pushed.*lost);
    refused(pushed, {pushed.next}, pushed.*lost);
  }
}

// An index over packs that lack a commit, or a tree's blob, that its own
// objects name: nothing the client lacks is left out.
TEST(ReachSelectTest, AnIndexedObjectThatNamesOneOutsideLeavesNothingOut) {
  Store store;
  const auto first_blob = store.blob("first");
  const auto first = store.commit(store.tree({{"f", first_blob}}), {}, 1000);
  const auto second_blob = store.blob("second");
  const auto second = store.commit(store.tree({{"f", second_blob}, {"g", first_blob}}), {first}, 1001);
  const auto third = store.commit(store.tree({{"f", store.blob("third")}}), {second}, 1002);
  const auto everything = store.reach(third);
  Store indexed = store;
  for (const auto& id : {first, second_blob}) indexed.forget(id);
  auto midx = std::make_shared<const git::PackIndex>(indexed.midx());
  ReachBuilder builder(midx.get(), midx_name, {third});
  indexed.run(builder);
  ASSERT_TRUE(builder.finished());
  const auto view = std::make_shared<const ReachView>(builder.index(), midx, midx_name);
  ReachSelect selecting(view, {third}, {}, {}, {});
  ASSERT_TRUE(selecting.answers());
  store.run(selecting);
  ASSERT_TRUE(selecting.finished());
  EXPECT_EQ(ids_of(selecting.take().listed), everything);
}

TEST(ReachSelectTest, ASelectionPastTheWalksBoundIsRefusedAsTheWalkRefusesIt) {
  const Indexed indexed;
  const auto& line = indexed.history.line;
  EXPECT_THROW(indexed.select({line[249]}, {}, {}, {}, WalkLimits{10}), WalkError);
  EXPECT_TRUE(indexed.select({line[50]}, {line[50]}, {}, {}, WalkLimits{10}));
  EXPECT_THROW(indexed.select({line[249]}, {line[150]}, {}, {}, WalkLimits{10}), WalkError);
  EXPECT_THROW(ReachSelect(nullptr, {line[249]}, {}, {}, {}), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::repo
