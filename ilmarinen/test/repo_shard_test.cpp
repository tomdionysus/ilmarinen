//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The repository shard space's owner (design, sections 4.2 and 4.3), driven
// as Dagda drives it, over an in-memory node store: a repository is made
// once; a push moves refs with git's compare-and-swap against the parent it
// commits on, a stale one refused, all or nothing when atomic; a push to no
// repository, or with ids of another format, is refused. Two pushes made
// apart fold into a conflicted ref, the same whichever head is primary, and
// a later push resolves it. Every commit's delta replays to its state, and
// so does the merge's. A deleted ref is dropped once older than the window.
// A pack added names its index and extents for the commit's claims, and a
// repack's multi-pack index is named and claimed with the packs it changes.
// An LFS object stored names its pieces for the commit's claims (design
// 4.7), only in a repository that exists, and only when its pieces are what
// its length takes.
//
// HEAD moves to a branch that exists. A repository deleted is gone to every
// operation, also when its HEAD was moved on the other side of a split, and
// its keys are then purged by deletions the merge keeps
// (TODO/2026-12-14-ilm.md, "Changing and deleting a repository").

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ilmarinen/repo/shard.h"

namespace ilmarinen::repo {
namespace {

using dagda::heads::MemoryTreeNodeStore;
using dagda::heads::State;

NodeId author(uint8_t n) {
  NodeId id;
  id.bytes.fill(n);
  return id;
}

git::ObjectId commit(uint8_t n) {
  std::array<uint8_t, 20> raw{};
  raw.fill(n);
  return *git::ObjectId::from_raw(git::ObjectFormat::sha1, raw);
}

const git::ObjectId null = git::ObjectId::null(git::ObjectFormat::sha1);

RepoId a_repo(uint8_t n = 1) {
  RepoId repo;
  repo.bytes.fill(n);
  return repo;
}

struct Committed {
  State state;
  dagda::heads::Introduced introduced;
};

class RepoShardTest : public ::testing::Test {
 protected:
  RepoShardTest() : founded(owner.spec(0).founding(store)) {}

  // One attempt, in Dagda's order (Mutation's comment), then the delta
  // replayed on the parent, which must reach the same state.
  Committed attempt(const State& parent, std::vector<Operation> operations, Dot dot, int64_t now_ns = 1000, bool atomic = false,
                    std::shared_ptr<Outcomes> outcomes = nullptr) {
    auto mutation = owner.mutation(std::move(operations), atomic, outcomes)(parent);
    const dagda::heads::Record record;
    const auto fields = owner.codec()->head_fields(parent);
    const std::optional<dagda::heads::ExternalIdentity> identity;
    const dagda::heads::TreePause pause;
    const dagda::heads::MutationContext context{record, parent, fields, dagda::heads::Dot{dot.author, dot.sequence}, identity, store, store, now_ns, pause};
    mutation->edit(context);
    mutation->stamp(context);
    mutation->advance_clock(context);
    mutation->apply(context);
    Committed out{mutation->state(), mutation->introduced(context)};
    const auto replayed = owner.codec()->apply_delta(parent, mutation->delta(), &store);
    EXPECT_EQ(ShardOwner::head_of(replayed), ShardOwner::head_of(out.state));
    return out;
  }

  State commit_ops(const State& parent, std::vector<Operation> operations, Dot dot, int64_t now_ns = 1000) {
    return attempt(parent, std::move(operations), dot, now_ns).state;
  }

  // Dagda's fold of two heads, `primary` first; the merge's delta replays on
  // the primary to the merged state.
  dagda::heads::Merge::Result fold(const State& primary, const State& secondary) {
    dagda::heads::Record first;
    first.hash.bytes.fill(1);
    dagda::heads::Record second;
    second.hash.bytes.fill(2);
    const dagda::heads::TreePause pause;
    const dagda::heads::MergeHeads heads{first, second, primary, secondary, store, store, pause};
    auto result = owner.merge()->merge(std::nullopt, heads);
    EXPECT_EQ(result.why, "");
    if (result.state && !result.delta.empty()) {
      const auto replayed = owner.codec()->apply_delta(primary, result.delta, &store);
      EXPECT_EQ(ShardOwner::head_of(replayed), ShardOwner::head_of(result.state));
    }
    return result;
  }

