//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The repository shard entries and their merge (design, sections 4.2 and
// 4.3): a ref moved on one side only takes that side; moved on both to one
// value takes it; moved on both to different values is conflicted, its
// candidates in the cluster's order; deleted on one side and moved on the
// other is conflicted with the deletion a member; a push whose old value is
// a candidate resolves the ref; packs added apart are both kept and a
// removal is kept; a repack's multi-pack index supersedes the one it saw,
// and two made apart both stand; an LFS object (design 4.7) is a register of
// where its bytes are, two writes apart both serving, and its pieces are
// what its length takes. The merge reads only the two sides, and is commutative,
// associative and idempotent, so every node folding a pair mints one state.
// Entries are versioned from 1, canonical, and bounded. An LFS object past
// lfs_pieces_max pieces is a manifest (TODO/2027-01-01-cluster-settings.md,
// "The piece cap"): its entry is version 2, each value after its form, its
// name list's pieces what its data pieces' names take, and its length at
// most the setting's bound; every entry without one keeps version 1's bytes.

#include <gtest/gtest.h>

#include <random>
#include <string>
#include <tuple>
#include <vector>

#include "ilmarinen/repo/records.h"

namespace ilmarinen::repo {
namespace {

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

// A ref written once at `value` by author 1, sequence 1: the base both sides
// of a split start from.
RefSlot base(uint8_t value = 1) { return write<RefValue>(std::nullopt, commit(value), {author(1), 1}, 100); }

// An LFS object's bytes: `length` in pieces of 4 bytes, each named `n`.
LfsValue lfs_bytes(uint64_t length, uint8_t n) {
  LfsValue out;
  out.length = length;
  out.piece_bytes = length == 0 ? 0 : 4;
  git::PackName piece{};
  piece.fill(n);
  out.pieces.assign(static_cast<size_t>((length + 3) / 4), piece);
  return out;
}

// A manifest of `data` data pieces of 1024 bytes, the last one short by a
// byte, its name list's pieces each named `n`.
LfsValue lfs_manifest(uint64_t data, uint8_t n) {
  LfsValue out;
  out.length = data * 1024 - 1;
  out.piece_bytes = 1024;
  out.manifest = true;
  git::PackName piece{};
  piece.fill(n);
  out.pieces.assign(static_cast<size_t>((data * 32 + 1023) / 1024), piece);
  return out;
}

Entry lfs_entry(LfsValue value, uint8_t by = 1) { return Entry{write<LfsValue>(std::nullopt, std::move(value), {author(by), 1}, 1)}; }

Entry a_meta() { return Entry{write<Meta>(std::nullopt, {git::ObjectFormat::sha256, "refs/heads/main"}, {author(1), 1}, 5)}; }

TEST(RepoRecords, AWriteSupersedesEveryCandidateOfItsParent) {
  const auto moved = write<RefValue>(base(), commit(2), {author(2), 1}, 200);
  EXPECT_EQ(values(moved), std::vector<RefValue>{commit(2)});
  EXPECT_TRUE(covers(moved.seen, {author(1), 1}));
  EXPECT_TRUE(covers(moved.seen, {author(2), 1}));
  EXPECT_FALSE(covers(moved.seen, {author(2), 2}));
  EXPECT_THROW((void)write<RefValue>(moved, commit(3), {author(2), 1}, 300), std::invalid_argument);
  EXPECT_THROW((void)write<RefValue>(moved, commit(3), {author(2), 0}, 300), std::invalid_argument);
}

TEST(RepoRecords, MovedOnOneSideOnlyTakesThatSide) {
  const auto untouched = base();
  const auto moved = write<RefValue>(untouched, commit(2), {author(2), 1}, 50);
  EXPECT_EQ(values(merge(untouched, moved)), std::vector<RefValue>{commit(2)});
  EXPECT_EQ(merge(untouched, moved), merge(moved, untouched));
}

TEST(RepoRecords, MovedOnBothSidesToOneValueTakesIt) {
  const auto left = write<RefValue>(base(), commit(2), {author(2), 1}, 200);
  const auto right = write<RefValue>(base(), commit(2), {author(3), 1}, 300);
  const auto merged = merge(left, right);
  EXPECT_FALSE(conflicted(merged));
  EXPECT_EQ(values(merged), std::vector<RefValue>{commit(2)});
  EXPECT_EQ(merged, merge(right, left));
}

TEST(RepoRecords, MovedOnBothSidesToDifferentValuesIsConflictedInTheClustersOrder) {
  const auto left = write<RefValue>(base(), commit(2), {author(2), 1}, 300);
  const auto right = write<RefValue>(base(), commit(3), {author(3), 1}, 200);
  const auto merged = merge(left, right);
  ASSERT_TRUE(conflicted(merged));
  // The highest stamp first.
  EXPECT_EQ(values(merged), (std::vector<RefValue>{commit(2), commit(3)}));
  EXPECT_EQ(merged, merge(right, left));

  // On equal stamps, the higher author.
  const auto tied = merge(write<RefValue>(base(), commit(2), {author(2), 1}, 200), right);
  EXPECT_EQ(values(tied), (std::vector<RefValue>{commit(3), commit(2)}));
}

TEST(RepoRecords, DeletedOnOneSideAndMovedOnTheOtherIsConflictedWithTheDeletion) {
  const auto removed = write<RefValue>(base(), std::nullopt, {author(2), 1}, 200);
  EXPECT_TRUE(deleted(removed));
  const auto moved = write<RefValue>(base(), commit(3), {author(3), 1}, 300);
  const auto merged = merge(removed, moved);
  ASSERT_TRUE(conflicted(merged));
  EXPECT_FALSE(deleted(merged));
  EXPECT_EQ(values(merged), (std::vector<RefValue>{commit(3), std::nullopt}));
}

TEST(RepoRecords, APushWhoseOldValueIsACandidateResolvesTheRef) {
  const auto conflicted_ref = merge(write<RefValue>(base(), commit(2), {author(2), 1}, 300), write<RefValue>(base(), commit(3), {author(3), 1}, 200));
  EXPECT_TRUE(expects(conflicted_ref, commit(2)));
  EXPECT_TRUE(expects(conflicted_ref, commit(3)));
  EXPECT_FALSE(expects(conflicted_ref, commit(1)));
  EXPECT_FALSE(expects(conflicted_ref, null));

  const auto resolved = write<RefValue>(conflicted_ref, commit(4), {author(2), 2}, 400);
  EXPECT_FALSE(conflicted(resolved));
  // The resolution has seen both candidates, so it supersedes them wherever
  // either is still held.
  EXPECT_EQ(values(merge(resolved, write<RefValue>(base(), commit(3), {author(3), 1}, 200))), std::vector<RefValue>{commit(4)});
}

TEST(RepoRecords, APushExpectsWhatItsOldValueSays) {
  EXPECT_TRUE(expects(std::nullopt, null));
  EXPECT_FALSE(expects(std::nullopt, commit(1)));
  EXPECT_TRUE(expects(base(), commit(1)));
  EXPECT_FALSE(expects(base(), commit(2)));
  EXPECT_FALSE(expects(base(), null));
  // A deleted ref is created again from the null id.
  EXPECT_TRUE(expects(write<RefValue>(base(), std::nullopt, {author(2), 1}, 200), null));
  // An id of the other format is never equal.
  std::array<uint8_t, 32> wide{};
  wide.fill(1);
  EXPECT_FALSE(expects(base(), *git::ObjectId::from_raw(git::ObjectFormat::sha256, wide)));
}

TEST(RepoRecords, PacksAddedApartAreBothKeptAndARemovalIsKept) {
  // Packs are keys of their own: two pushes apart write two keys, both kept
  // by the tree's merge. On one key, a removal supersedes the add it saw.
  const auto added = write<PackValue>(std::nullopt, true, {author(1), 1}, 100);
  EXPECT_TRUE(present(added));
  const auto removed = write<PackValue>(added, false, {author(2), 1}, 200);
  EXPECT_FALSE(present(merge(added, removed)));
  EXPECT_FALSE(present(merge(removed, added)));
  // Kept and removed apart: a pack wrongly kept costs space, one wrongly
  // dropped loses objects, so it is kept.
  const auto readded = write<PackValue>(added, true, {author(3), 1}, 300);
  EXPECT_TRUE(present(merge(removed, readded)));
}

TEST(RepoRecords, TheMultiPackIndexIsARegisterOfItsId) {
  PackId first{};
  first.bytes.fill(0x31);
  PackId second{};
  second.bytes.fill(0x32);
  PackId third{};
  third.bytes.fill(0x33);
  const auto written = write<PackId>(std::nullopt, first, {author(1), 1}, 100);
  // A repack's index supersedes the one it saw.
  const auto rewritten = write<PackId>(written, second, {author(2), 1}, 200);
  EXPECT_EQ(values(merge(written, rewritten)), std::vector<PackId>{second});
  // Two repacks apart both stand, the newer first; either serves a lookup,
  // the packs it does not name searched after it.
  const auto apart = write<PackId>(written, third, {author(3), 1}, 150);
  EXPECT_EQ(values(merge(rewritten, apart)), (std::vector<PackId>{second, third}));
  EXPECT_EQ(values(merge(apart, rewritten)), (std::vector<PackId>{second, third}));
  // It is never dropped.
  EXPECT_FALSE(lapsed(Entry{written}, deletion_window_ns * 2));
}

TEST(RepoRecords, TheReachabilityIndexIsARegisterOfItsId) {
  // Design 4.5: `<repo>/reach` is a multi-value register of the index's
  // object id, as the multi-pack index's is.
  const auto reach = [](uint8_t n) {
    ReachValue out;
    out.index.bytes.fill(n);
    return out;
  };
  const auto written = write<ReachValue>(std::nullopt, reach(0x41), {author(1), 1}, 100);
  // The next build's index supersedes the one it saw.
  const auto rebuilt = write<ReachValue>(written, reach(0x42), {author(2), 1}, 200);
  EXPECT_EQ(values(merge(written, rebuilt)), std::vector<ReachValue>{reach(0x42)});
  // Two builds made apart both stand, the newer first.
  const auto apart = write<ReachValue>(written, reach(0x43), {author(3), 1}, 150);
  EXPECT_EQ(values(merge(rebuilt, apart)), (std::vector<ReachValue>{reach(0x42), reach(0x43)}));
  EXPECT_EQ(values(merge(apart, rebuilt)), (std::vector<ReachValue>{reach(0x42), reach(0x43)}));
  EXPECT_FALSE(lapsed(Entry{written}, deletion_window_ns * 2));
  // It is its own kind: never merged with the multi-pack index's.
  EXPECT_THROW((void)merge(Entry{written}, Entry{write<PackId>(std::nullopt, reach(0x41).index, {author(1), 1}, 100)}), MalformedEntry);
}

TEST(RepoRecords, AnLfsObjectIsARegisterOfWhereItsBytesAre) {
  const auto here = write<LfsValue>(std::nullopt, lfs_bytes(10, 1), {author(1), 1}, 100);
  // The same object stored apart: its bytes are the same by their hash, so
  // either list of pieces serves, and both stand.
  const auto there = write<LfsValue>(std::nullopt, lfs_bytes(10, 2), {author(2), 1}, 200);
  EXPECT_EQ(values(merge(here, there)), (std::vector<LfsValue>{lfs_bytes(10, 2), lfs_bytes(10, 1)}));
  EXPECT_EQ(merge(here, there), merge(there, here));
  EXPECT_EQ(merge(here, here), here);
  // It is never dropped: objects live until their repository is deleted.
  EXPECT_FALSE(lapsed(Entry{here}, deletion_window_ns * 2));
}

TEST(RepoRecords, AnLfsObjectsPiecesAreWhatItsLengthTakes) {
  const auto entry = [](LfsValue value) { return Entry{write<LfsValue>(std::nullopt, std::move(value), {author(1), 1}, 1)}; };
  EXPECT_NO_THROW((void)encode(entry(lfs_bytes(0, 1))));
  EXPECT_NO_THROW((void)encode(entry(lfs_bytes(8, 1))));
  auto short_of = lfs_bytes(9, 1);
  short_of.pieces.pop_back();
  EXPECT_THROW((void)encode(entry(short_of)), std::invalid_argument);
  auto past = lfs_bytes(8, 1);
  past.pieces.push_back(past.pieces.front());
  EXPECT_THROW((void)encode(entry(past)), std::invalid_argument);
  auto no_size = lfs_bytes(8, 1);
  no_size.piece_bytes = 0;
  EXPECT_THROW((void)encode(entry(no_size)), std::invalid_argument);
  auto empty_with = lfs_bytes(0, 1);
  empty_with.piece_bytes = 4;
  EXPECT_THROW((void)encode(entry(empty_with)), std::invalid_argument);
  auto too_many = lfs_bytes(uint64_t{4} * (lfs_pieces_max + 1), 1);
  EXPECT_THROW((void)encode(entry(too_many)), std::invalid_argument);

  // The same refusal reading: a peer's piece count is checked against the
  // length it names. The last 32 bytes are the one piece's name, after its
  // count; dropping the piece and setting the count to 0 leaves 4 bytes
  // without a piece.
  auto bytes = encode(entry(lfs_bytes(4, 1)));
  bytes.resize(bytes.size() - 32);
  bytes[bytes.size() - 1] = 0;
  EXPECT_THROW((void)decode_entry(bytes), MalformedEntry);
}

// Version 1's bytes, as every entry made before the manifest holds them: an
// entry with no manifest is still written so, byte for byte.
TEST(RepoRecords, AnEntryWithNoManifestKeepsVersionOnesBytes) {
  const Entry entry{write<LfsValue>(std::nullopt, lfs_bytes(5, 7), {author(2), 3}, 0x0102)};
  Bytes expected{1, 5, 0, 0, 0, 1};
  expected.insert(expected.end(), 16, 2);
  for (const uint8_t b : std::initializer_list<uint8_t>{0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 1}) expected.push_back(b);
  expected.insert(expected.end(), 16, 2);
  for (const uint8_t b : std::initializer_list<uint8_t>{0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 1, 2}) expected.push_back(b);
  for (const uint8_t b : std::initializer_list<uint8_t>{0, 0, 0, 0, 0, 0, 0, 5, 0, 0, 0, 0, 0, 0, 0, 4, 0, 0, 0, 2}) expected.push_back(b);
  expected.insert(expected.end(), 64, 7);
  EXPECT_EQ(encode(entry), expected);
  EXPECT_EQ(decode_entry(expected), entry);
}

TEST(RepoRecords, AManifestIsWrittenAtVersionTwoAndRoundTrips) {
  const auto alone = lfs_entry(lfs_manifest(lfs_pieces_max + 1, 3));
  const auto bytes = encode(alone);
  EXPECT_EQ(bytes[0], 2);
  EXPECT_EQ(bytes[66], 2);  // the form, after the candidate's dot and stamp
  EXPECT_EQ(decode_entry(bytes), alone);
  EXPECT_EQ(encode(decode_entry(bytes)), bytes);
  EXPECT_EQ(data_pieces(lfs_manifest(lfs_pieces_max + 1, 3)), lfs_pieces_max + 1);

  // Stored apart, inline at one node's extent and a manifest at another's:
  // one slot of both, each value after its form.
  const auto both = merge(write<LfsValue>(std::nullopt, lfs_bytes(9, 4), {author(1), 1}, 10),
                          write<LfsValue>(std::nullopt, lfs_manifest(lfs_pieces_max + 7, 5), {author(2), 1}, 20));
  const auto mixed = encode(Entry{both});
  EXPECT_EQ(mixed[0], 2);
  EXPECT_EQ(decode_entry(mixed), Entry{both});
  EXPECT_EQ(encode(decode_entry(mixed)), mixed);
}

TEST(RepoRecords, AVersionTwoEntryHoldsAManifestAndKnownForms) {
  // Version 1's bytes written as version 2, the one value after an inline
  // form: not the entry's one encoding, so refused.
  auto inline_two = encode(lfs_entry(lfs_bytes(5, 7)));
  inline_two[0] = 2;
  inline_two.insert(inline_two.begin() + 66, 1);
  EXPECT_THROW((void)decode_entry(inline_two), MalformedEntry);

  auto unknown = encode(lfs_entry(lfs_manifest(lfs_pieces_max + 1, 3)));
  unknown[66] = 3;
  EXPECT_THROW((void)decode_entry(unknown), MalformedEntry);
  unknown[66] = 0;
  EXPECT_THROW((void)decode_entry(unknown), MalformedEntry);
}

TEST(RepoRecords, AManifestsPiecesAreWhatItsNamesTake) {
  EXPECT_NO_THROW((void)encode(lfs_entry(lfs_manifest(lfs_pieces_max + 1, 1))));
  auto short_of = lfs_manifest(lfs_pieces_max + 1, 1);
  short_of.pieces.pop_back();
  EXPECT_THROW((void)encode(lfs_entry(short_of)), std::invalid_argument);
  auto past = lfs_manifest(lfs_pieces_max + 1, 1);
  past.pieces.push_back(past.pieces.front());
  EXPECT_THROW((void)encode(lfs_entry(past)), std::invalid_argument);
  // An object inline can name is never a manifest.
  EXPECT_THROW((void)encode(lfs_entry(lfs_manifest(lfs_pieces_max, 1))), std::invalid_argument);

  // The length is at most the setting's bound, whatever the piece size.
  LfsValue longest;
  longest.length = lfs_length_max;
  longest.piece_bytes = uint64_t{1} << 20;
  longest.manifest = true;
  longest.pieces.assign(2, git::PackName{});
  longest.pieces.back().fill(9);
  EXPECT_NO_THROW((void)encode(lfs_entry(longest)));
  auto longer = longest;
  longer.length = lfs_length_max + 1;
  longer.pieces.push_back(longer.pieces.back());
  EXPECT_THROW((void)encode(lfs_entry(longer)), std::invalid_argument);
  // A name list is read through as much as an object's own pieces: no more
  // than lfs_pieces_max of them, even at a piece size that names few.
  LfsValue many;
  many.length = (lfs_pieces_max + 1) * 32;
  many.piece_bytes = 32;
  many.manifest = true;
  many.pieces.assign(lfs_pieces_max + 1, longest.pieces.back());
  EXPECT_THROW((void)encode(lfs_entry(many)), std::invalid_argument);

  // Reading, a peer's length is checked against the name pieces it names:
  // 32 more data pieces take one more name piece.
  auto bytes = encode(lfs_entry(lfs_manifest(lfs_pieces_max + 1, 1)));
  uint64_t length = 0;
  for (size_t i = 0; i < 8; ++i) length = length << 8 | bytes[67 + i];
  length += 32 * 1024;
  for (size_t i = 0; i < 8; ++i) bytes[67 + i] = static_cast<uint8_t>(length >> (56 - 8 * i));
  EXPECT_THROW((void)decode_entry(bytes), MalformedEntry);
}

TEST(RepoRecords, TheMergeIsCommutativeAssociativeAndIdempotent) {
  // Three nodes write one ref, each on what it has folded so far, folding
  // in a random order; every order of folding the three reaches one slot.
  std::mt19937 random(7);
  for (int round = 0; round < 200; ++round) {
    std::vector<RefSlot> sides(3, base());
    std::vector<uint64_t> sequences(3, 0);
    for (int step = 0; step < 12; ++step) {
      const auto at = random() % 3;
      if (random() % 2) {
        const auto from = random() % 3;
        sides[at] = merge(sides[at], sides[from]);
      } else {
        RefValue value;
        if (random() % 4) value = commit(static_cast<uint8_t>(2 + random() % 5));
        sides[at] = write<RefValue>(sides[at], value, {author(static_cast<uint8_t>(10 + at)), ++sequences[at]}, static_cast<int64_t>(random() % 1000));
      }
    }
    const auto& [a, b, c] = std::tie(sides[0], sides[1], sides[2]);
    EXPECT_EQ(merge(a, b), merge(b, a));
    EXPECT_EQ(merge(merge(a, b), c), merge(a, merge(b, c)));
    EXPECT_EQ(merge(a, a), a);
    EXPECT_EQ(merge(merge(a, b), b), merge(a, b));
  }
}

TEST(RepoRecords, EntriesOfDifferentKindsDoNotMerge) {
  EXPECT_THROW((void)merge(Entry{base()}, Entry{write<PackValue>(std::nullopt, true, {author(1), 1}, 1)}), MalformedEntry);
  EXPECT_EQ(std::get<RefSlot>(merge(Entry{base()}, Entry{base()}).slot), base());
}

TEST(RepoRecords, ASlotHoldingOnlyARemovalLapsesAfterTheWindow) {
  const auto removed = write<RefValue>(base(), std::nullopt, {author(2), 1}, 0);
  EXPECT_FALSE(lapsed(Entry{removed}, deletion_window_ns));
  EXPECT_TRUE(lapsed(Entry{removed}, deletion_window_ns + 1));
  EXPECT_FALSE(lapsed(Entry{base()}, deletion_window_ns * 2));
  EXPECT_TRUE(lapsed(Entry{write<PackValue>(std::nullopt, false, {author(1), 1}, 0)}, deletion_window_ns + 1));
  EXPECT_FALSE(lapsed(a_meta(), deletion_window_ns + 1));
}

TEST(RepoRecords, EveryEntryRoundTrips) {
  const auto conflicted_ref = merge(write<RefValue>(base(), commit(2), {author(2), 1}, 300), write<RefValue>(base(), std::nullopt, {author(3), 1}, 200));
  PackId midx{};
  midx.bytes.fill(0x5a);
  for (const auto& entry :
       {a_meta(), Entry{base()}, Entry{conflicted_ref}, Entry{write<PackValue>(std::nullopt, true, {author(1), 1}, -4)},
        Entry{write<PackId>(std::nullopt, midx, {author(2), 9}, 77)}, Entry{write<ReachValue>(std::nullopt, ReachValue{midx}, {author(3), 7}, 78)},
        Entry{write<LfsValue>(std::nullopt, lfs_bytes(9, 3), {author(4), 2}, 8)}, Entry{write<LfsValue>(std::nullopt, lfs_bytes(0, 0), {author(4), 3}, 9)}}) {
    const auto bytes = encode(entry);
    EXPECT_EQ(decode_entry(bytes), entry);
    EXPECT_EQ(encode(decode_entry(bytes)), bytes);
  }
}

TEST(RepoRecords, AnotherVersionOrKindOrTrailingBytesAreRefused) {
  auto bytes = encode(Entry{base()});
  auto other = bytes;
  other[0] = 2;
  EXPECT_THROW((void)decode_entry(other), MalformedEntry);
  other = bytes;
  other[1] = 9;
  EXPECT_THROW((void)decode_entry(other), MalformedEntry);
  other = bytes;
  other.push_back(0);
  EXPECT_THROW((void)decode_entry(other), MalformedEntry);
  for (size_t size = 0; size < bytes.size(); ++size) EXPECT_THROW((void)decode_entry(std::span(bytes).first(size)), MalformedEntry) << size;
}

TEST(RepoRecords, OnlyTheCanonicalFormIsWrittenOrRead) {
  auto merged = merge(write<RefValue>(base(), commit(2), {author(2), 1}, 300), write<RefValue>(base(), commit(3), {author(3), 1}, 200));
  auto reversed = merged;
  std::swap(reversed.candidates[0], reversed.candidates[1]);
  EXPECT_THROW((void)encode(Entry{reversed}), std::invalid_argument);

  auto repeated = merged;
  repeated.candidates[1].dot = repeated.candidates[0].dot;
  EXPECT_THROW((void)encode(Entry{repeated}), std::invalid_argument);

  auto unseen = base();
  unseen.seen.clear();
  EXPECT_THROW((void)encode(Entry{unseen}), std::invalid_argument);

  RefSlot empty;
  EXPECT_THROW((void)encode(Entry{empty}), std::invalid_argument);

  // The same refusals reading: a peer's bytes are checked as a writer's are.
  // Swapping the two candidates' bytes in an encoding puts them out of order.
  // An entry is the version, the kind, the seen count and each author (16
  // bytes) with its sequence (8), then the candidate count and the
  // candidates, here two of one size.
  const auto bytes = encode(Entry{merged});
  const size_t head = 2 + 4 + merged.seen.size() * 24 + 4;
  const size_t each = (bytes.size() - head) / 2;
  Bytes swapped(bytes.begin(), bytes.begin() + static_cast<long>(head));
  swapped.insert(swapped.end(), bytes.begin() + static_cast<long>(head + each), bytes.end());
  swapped.insert(swapped.end(), bytes.begin() + static_cast<long>(head), bytes.begin() + static_cast<long>(head + each));
  EXPECT_THROW((void)decode_entry(swapped), MalformedEntry);
}

TEST(RepoRecords, AMetaNamesAValidHead) {
  EXPECT_THROW((void)encode(Entry{write<Meta>(std::nullopt, {git::ObjectFormat::sha1, "main"}, {author(1), 1}, 0)}), std::invalid_argument);
  EXPECT_THROW((void)encode(Entry{write<Meta>(std::nullopt, {git::ObjectFormat::sha1, "refs/heads/a..b"}, {author(1), 1}, 0)}), std::invalid_argument);
}

TEST(RepoRecords, KeysNameTheRepositoryById) {
  RepoId repo;
  repo.bytes.fill(0xab);
  std::string hex;
  for (int i = 0; i < 16; ++i) hex += "ab";
  EXPECT_EQ(repo_prefix(repo), hex + "/");
  EXPECT_EQ(meta_key(repo), hex + "/meta");
  EXPECT_EQ(ref_prefix(repo), hex + "/ref/");
  EXPECT_EQ(ref_key(repo, "refs/heads/main"), hex + "/ref/refs/heads/main");
  PackId pack{};
  pack.bytes.fill(0x01);
  std::string pack_hex;
  for (int i = 0; i < 32; ++i) pack_hex += "01";
  EXPECT_EQ(pack_prefix(repo), hex + "/pack/");
  EXPECT_EQ(pack_key(repo, pack), hex + "/pack/" + pack_hex);
  EXPECT_EQ(pack_of_key(pack_key(repo, pack)), pack);
  for (const auto& other :
       {pack_prefix(repo), hex + "/pack/" + pack_hex + "01", hex + "/pack/" + pack_hex.substr(2) + "zz", hex + "/pick/" + pack_hex, midx_key(repo)})
    EXPECT_EQ(pack_of_key(other), std::nullopt) << other;
  EXPECT_EQ(midx_key(repo), hex + "/midx");
  EXPECT_EQ(reach_key(repo), hex + "/reach");
  LfsOid oid{};
  oid.fill(0xcd);
  std::string oid_hex;
  for (int i = 0; i < 32; ++i) oid_hex += "cd";
  EXPECT_EQ(lfs_prefix(repo), hex + "/lfs/");
  EXPECT_EQ(lfs_key(repo, oid), hex + "/lfs/" + oid_hex);
  EXPECT_THROW((void)ref_key(repo, "HEAD"), std::invalid_argument);
  EXPECT_THROW((void)ref_key(repo, "refs/heads/" + std::string(ref_name_max, 'a')), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::repo
