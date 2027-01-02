//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A node's stores filled again (repo/refill.h). On a tree in memory:
//
// - a shard's head leads to each present pack and to the pieces of every
//   candidate of each LFS object, each once; a removed pack is not named;
// - a tree with a node missing leads to nothing: the walk throws.
//
// On three simulated Dagda nodes, one of them emptied:
//
// - a fill brings every object the space names into the node's own stores: the
//   tree's nodes, each kind of index, the packs' pieces and the LFS objects';
//   a second finds them all there and fetches nothing;
// - it makes no claim;
// - each object no node can supply is named, with its store, and a pack whose
//   index is one of them is `unlisted`: never whole;
// - a fetch that says it is done is not believed over the node's own store,
//   and one that throws leaves its object missing, the rest still fetched;
// - the deadline ends a run between two objects, what it left is counted, and
//   running again finishes it; stop() ends one in the same way;
// - a shard never committed to names nothing and is whole; the directory's
//   space, no shard, has its tree fetched;
// - a space not open here, and a deadline already passed, fail on the
//   caller's executor, never inline;
// - it needs its collaborators.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <set>
#include <stdexcept>
#include <utility>

#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/repo/lfs_store.h"
#include "ilmarinen/repo/refill.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::repo {
namespace {

using dagda::contract::RetentionClass;
using dagda::store::ObjectId;
using testing::call;
constexpr auto sha1 = git::ObjectFormat::sha1;

ObjectId object(uint8_t fill) {
  ObjectId out{};
  out.bytes.fill(fill);
  return out;
}

struct ShardInMemory {
  ShardOwner owner;
  dagda::heads::MemoryTreeNodeStore nodes;
  ShardHead head;

  ShardInMemory() {
    NodeId author{};
    author.bytes.fill(1);
    const Dot dot{author, 1}, other{author, 2};
    const auto pack = [&](bool present) {
      PackSlot slot;
      slot.candidates.push_back({present, dot, 1});
      slot.seen[author] = 1;
      return Entry{slot};
    };
    const auto bytes = [](std::vector<uint8_t> fills) {
      LfsValue out;
      out.piece_bytes = 1000;
      out.length = 1000 * fills.size();
      for (const auto fill : fills) out.pieces.push_back(name_of(object(fill)));
      return out;
    };
    LfsSlot lfs;
    lfs.candidates.push_back({bytes({0x21, 0x22}), other, 1});
    lfs.candidates.push_back({bytes({0x23, 0x21}), dot, 1});
    lfs.seen[author] = 2;
    const auto repo = RepoId::random();
    std::map<std::string, Entry> entries;
    entries.emplace(pack_key(repo, object(0x12)), pack(true));
    entries.emplace(pack_key(repo, object(0x11)), pack(true));
    entries.emplace(pack_key(repo, object(0x13)), pack(false));
    entries.emplace(lfs_key(repo, LfsOid{}), Entry{lfs});
    // One deleted with its repository names nothing to fetch.
    LfsSlot gone;
    gone.candidates.push_back({deleted_lfs(), dot, 1});
    gone.seen[author] = 1;
    LfsOid oid{};
    oid.fill(1);
    entries.emplace(lfs_key(repo, oid), Entry{gone});
    head.root = owner.tree().build(entries, nodes);
    head.clock[author] = 2;
  }
};

TEST(RefillNames, AShardLeadsToItsPresentPacksAndItsLfsPiecesEachOnce) {
  ShardInMemory shard;
  const auto got = shard_data(shard.owner.tree(), shard.head, shard.nodes);
  EXPECT_EQ(got.packs, (std::vector<PackId>{object(0x11), object(0x12)}));
  EXPECT_EQ(got.lfs_pieces, (std::vector<ObjectId>{object(0x21), object(0x22), object(0x23)}));
}

TEST(RefillNames, ATreeThatCannotBeReadWholeLeadsToNothing) {
  ShardInMemory shard;
  const dagda::heads::MemoryTreeNodeStore empty;
  EXPECT_ANY_THROW((void)shard_data(shard.owner.tree(), shard.head, empty));
}

class RefillTest : public testing::SimRepositories {
 protected:
  // What one push left: the objects it is known to have named.
  struct Pushed {
    RepoId repo;
    ObjectId index;
    std::set<ObjectId> pieces;
    std::set<ObjectId> lfs;
  };