  std::optional<Entry> read(const State& state, const std::string& key) { return owner.tree().lookup(*ShardOwner::head_of(state).root, key, store); }

  std::optional<RefSlot> ref(const State& state, const std::string& name, const RepoId& repo = a_repo()) {
    const auto entry = read(state, ref_key(repo, name));
    if (!entry) return std::nullopt;
    return std::get<RefSlot>(entry->slot);
  }

  // A repository made, with main at commit 1.
  State made() {
    const auto created = commit_ops(founded, {CreateRepo{a_repo(), {git::ObjectFormat::sha1, "refs/heads/main"}}}, {author(1), 1});
    return commit_ops(created, {UpdateRef{a_repo(), "refs/heads/main", null, commit(1)}}, {author(1), 2});
  }

  ShardOwner owner;
  MemoryTreeNodeStore store;
  State founded;
};

TEST_F(RepoShardTest, AFoundedShardHoldsNoRepository) {
  EXPECT_EQ(ShardOwner::head_of(founded).floor, 1u);
  ASSERT_TRUE(ShardOwner::head_of(founded).root);
  EXPECT_FALSE(read(founded, meta_key(a_repo())));
}

TEST_F(RepoShardTest, ARepositoryIsMadeOnceAndAPushMovesItsRefs) {
  const auto state = made();
  const auto meta = read(state, meta_key(a_repo()));
  ASSERT_TRUE(meta);
  EXPECT_EQ(std::get<MetaSlot>(meta->slot).candidates.front().value.head, "refs/heads/main");
  EXPECT_EQ(values(*ref(state, "refs/heads/main")), std::vector<RefValue>{commit(1)});

  const auto moved = commit_ops(state, {UpdateRef{a_repo(), "refs/heads/main", commit(1), commit(2)}}, {author(1), 3});
  EXPECT_EQ(values(*ref(moved, "refs/heads/main")), std::vector<RefValue>{commit(2)});

  auto outcomes = std::make_shared<Outcomes>();
  EXPECT_THROW((void)attempt(moved, {CreateRepo{a_repo(), {git::ObjectFormat::sha1, "refs/heads/main"}}}, {author(1), 4}, 1000, false, outcomes), Refused);
  EXPECT_EQ(outcomes->outcomes, std::vector<Outcome>{Outcome::exists});
}

TEST_F(RepoShardTest, AStalePushIsRefusedAndTheRestCommits) {
  const auto state = made();
  auto outcomes = std::make_shared<Outcomes>();
  const auto pushed = attempt(state, {UpdateRef{a_repo(), "refs/heads/main", commit(2), commit(3)}, UpdateRef{a_repo(), "refs/heads/dev", null, commit(4)}},
                              {author(1), 3}, 1000, false, outcomes)
                          .state;
  EXPECT_EQ(outcomes->outcomes, (std::vector<Outcome>{Outcome::stale, Outcome::done}));
  EXPECT_EQ(values(*ref(pushed, "refs/heads/main")), std::vector<RefValue>{commit(1)});
  EXPECT_EQ(values(*ref(pushed, "refs/heads/dev")), std::vector<RefValue>{commit(4)});

  // Atomic: nothing.
  EXPECT_THROW((void)attempt(state, {UpdateRef{a_repo(), "refs/heads/main", commit(2), commit(3)}, UpdateRef{a_repo(), "refs/heads/dev", null, commit(4)}},
                             {author(1), 3}, 1000, true, outcomes),
               Refused);
  EXPECT_EQ(outcomes->outcomes, (std::vector<Outcome>{Outcome::stale, Outcome::done}));

  // Forced, the compare is skipped.
  const auto forced = commit_ops(state, {UpdateRef{a_repo(), "refs/heads/main", commit(2), commit(3), true}}, {author(1), 3});
  EXPECT_EQ(values(*ref(forced, "refs/heads/main")), std::vector<RefValue>{commit(3)});
}

TEST_F(RepoShardTest, APushToNoRepositoryOrOfAnotherFormatIsRefused) {
  const auto state = made();
  auto outcomes = std::make_shared<Outcomes>();
  EXPECT_THROW((void)attempt(state, {UpdateRef{a_repo(2), "refs/heads/main", null, commit(1)}}, {author(1), 3}, 1000, false, outcomes), Refused);
  EXPECT_EQ(outcomes->outcomes, std::vector<Outcome>{Outcome::missing});
  EXPECT_TRUE(outcomes->refused);

  std::array<uint8_t, 32> wide{};
  wide.fill(9);
  const auto id = *git::ObjectId::from_raw(git::ObjectFormat::sha256, wide);
  EXPECT_THROW(
      (void)attempt(state, {UpdateRef{a_repo(), "refs/heads/wide", git::ObjectId::null(git::ObjectFormat::sha256), id}}, {author(1), 3}, 1000, false, outcomes),
      Refused);
  EXPECT_EQ(outcomes->outcomes, std::vector<Outcome>{Outcome::format});
}

TEST_F(RepoShardTest, TwoPushesApartFoldIntoAConflictedRefThatAPushResolves) {
  const auto base = made();
  const auto left = commit_ops(base, {UpdateRef{a_repo(), "refs/heads/main", commit(1), commit(2)}}, {author(2), 1}, 3000);
  const auto right = commit_ops(base, {UpdateRef{a_repo(), "refs/heads/main", commit(1), commit(3)}}, {author(3), 1}, 2000);

  const auto one = fold(left, right);
  const auto other = fold(right, left);
  ASSERT_TRUE(one.state && other.state);
  EXPECT_EQ(one.conflicts_created, 1u);
  EXPECT_EQ(ShardOwner::head_of(one.state).root, ShardOwner::head_of(other.state).root);
  const auto conflicted_ref = *ref(one.state, "refs/heads/main");
  ASSERT_TRUE(conflicted(conflicted_ref));
  // The highest stamp first.
  EXPECT_EQ(values(conflicted_ref), (std::vector<RefValue>{commit(2), commit(3)}));
  // The clocks joined, and the secondary named.
  EXPECT_EQ(ShardOwner::head_of(one.state).clock.at(author(2)), 1u);
  EXPECT_EQ(ShardOwner::head_of(one.state).clock.at(author(3)), 1u);
  EXPECT_EQ(ShardOwner::head_of(one.state).merge_parents.size(), 1u);

  // A push whose old value is one of the candidates resolves it.
  const auto resolved = commit_ops(one.state, {UpdateRef{a_repo(), "refs/heads/main", commit(3), commit(4)}}, {author(2), 2}, 4000);
  EXPECT_FALSE(conflicted(*ref(resolved, "refs/heads/main")));
  EXPECT_EQ(values(*ref(resolved, "refs/heads/main")), std::vector<RefValue>{commit(4)});
  // It supersedes the conflict wherever it is still held, and a side that
  // holds only one candidate it saw.
  const auto over_conflict = fold(one.state, resolved);
  EXPECT_EQ(over_conflict.conflicts_superseded, 1u);
  EXPECT_EQ(values(*ref(over_conflict.state, "refs/heads/main")), std::vector<RefValue>{commit(4)});
  const auto over_side = fold(right, resolved);
  EXPECT_EQ(values(*ref(over_side.state, "refs/heads/main")), std::vector<RefValue>{commit(4)});
}

TEST_F(RepoShardTest, APushOnOneSideFoldsWithoutConflict) {
  const auto base = made();
  const auto left = commit_ops(base, {UpdateRef{a_repo(), "refs/heads/main", commit(1), commit(2)}}, {author(2), 1});
  const auto right = commit_ops(base, {UpdateRef{a_repo(), "refs/heads/dev", null, commit(5)}}, {author(3), 1});
  const auto merged = fold(left, right);
  EXPECT_EQ(merged.conflicts_created, 0u);
  EXPECT_EQ(values(*ref(merged.state, "refs/heads/main")), std::vector<RefValue>{commit(2)});
  EXPECT_EQ(values(*ref(merged.state, "refs/heads/dev")), std::vector<RefValue>{commit(5)});
}

TEST_F(RepoShardTest, APackAddedNamesItsIndexAndExtentsForTheClaims) {
  const auto base = made();
  PackId pack{};
  pack.bytes.fill(0x70);
  dagda::store::ObjectId extent{};
  extent.bytes.fill(0x71);
  const auto added = attempt(base, {AddPack{a_repo(), pack, {extent}}}, {author(1), 3});
  EXPECT_EQ(added.introduced.control, std::vector<dagda::store::ObjectId>{pack});
  EXPECT_EQ(added.introduced.data, std::vector<dagda::store::ObjectId>{extent});
  EXPECT_EQ(added.introduced.brought, std::vector<dagda::store::ObjectId>{extent});
  EXPECT_TRUE(present(std::get<PackSlot>(read(added.state, pack_key(a_repo(), pack))->slot)));

  const auto removed = commit_ops(added.state, {RemovePack{a_repo(), pack}}, {author(1), 4});
  EXPECT_FALSE(present(std::get<PackSlot>(read(removed, pack_key(a_repo(), pack))->slot)));
  // Removing a pack the repository does not hold writes nothing.
  PackId other{};
  other.bytes.fill(0x72);
  EXPECT_THROW((void)attempt(removed, {RemovePack{a_repo(), other}}, {author(1), 5}), Refused);
}

TEST_F(RepoShardTest, AnLfsObjectStoredNamesItsPiecesForTheClaims) {
  LfsOid oid{};
  oid.fill(0x40);
  git::PackName piece{};
  piece.fill(0x41);
  const LfsValue bytes{10, 8, {piece, piece}};
  auto outcomes = std::make_shared<Outcomes>();
  EXPECT_THROW((void)attempt(founded, {AddLfsObject{a_repo(), oid, bytes}}, {author(1), 1}, 1000, false, outcomes), Refused);
  EXPECT_EQ(outcomes->outcomes, std::vector<Outcome>{Outcome::missing});

  const auto base = made();
  const auto added = attempt(base, {AddLfsObject{a_repo(), oid, bytes}}, {author(1), 3});
  dagda::store::ObjectId object{};
  object.bytes.fill(0x41);
  EXPECT_TRUE(added.introduced.control.empty());
  EXPECT_EQ(added.introduced.data, (std::vector<dagda::store::ObjectId>{object, object}));
  EXPECT_EQ(added.introduced.brought, (std::vector<dagda::store::ObjectId>{object, object}));
  EXPECT_EQ(values(std::get<LfsSlot>(read(added.state, lfs_key(a_repo(), oid))->slot)), std::vector<LfsValue>{bytes});

  // An object of length zero has no pieces and claims nothing.
  LfsOid empty{};
  empty.fill(0x42);
  const auto nothing = attempt(added.state, {AddLfsObject{a_repo(), empty, {}}}, {author(1), 4});
  EXPECT_TRUE(nothing.introduced.data.empty());
  EXPECT_TRUE(read(nothing.state, lfs_key(a_repo(), empty)));

  // Pieces that are not what the length takes are refused before any commit.
  EXPECT_THROW((void)owner.mutation({AddLfsObject{a_repo(), oid, {10, 8, {piece}}}}, false), std::invalid_argument);
}

// Tom, 2027-01-01: the op carries a manifest's data pieces, so the commit
// claims them with its name list's and the collector never takes them.
TEST_F(RepoShardTest, AManifestClaimsItsNameListAndEveryDataPiece) {
  LfsOid oid{};
  oid.fill(0x48);
  const uint64_t count = lfs_pieces_max + 1;
  LfsValue bytes;
  bytes.length = count * 1024;
  bytes.piece_bytes = 1024;
  bytes.manifest = true;
  git::PackName name{};
  name.fill(0x49);
  bytes.pieces.assign((count * 32 + 1023) / 1024, name);
  git::PackName data{};
  data.fill(0x4a);
  const std::vector<git::PackName> pieces(count, data);

  const auto added = attempt(made(), {AddLfsObject{a_repo(), oid, bytes, pieces}}, {author(1), 3});
  dagda::store::ObjectId name_object{};
  name_object.bytes.fill(0x49);
  dagda::store::ObjectId data_object{};
  data_object.bytes.fill(0x4a);
  std::vector<dagda::store::ObjectId> claimed(bytes.pieces.size(), name_object);
  claimed.insert(claimed.end(), count, data_object);
  EXPECT_EQ(added.introduced.data, claimed);
  EXPECT_EQ(added.introduced.brought, claimed);
  // The entry names the name list alone; the data pieces are read through it.
  EXPECT_EQ(values(std::get<LfsSlot>(read(added.state, lfs_key(a_repo(), oid))->slot)), std::vector<LfsValue>{bytes});

  // Data pieces other than the manifest's count, or any beside an inline
  // value, are refused before any commit.
  EXPECT_THROW((void)owner.mutation({AddLfsObject{a_repo(), oid, bytes, std::vector<git::PackName>(count - 1, data)}}, false), std::invalid_argument);
  EXPECT_THROW((void)owner.mutation({AddLfsObject{a_repo(), oid, LfsValue{10, 8, {data, data}}, {data}}}, false), std::invalid_argument);
}

TEST_F(RepoShardTest, ARepackNamesItsMultiPackIndexAndPackInOneCommit) {
  PackId midx{};
  midx.bytes.fill(0x60);
  // No repository, no index.
  auto outcomes = std::make_shared<Outcomes>();
  EXPECT_THROW((void)attempt(founded, {SetMultiPackIndex{a_repo(), midx}}, {author(1), 1}, 1000, false, outcomes), Refused);
  EXPECT_EQ(outcomes->outcomes, std::vector<Outcome>{Outcome::missing});
  EXPECT_TRUE(outcomes->refused);

  // A repack: the new pack and the index over it named, the old pack
  // withdrawn, all or nothing; the index is claimed as the pack's is.
  const auto base = made();
  PackId old_pack{};
  old_pack.bytes.fill(0x61);
  PackId new_pack{};
  new_pack.bytes.fill(0x62);
  const auto before = commit_ops(base, {AddPack{a_repo(), old_pack, {}}}, {author(1), 3});
  const auto repacked =
      attempt(before, {AddPack{a_repo(), new_pack, {}}, SetMultiPackIndex{a_repo(), midx}, RemovePack{a_repo(), old_pack}}, {author(1), 4}, 1000, true);
  EXPECT_EQ(repacked.introduced.control, (std::vector<dagda::store::ObjectId>{new_pack, midx}));
  EXPECT_TRUE(repacked.introduced.data.empty());
  EXPECT_EQ(values(std::get<MidxSlot>(read(repacked.state, midx_key(a_repo()))->slot)), std::vector<PackId>{midx});
  EXPECT_TRUE(present(std::get<PackSlot>(read(repacked.state, pack_key(a_repo(), new_pack))->slot)));
  EXPECT_FALSE(present(std::get<PackSlot>(read(repacked.state, pack_key(a_repo(), old_pack))->slot)));
}

TEST_F(RepoShardTest, ABuildNamesItsMultiPackIndexAndReachabilityIndexInOneCommit) {
  // Design 4.5: the build names the multi-pack index and the reachability
  // index in one commit, each claimed as a control object.
  PackId midx{};
  midx.bytes.fill(0x63);
  PackId reach{};
  reach.bytes.fill(0x64);
  auto outcomes = std::make_shared<Outcomes>();
  EXPECT_THROW((void)attempt(founded, {SetReachIndex{a_repo(), reach}}, {author(1), 1}, 1000, false, outcomes), Refused);
  EXPECT_EQ(outcomes->outcomes, std::vector<Outcome>{Outcome::missing});

  const auto built = attempt(made(), {SetMultiPackIndex{a_repo(), midx}, SetReachIndex{a_repo(), reach}}, {author(1), 3}, 1000, true);
  EXPECT_EQ(built.introduced.control, (std::vector<dagda::store::ObjectId>{midx, reach}));
  EXPECT_TRUE(built.introduced.data.empty());
  EXPECT_EQ(values(std::get<MidxSlot>(read(built.state, midx_key(a_repo()))->slot)), std::vector<PackId>{midx});
  EXPECT_EQ(values(std::get<ReachSlot>(read(built.state, reach_key(a_repo()))->slot)), std::vector<ReachValue>{ReachValue{reach}});
}

TEST_F(RepoShardTest, ADeletedRefIsDroppedOnceOlderThanTheWindow) {
  const auto base = made();
  const auto deleted_ref = commit_ops(base, {UpdateRef{a_repo(), "refs/heads/main", commit(1), null}}, {author(1), 3}, 0);
  EXPECT_TRUE(deleted(*ref(deleted_ref, "refs/heads/main")));
  const auto early = commit_ops(deleted_ref, {UpdateRef{a_repo(), "refs/heads/a", null, commit(2)}}, {author(1), 4}, deletion_window_ns);
  EXPECT_TRUE(ref(early, "refs/heads/main"));
  const auto late = commit_ops(early, {UpdateRef{a_repo(), "refs/heads/b", null, commit(2)}}, {author(1), 5}, deletion_window_ns + 1);
  EXPECT_FALSE(ref(late, "refs/heads/main"));
  EXPECT_TRUE(ref(late, "refs/heads/a"));
}

TEST_F(RepoShardTest, HeadMovesToABranchThatExists) {
  const auto head = [&](const State& state) { return std::get<MetaSlot>(read(state, meta_key(a_repo()))->slot).candidates.front().value.head; };
  auto outcomes = std::make_shared<Outcomes>();
  const auto refused = [&](const State& state, const std::string& name, uint64_t sequence) {
    EXPECT_THROW((void)attempt(state, {SetHead{a_repo(), name}}, {author(1), sequence}, 1000, false, outcomes), Refused);
    return outcomes->outcomes;
  };
  EXPECT_EQ(refused(founded, "refs/heads/dev", 1), std::vector<Outcome>{Outcome::missing});

  // With no ref yet, HEAD names the branch the first push will make.
  const auto empty = commit_ops(founded, {CreateRepo{a_repo(), {git::ObjectFormat::sha1, "refs/heads/main"}}}, {author(1), 1});
  EXPECT_EQ(head(commit_ops(empty, {SetHead{a_repo(), "refs/heads/trunk"}}, {author(1), 2})), "refs/heads/trunk");

  const auto state = made();
  EXPECT_EQ(refused(state, "refs/heads/dev", 3), std::vector<Outcome>{Outcome::no_ref});
  const auto pushed = commit_ops(state, {UpdateRef{a_repo(), "refs/heads/dev", null, commit(2)}}, {author(1), 3});
  const auto moved = commit_ops(pushed, {SetHead{a_repo(), "refs/heads/dev"}}, {author(1), 4});
  EXPECT_EQ(head(moved), "refs/heads/dev");
  EXPECT_EQ(std::get<MetaSlot>(read(moved, meta_key(a_repo()))->slot).candidates.front().value.format, git::ObjectFormat::sha1);

  // A branch deleted is none, and one deleted with every other leaves no ref.
  const auto without = commit_ops(moved, {UpdateRef{a_repo(), "refs/heads/main", commit(1), null}}, {author(1), 5});
  EXPECT_EQ(refused(without, "refs/heads/main", 6), std::vector<Outcome>{Outcome::no_ref});
  const auto bare = commit_ops(without, {UpdateRef{a_repo(), "refs/heads/dev", commit(2), null}}, {author(1), 6});
  EXPECT_EQ(head(commit_ops(bare, {SetHead{a_repo(), "refs/heads/main"}}, {author(1), 7})), "refs/heads/main");

  EXPECT_THROW((void)owner.mutation({SetHead{a_repo(), "main"}}, false), std::invalid_argument);
  EXPECT_THROW((void)owner.mutation({SetHead{a_repo(), std::string(deleted_head)}}, false), std::invalid_argument);
  EXPECT_THROW((void)owner.mutation({CreateRepo{a_repo(), {git::ObjectFormat::sha1, std::string(deleted_head)}}}, false), std::invalid_argument);
}

TEST_F(RepoShardTest, ADeletedRepositoryIsGoneToEveryOperation) {
  auto outcomes = std::make_shared<Outcomes>();
  EXPECT_THROW((void)attempt(founded, {DeleteRepo{a_repo()}}, {author(1), 1}, 1000, false, outcomes), Refused);
  EXPECT_EQ(outcomes->outcomes, std::vector<Outcome>{Outcome::missing});

  const auto base = made();
  // Its keys are purged only once it is deleted.
  EXPECT_THROW((void)attempt(base, {PurgeKeys{a_repo(), {ref_key(a_repo(), "refs/heads/main")}}}, {author(1), 3}, 1000, false, outcomes), Refused);
  EXPECT_EQ(outcomes->outcomes, std::vector<Outcome>{Outcome::exists});

  const auto gone = commit_ops(base, {DeleteRepo{a_repo()}}, {author(1), 3});
  EXPECT_TRUE(deleted(std::get<MetaSlot>(read(gone, meta_key(a_repo()))->slot)));
  PackId id{};
  id.bytes.fill(0x70);
  const std::vector<Operation> operations{UpdateRef{a_repo(), "refs/heads/main", commit(1), commit(2)},
                                          AddPack{a_repo(), id, {}},
                                          SetHead{a_repo(), "refs/heads/main"},
                                          SetMultiPackIndex{a_repo(), id},
                                          SetReachIndex{a_repo(), id},
                                          DeleteRepo{a_repo()}};
  for (const auto& operation : operations) {
    EXPECT_THROW((void)attempt(gone, {operation}, {author(1), 4}, 1000, false, outcomes), Refused);
    EXPECT_EQ(outcomes->outcomes, std::vector<Outcome>{Outcome::missing}) << operation.index();
  }
  // Ids are random and never given twice: one deleted is not made again.
  EXPECT_THROW((void)attempt(gone, {CreateRepo{a_repo(), {git::ObjectFormat::sha1, "refs/heads/main"}}}, {author(1), 4}, 1000, false, outcomes), Refused);
  EXPECT_EQ(outcomes->outcomes, std::vector<Outcome>{Outcome::exists});

  // HEAD moved on the other side of a split, later by its clock: deleted.
  const auto moved = commit_ops(base, {SetHead{a_repo(), "refs/heads/main"}}, {author(2), 1}, 9000);
  for (const auto& folded : {fold(gone, moved), fold(moved, gone)}) {
    ASSERT_TRUE(folded.state);
    EXPECT_TRUE(deleted(std::get<MetaSlot>(read(folded.state, meta_key(a_repo()))->slot)));
    EXPECT_THROW((void)attempt(folded.state, {SetHead{a_repo(), "refs/heads/main"}}, {author(3), 1}, 1000, false, outcomes), Refused);
    EXPECT_EQ(outcomes->outcomes, std::vector<Outcome>{Outcome::missing});
  }
}

TEST_F(RepoShardTest, APurgeDeletesEveryKindOfKeyAndTheMergeKeepsIt) {
  PackId pack{}, midx{}, reach{};
  pack.bytes.fill(0x70);
  midx.bytes.fill(0x63);
  reach.bytes.fill(0x64);
  LfsOid oid{}, nothing{};
  oid.fill(0x40);
  nothing.fill(0x42);
  git::PackName piece{};
  piece.fill(0x41);
  // One LFS object is the empty one: a value of its own, live until purged.
  const auto base = commit_ops(
      made(),
      {AddPack{a_repo(), pack, {}}, SetMultiPackIndex{a_repo(), midx}, SetReachIndex{a_repo(), reach}, AddLfsObject{a_repo(), oid, LfsValue{10, 10, {piece}}},
       AddLfsObject{a_repo(), nothing, LfsValue{}}, CreateRepo{a_repo(2), {git::ObjectFormat::sha1, "refs/heads/main"}}},
      {author(1), 3});
  const std::vector<std::string> keys{ref_key(a_repo(), "refs/heads/main"),
                                      pack_key(a_repo(), pack),
                                      midx_key(a_repo()),
                                      reach_key(a_repo()),
                                      lfs_key(a_repo(), oid),
                                      lfs_key(a_repo(), nothing)};
  for (const auto& key : keys) EXPECT_TRUE(live(*read(base, key))) << key;
  const auto gone = commit_ops(base, {DeleteRepo{a_repo()}}, {author(1), 4}, 0);
  const auto purge = attempt(gone, {PurgeKeys{a_repo(), keys}}, {author(1), 5}, 0);
  // Nothing is claimed by a deletion.
  EXPECT_TRUE(purge.introduced.control.empty() && purge.introduced.data.empty() && purge.introduced.brought.empty());

  // A push to another repository of the shard, made alongside, brings none back.
  const auto beside = commit_ops(gone, {UpdateRef{a_repo(2), "refs/heads/main", null, commit(5)}}, {author(2), 1}, 0);
  for (const auto& folded : {fold(purge.state, beside), fold(beside, purge.state)}) {
    ASSERT_TRUE(folded.state);
    for (const auto& key : keys) {
      const auto held = read(folded.state, key);
      ASSERT_TRUE(held) << key;
      EXPECT_FALSE(live(*held)) << key;
      EXPECT_EQ(decode_entry(encode(*held)), *held) << key;
    }
    EXPECT_TRUE(ref(folded.state, "refs/heads/main", a_repo(2)));
  }

  // The zero id is an index's deletion, so no index is named by it.
  EXPECT_THROW((void)owner.mutation({SetMultiPackIndex{a_repo(), PackId{}}}, false), std::invalid_argument);
  EXPECT_THROW((void)owner.mutation({SetReachIndex{a_repo(), PackId{}}}, false), std::invalid_argument);
  // A key already deleted is not written again, and one of another repository is refused.
  EXPECT_THROW((void)attempt(purge.state, {PurgeKeys{a_repo(), keys}}, {author(1), 6}), Refused);
  EXPECT_THROW((void)owner.mutation({PurgeKeys{a_repo(), {ref_key(a_repo(2), "refs/heads/main")}}}, false), std::invalid_argument);
  EXPECT_THROW((void)owner.mutation({PurgeKeys{a_repo(), {meta_key(a_repo())}}}, false), std::invalid_argument);
  EXPECT_THROW((void)owner.mutation({PurgeKeys{a_repo(), {}}}, false), std::invalid_argument);
  EXPECT_THROW((void)owner.mutation({PurgeKeys{a_repo(), std::vector<std::string>(operations_max + 1, keys[0])}}, false), std::invalid_argument);

  // Past the window every one is dropped, the meta with them.
  const auto late = commit_ops(purge.state, {UpdateRef{a_repo(2), "refs/heads/main", null, commit(5)}}, {author(1), 6}, deletion_window_ns + 1);
  for (const auto& key : keys) EXPECT_FALSE(read(late, key)) << key;
  EXPECT_FALSE(read(late, meta_key(a_repo())));
  EXPECT_TRUE(read(late, meta_key(a_repo(2))));
}

TEST_F(RepoShardTest, TheCodecRoundTripsHeadsAndRefusesOthers) {
  const auto codec = owner.codec();
  const auto state = made();
  const auto bytes = codec->encode_full(state);
  EXPECT_EQ(ShardOwner::head_of(codec->decode_full(bytes)), ShardOwner::head_of(state));
  EXPECT_EQ(ShardOwner::head_of(codec->decode_full(codec->genesis())).floor, 0u);
  auto bad = bytes;
  bad[0] = 'X';
  EXPECT_THROW((void)codec->decode_full(bad), dagda::heads::DecodeError);
  auto trailing = bytes;
  trailing.push_back(0);
  EXPECT_THROW((void)codec->decode_full(trailing), dagda::heads::DecodeError);
  const std::vector<uint8_t> garbage{'I', 'L', 'R', 'P', 'D', 'L', 'T', '1', 0xff};
  EXPECT_THROW(codec->check_delta(garbage), dagda::heads::DecodeError);
}

TEST_F(RepoShardTest, ARepositoryHasOneShardOfTheCount) {
  for (uint8_t n = 0; n < 64; ++n) {
    EXPECT_LT(shard_of(a_repo(n), default_shards), default_shards);
    EXPECT_EQ(shard_of(a_repo(n), default_shards), shard_of(a_repo(n), default_shards));
    EXPECT_EQ(shard_of(a_repo(n), 1), 0u);
  }
  EXPECT_THROW((void)shard_of(a_repo(), 0), std::invalid_argument);
  EXPECT_EQ(shard_name(3), "ilmarinen.repos.3");
  const auto spec = owner.spec(5);
  EXPECT_EQ(spec.name, "ilmarinen.repos.5");
  // Design 4.2, 4.4: a commit is accepted by the node that makes it.
  EXPECT_FALSE(spec.majority);
}

TEST_F(RepoShardTest, OperationsPastTheBoundsAreRefusedBeforeAnyCommit) {
  EXPECT_THROW((void)owner.mutation({}, false), std::invalid_argument);
  EXPECT_THROW((void)owner.mutation({UpdateRef{a_repo(), "HEAD", null, commit(1)}}, false), std::invalid_argument);
  EXPECT_THROW((void)owner.mutation({CreateRepo{a_repo(), {git::ObjectFormat::sha1, "main"}}}, false), std::invalid_argument);
  std::array<uint8_t, 32> wide{};
  EXPECT_THROW((void)owner.mutation({UpdateRef{a_repo(), "refs/heads/main", null, *git::ObjectId::from_raw(git::ObjectFormat::sha256, wide)}}, false),
               std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::repo