  // A repository with a pack, a ref, an LFS object of `lfs_pieces` pieces
  // (three by default), and a multi-pack and a reachability index (opaque
  // bytes: a refill reads neither), pushed through node 0, every node at its
  // head and holding its copy of each.
  Pushed push(size_t lfs_pieces = 3) {
    Pushed out{RepoId::random(), {}, {}, {}};
    EXPECT_TRUE(commit(0, {CreateRepo{out.repo, {sha1, "refs/heads/main"}}}).done());
    const auto pack = store_pack(0, out.repo, r.pack);
    const auto lfs = store_lfs(out.repo, lfs_pieces);
    if (!pack || !lfs) return out;
    const auto multi = store_control({1, 2, 3});
    const auto reach = store_control({4, 5, 6});
    const auto pushed = commit(0,
                               {*pack, UpdateRef{out.repo, "refs/heads/main", git::ObjectId::null(sha1), r.c3}, *lfs, SetMultiPackIndex{out.repo, multi},
                                SetReachIndex{out.repo, reach}},
                               true);
    EXPECT_TRUE(pushed.done()) << pushed.why;
    for (size_t i = 0; i < nodes.size(); ++i) converge(i, out.repo);
    out.index = pack->pack;
    out.pieces.insert(pack->extents.begin(), pack->extents.end());
    for (const auto& piece : lfs->bytes.pieces) out.lfs.insert(object_of(piece));
    for (const auto& piece : lfs->data) out.lfs.insert(object_of(piece));
    EXPECT_EQ(out.lfs.size(), lfs->bytes.pieces.size() + lfs->data.size());
    control = {out.index, multi, reach};
    const auto data = data_named(out);
    landed(control, {data.begin(), data.end()});
    return out;
  }

  ObjectId store_control(std::vector<uint8_t> bytes) {
    const auto put = call<IndexWritten>(world, [&](auto executor, auto done) { packs.at(0)->write_index(bytes, deadline, executor, done); });
    EXPECT_TRUE(put && put->finished);
    return put ? put->id : ObjectId{};
  }

  // Bytes of `pieces_of` pieces written through node 0, and the commit that
  // would name them as an LFS object.
  std::optional<AddLfsObject> store_lfs(const RepoId& repo, size_t pieces_of = 3) {
    const auto file = spool / "lfs";
    std::vector<uint8_t> content((pieces_of - 1) * piece_bytes + 500);
    for (size_t i = 0; i < content.size(); ++i) content[i] = static_cast<uint8_t>((i * 131 + i / 1000) & 0xff);
    // Each piece its own object: its index in its first four bytes.
    for (size_t k = 0; k * piece_bytes < content.size(); ++k)
      for (size_t b = 0; b < 4 && k * piece_bytes + b < content.size(); ++b) content[k * piece_bytes + b] = static_cast<uint8_t>(k >> (8 * b));
    files.put(file, content);
    const auto written = call<PiecesWritten>(world, [&](auto executor, auto done) {
      packs.at(0)->write_pieces(files.open(file), content.size(), PackStore::EachPiece{lfs_piece_budget(piece_bytes)}, executor, done);
    });
    files.remove(file);
    if (!written || !written->finished) {
      ADD_FAILURE() << "lfs pieces: " << (written ? written->why : "never answered");
      return std::nullopt;
    }
    const auto named = call<LfsNamed>(world, [&](auto executor, auto done) { name_lfs(packs.at(0), written->bytes, executor, done); });
    if (!named || !named->finished) {
      ADD_FAILURE() << "lfs named: " << (named ? named->why : "never answered");
      return std::nullopt;
    }
    return AddLfsObject{repo, dannan::identity::sha256(content).bytes, named->value, named->data};
  }

  LocalStore control_of(size_t i) {
    return {[this, i](const ObjectId& id) { return stores.api(i).control().has(id); },
            [this, i](const ObjectId& id) { return stores.api(i).control().ensure_local(id); }};
  }
  LocalStore data_of(size_t i) {
    return {[this, i](const ObjectId& id) { return stores.api(i).objects().has(id); },
            [this, i](const ObjectId& id) { return stores.api(i).objects().ensure_local(id); }};
  }
  std::shared_ptr<Refill> refill_on(size_t i, LocalStore control_store, LocalStore data_store, const dannan::contract::TimeSource& source) {
    return std::make_shared<Refill>(*stores.node(i).spaces(), std::make_shared<const ShardOwner>(), repositories.at(i)->spaces(), packs.at(i),
                                    std::move(control_store), std::move(data_store), source, blocking.get_executor());
  }
  std::shared_ptr<Refill> refill_on(size_t i) { return refill_on(i, control_of(i), data_of(i), time); }

  RefillReport fill(const std::shared_ptr<Refill>& refill, const dagda::heads::SpaceId& space) {
    const auto got = call<RefillReport>(world, [&](auto executor, auto done) { refill->fill(space, deadline, executor, done); });
    EXPECT_TRUE(got) << "never answered";
    const auto out = got.value_or(RefillReport{});
    EXPECT_EQ(out.named, out.held + out.fetched + out.missing.size() + out.unvisited);
    return out;
  }

  // Every CONTROL object the push's shard names, read at node `i`, which must hold the whole tree:
  // node 0, which pushed. Another may be at the head before it has every node.
  std::set<ObjectId> control_named(size_t i, const Pushed& pushed) {
    auto* held = stores.node(i).spaces()->find(repositories.at(i)->space_of(pushed.repo));
    const auto view = held->current();
    const ShardOwner owner;
    std::set<ObjectId> out;
    for (const auto& [dot, ids] : shard_names(owner.tree(), ShardOwner::head_of(view->state), *held->reader())) out.insert(ids.begin(), ids.end());
    for (const auto& id : control) EXPECT_TRUE(out.contains(id));
    return out;
  }
  static std::set<ObjectId> data_named(const Pushed& pushed) {
    auto out = pushed.pieces;
    out.insert(pushed.lfs.begin(), pushed.lfs.end());
    return out;
  }

  // Both of node `i`'s stores without `ids`, as its own stores answer.
  void lose(size_t i, const std::set<ObjectId>& ids) {
    for (const auto& id : ids) {
      (void)stores.node(i).control().remove(id);
      (void)stores.node(i).data().remove(id);
      ASSERT_FALSE(stores.api(i).control().has(id));
      ASSERT_FALSE(stores.api(i).objects().has(id));
    }
  }
  std::set<ObjectId> absent(size_t i, const std::set<ObjectId>& ids, bool data) {
    std::set<ObjectId> out;
    for (const auto& id : ids)
      if (!(data ? stores.api(i).objects().has(id) : stores.api(i).control().has(id))) out.insert(id);
    return out;
  }

  testing::StoredRepository r;
  std::vector<ObjectId> control;
};

TEST_F(RefillTest, AnEmptiedNodeHoldsEveryObjectTheShardNamesAndASecondFillFetchesNothing) {
  const auto pushed = push();
  const auto space = repositories.at(1)->space_of(pushed.repo);
  const auto named_control = control_named(0, pushed);
  const auto named_data = data_named(pushed);
  ASSERT_GT(named_control.size(), control.size()) << "the tree's nodes are named too";
  // The push's own claims come first, so that none is on its way; then they are gone as if never
  // made, and any claim found after the fill would be the fill's. A commit claims its CONTROL
  // objects on every node, and each DATA object before them on the first two that hold it: node 1
  // need not be one of those, so the CONTROL claims' arrival says the DATA claims are done.
  auto& claims = stores.node(1).claims();
  ASSERT_TRUE(dagda::test::run_paced(
      world,
      [&] {
        return std::all_of(named_control.begin(), named_control.end(),
                           [&](const ObjectId& id) { return stores.api(1).claims().retained(RetentionClass::control, id); });
      },
      std::chrono::seconds(20)))
      << "the push's CONTROL claims never reached the node";
  for (const auto& id : named_data) {
    size_t claimed = 0;
    for (size_t i = 0; i < nodes.size(); ++i) claimed += stores.api(i).claims().retained(RetentionClass::data, id);
    EXPECT_GE(claimed, 2u) << dagda::store::to_string(id);
  }
  for (const auto type : {RetentionClass::control, RetentionClass::data}) {
    for (const auto& id : claims.retained_ids(type)) {
      dagda::contract::RetentionClock all;
      for (const auto& [origin, sequence] : claims.claims(type, id).adds) all[origin] = std::max(all[origin], sequence);
      (void)claims.release_observed(type, {id}, all);
    }
    (void)claims.prune_unclaimed(type, [](const ObjectId&) { return false; }, 1 << 20);
    ASSERT_TRUE(claims.retained_ids(type).empty());
  }
  ASSERT_NO_FATAL_FAILURE(lose(1, named_control));
  ASSERT_NO_FATAL_FAILURE(lose(1, named_data));

  const auto first = fill(refill_on(1), space);
  EXPECT_TRUE(first.whole()) << first.why;
  EXPECT_EQ(first.named, named_control.size() + named_data.size());
  EXPECT_GE(first.fetched, control.size() + named_data.size());
  EXPECT_TRUE(absent(1, named_control, false).empty());
  EXPECT_TRUE(absent(1, named_data, true).empty());
  EXPECT_TRUE(claims.retained_ids(RetentionClass::control).empty()) << "a refill makes no claim";
  EXPECT_TRUE(claims.retained_ids(RetentionClass::data).empty()) << "a refill makes no claim";
  const auto view = stores.node(1).spaces()->find(space)->current();
  ASSERT_TRUE(view);
  EXPECT_EQ(first.at, (dagda::heads::HeadIdentity{view->generation, view->hash}));

  const auto second = fill(refill_on(1), space);
  EXPECT_TRUE(second.whole()) << second.why;
  EXPECT_EQ(second.held, second.named);
  EXPECT_EQ(second.fetched, 0u);
}

// A manifest's data pieces are named through its name list, which the
// refill reads, so an emptied node fetches them with the rest.
//
// Disabled until Dagda answers, then re-enabled unchanged: the push's
// settle (landed()) fails first, the simulated store replicating about five
// DATA copies a second, one queued, so 8194 pieces do not land in
// landing_ms. Whether that is the sim's pacing or the store's is Dagda's.
TEST_F(RefillTest, DISABLED_AManifestsDataPiecesAreFetchedThroughItsNameList) {
  const auto pushed = push(lfs_pieces_max + 2);
  ASSERT_GT(pushed.lfs.size(), lfs_pieces_max + 2);
  const auto space = repositories.at(1)->space_of(pushed.repo);
  const auto named_data = data_named(pushed);
  ASSERT_NO_FATAL_FAILURE(lose(1, named_data));
  const auto filled = fill(refill_on(1), space);
  EXPECT_TRUE(filled.whole()) << filled.why;
  EXPECT_EQ(filled.named, control_named(0, pushed).size() + named_data.size());
  EXPECT_TRUE(absent(1, named_data, true).empty());
}

TEST_F(RefillTest, WhatNoNodeCanSupplyIsNamedAndTheRestIsFetched) {
  const auto pushed = push();
  const auto space = repositories.at(1)->space_of(pushed.repo);
  const auto lost = *pushed.lfs.begin();
  const auto all = data_named(pushed);
  ASSERT_NO_FATAL_FAILURE(lose(1, all));
  for (size_t i = 0; i < nodes.size(); ++i) ASSERT_NO_FATAL_FAILURE(lose(i, {lost}));
  const auto got = fill(refill_on(1), space);
  EXPECT_TRUE(got.finished) << got.why;
  EXPECT_FALSE(got.whole());
  EXPECT_EQ(got.missing, (std::vector<MissingObject>{{lost, StoreClass::data}}));
  EXPECT_TRUE(got.unlisted.empty());
  EXPECT_EQ(absent(1, all, true), std::set<ObjectId>{lost});
}

TEST_F(RefillTest, APackWhoseIndexNoNodeHoldsIsMissingAndItsPiecesUnlisted) {
  const auto pushed = push();
  const auto space = repositories.at(1)->space_of(pushed.repo);
  const auto known = control_named(0, pushed).size() + pushed.lfs.size();
  for (size_t i = 0; i < nodes.size(); ++i) ASSERT_NO_FATAL_FAILURE(lose(i, {pushed.index}));
  const auto got = fill(refill_on(1), space);
  EXPECT_TRUE(got.finished) << got.why;
  EXPECT_FALSE(got.whole());
  EXPECT_EQ(got.missing, (std::vector<MissingObject>{{pushed.index, StoreClass::control}}));
  EXPECT_EQ(got.unlisted, std::vector<PackId>{pushed.index});
  EXPECT_EQ(got.named, known);
}

TEST_F(RefillTest, OnlyTheNodesOwnStoreSaysAnObjectIsHere) {
  const auto pushed = push();
  const auto space = repositories.at(1)->space_of(pushed.repo);
  // The one that throws comes first, so `why` is its.
  const auto throwing = *pushed.lfs.begin(), lying = *pushed.lfs.rbegin();
  ASSERT_NO_FATAL_FAILURE(lose(1, data_named(pushed)));
  auto data = data_of(1);
  data.ensure = [real = data.ensure, lying, throwing](const ObjectId& id) {
    if (id == throwing) throw std::runtime_error("the disk refused it");
    return id == lying || real(id);
  };
  const auto got = fill(refill_on(1, control_of(1), data, time), space);
  EXPECT_TRUE(got.finished);
  EXPECT_FALSE(got.whole());
  EXPECT_EQ(got.missing, (std::vector<MissingObject>{{throwing, StoreClass::data}, {lying, StoreClass::data}}));
  EXPECT_NE(got.why.find("the disk refused it"), std::string::npos) << got.why;
  EXPECT_EQ(absent(1, data_named(pushed), true), (std::set<ObjectId>{lying, throwing}));
}

TEST_F(RefillTest, TheDeadlineEndsItBetweenObjectsAndAnotherRunFinishes) {
  const auto pushed = push();
  const auto space = repositories.at(1)->space_of(pushed.repo);
  ASSERT_NO_FATAL_FAILURE(lose(1, data_named(pushed)));
  const auto stepped = std::make_shared<dannan::test::SteppedTime>();
  auto data = data_of(1);
  const auto fetches = std::make_shared<std::atomic<size_t>>(0);
  data.ensure = [real = data.ensure, stepped, fetches](const ObjectId& id) {
    const bool here = real(id);
    if (++*fetches == 2) stepped->advance(deadline);
    return here;
  };
  const auto cut = fill(refill_on(1, control_of(1), data, *stepped), space);
  EXPECT_FALSE(cut.finished);
  EXPECT_FALSE(cut.whole());
  EXPECT_FALSE(cut.why.empty());
  EXPECT_EQ(fetches->load(), 2u);
  EXPECT_EQ(cut.fetched, 2u);
  EXPECT_EQ(cut.unvisited, data_named(pushed).size() - 2);
  EXPECT_TRUE(cut.missing.empty());

  const auto rest = fill(refill_on(1), space);
  EXPECT_TRUE(rest.whole()) << rest.why;
  EXPECT_EQ(rest.fetched, cut.unvisited);
}

TEST_F(RefillTest, StopEndsARunBetweenObjectsAndEveryLaterOne) {
  const auto pushed = push();
  const auto space = repositories.at(1)->space_of(pushed.repo);
  ASSERT_NO_FATAL_FAILURE(lose(1, data_named(pushed)));
  const auto refill = std::make_shared<std::weak_ptr<Refill>>();
  auto data = data_of(1);
  data.ensure = [real = data.ensure, refill](const ObjectId& id) {
    const bool here = real(id);
    if (const auto running = refill->lock()) running->stop();
    return here;
  };
  const auto stopped = refill_on(1, control_of(1), data, time);
  *refill = stopped;
  const auto cut = fill(stopped, space);
  EXPECT_FALSE(cut.finished);
  EXPECT_EQ(cut.fetched, 1u);
  EXPECT_EQ(cut.unvisited, data_named(pushed).size() - 1);
  EXPECT_NE(cut.why.find("stopping"), std::string::npos) << cut.why;
  const auto later = fill(stopped, space);
  EXPECT_FALSE(later.finished);
  EXPECT_EQ(later.named, 0u);
}

TEST_F(RefillTest, AShardNeverCommittedToNamesNothingAndIsWhole) {
  for (const auto& space : repositories.at(0)->spaces()) {
    const auto got = fill(refill_on(0), space);
    EXPECT_TRUE(got.whole()) << got.why;
    EXPECT_EQ(got.named, 0u);
  }
}

TEST_F(RefillTest, TheDirectorysTreeIsFetchedThoughItIsNoShard) {
  std::vector<std::shared_ptr<const directory::Directory>> directories;
  for (size_t i = 0; i < 2; ++i) {
    auto opened = std::make_shared<std::optional<std::shared_ptr<const directory::Directory>>>();
    directory::Directory::open(registers(i), time, deadline, world.io.get_executor(),
                               [opened](std::shared_ptr<const directory::Directory> got, std::string) { *opened = std::move(got); });
    ASSERT_TRUE(dagda::test::run_paced(world, [&] { return opened->has_value(); }));
    ASSERT_TRUE(**opened);
    directories.push_back(**opened);
  }
  const auto space = directories[0]->space();
  const auto written =
      call<directory::Written>(world, [&](auto executor, auto done) { directories[0]->set_shards(directory::Shards{shards}, deadline, executor, done); });
  ASSERT_TRUE(written && written->done());
  (void)call<dagda::HeadReadEvidence>(
      world, [&](auto executor, auto done) { stores.api(1).heads().read(space, dagda::HeadRead::converged, deadline, executor, done); });
  auto* held = stores.node(1).spaces()->find(space);
  const auto view = held->current();
  ASSERT_TRUE(view);
  std::vector<ObjectId> tree;
  const auto fields = held->fields(*view);
  ASSERT_TRUE(fields.root && held->spec().tree);
  // Read where it was written: this node may not hold every node of it yet.
  held->spec().tree->collect_nodes(*fields.root, *stores.node(0).spaces()->find(space)->reader(), tree);
  const std::set<ObjectId> named(tree.begin(), tree.end());
  ASSERT_FALSE(named.empty());
  ASSERT_NO_FATAL_FAILURE(lose(1, named));
  const auto got = fill(refill_on(1), space);
  EXPECT_TRUE(got.whole()) << got.why;
  EXPECT_EQ(got.named, named.size());
  EXPECT_TRUE(absent(1, named, false).empty());
}

TEST_F(RefillTest, ASpaceNotOpenAndADeadlinePassedFailOnTheCallersExecutorNeverInline) {
  const auto pushed = push();
  const auto refill = refill_on(0);
  const auto unknown = fill(refill, dagda::heads::SpaceId{});
  EXPECT_FALSE(unknown.finished);
  EXPECT_FALSE(unknown.why.empty());

  auto result = std::make_shared<std::optional<RefillReport>>();
  refill->fill(repositories.at(0)->space_of(pushed.repo), std::chrono::milliseconds(0), world.io.get_executor(),
               [result](RefillReport got) { *result = std::move(got); });
  EXPECT_FALSE(result->has_value());
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return result->has_value(); }));
  EXPECT_FALSE((*result)->finished);
  EXPECT_FALSE((*result)->whole());
  EXPECT_FALSE((*result)->why.empty());
}

TEST_F(RefillTest, ItNeedsItsCollaborators) {
  auto& spaces = *stores.node(0).spaces();
  const auto owner = std::make_shared<const ShardOwner>();
  const auto executor = blocking.get_executor();
  const auto control_store = control_of(0), data_store = data_of(0);
  EXPECT_THROW(Refill(spaces, nullptr, {}, packs[0], control_store, data_store, time, executor), std::invalid_argument);
  EXPECT_THROW(Refill(spaces, owner, {}, nullptr, control_store, data_store, time, executor), std::invalid_argument);
  EXPECT_THROW(Refill(spaces, owner, {}, packs[0], {{}, control_store.ensure}, data_store, time, executor), std::invalid_argument);
  EXPECT_THROW(Refill(spaces, owner, {}, packs[0], control_store, {data_store.has, {}}, time, executor), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::repo
