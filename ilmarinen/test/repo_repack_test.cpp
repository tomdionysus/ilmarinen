//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The geometric repack's choice (repack.h; design, section 4.1), as git's
// `repack --geometric` makes it (builtin/repack.c, split_pack_geometry; git's
// t7703): an intact progression is left alone; small packs are rolled up,
// and so is a larger one when it is not `factor` times what is rolled up
// beneath it; the largest of a progression is never rewritten; the choice
// does not depend on the order the packs are listed in; and a factor below
// two, a pack twice or counts that overflow are refused.
//
// The roll-up (TODO/2026-12-13-repack.md, "The roll-up" and "Offsets past
// 4 GiB", tests 10 and 11; Tom's ruling of 2026-12-14): real packs, with an
// OFS_DELTA and a REF_DELTA on an object two sources hold, roll into a pack
// holding each object once that a scan reads whole and every delta resolves
// in, its index the entries as written, the delta whose base was the copy
// dropped pointing at the kept one; sources past 4 GiB and 8 GiB, fed in
// pieces, keep an OFS_DELTA's distance across 4 GiB and re-point one across
// 8 GiB, every offset 64 bits; each source counts only the objects no older
// source holds; and a roll-up it cannot make is refused.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/repack.h"
#include "ilmarinen/test/fixtures/table_resolver.h"

namespace ilmarinen::repo {
namespace {

const auto sha1 = git::ObjectFormat::sha1;
constexpr uint64_t gib = uint64_t{1} << 30;

PackId pack(uint8_t n) {
  PackId id{};
  id.bytes.fill(n);
  return id;
}

// Packs 1, 2, ... with these object counts.
std::vector<PackWeight> weighed(const std::vector<uint64_t>& counts) {
  std::vector<PackWeight> out;
  for (size_t at = 0; at < counts.size(); ++at) out.push_back({pack(static_cast<uint8_t>(at + 1)), counts[at]});
  return out;
}

std::vector<PackId> packs(const std::vector<uint8_t>& numbers) {
  std::vector<PackId> out;
  for (const auto n : numbers) out.push_back(pack(n));
  return out;
}

TEST(RepoRepack, AnIntactProgressionIsLeftAlone) {
  EXPECT_TRUE(geometric_roll_up(weighed({1, 2, 4})).empty());
  EXPECT_TRUE(geometric_roll_up(weighed({1, 100, 10000})).empty());
  EXPECT_TRUE(geometric_roll_up(weighed({7})).empty());
  EXPECT_TRUE(geometric_roll_up({}).empty());
}

TEST(RepoRepack, SmallPacksAreRolledUpAndTheLargestKept) {
  EXPECT_EQ(geometric_roll_up(weighed({1, 1, 1, 10})), packs({1, 2, 3}));
  EXPECT_EQ(geometric_roll_up(weighed({3, 3, 3, 3, 3})), packs({1, 2, 3, 4, 5}));
}

TEST(RepoRepack, ALargerPackNotFactorTimesTheRollUpJoinsIt) {
  // Three of one roll up to three; five is less than twice that.
  EXPECT_EQ(geometric_roll_up(weighed({1, 1, 1, 5})), packs({1, 2, 3, 4}));
  // Five is less than twice four; with it the roll-up is ten, and twenty is
  // twice that, so twenty stays.
  EXPECT_EQ(geometric_roll_up(weighed({1, 4, 5, 20})), packs({1, 2, 3}));
  EXPECT_EQ(geometric_roll_up(weighed({10, 15})), packs({1, 2}));
}

TEST(RepoRepack, TheFactorIsTheCallers) {
  EXPECT_TRUE(geometric_roll_up(weighed({1, 3, 9}), 3).empty());
  EXPECT_EQ(geometric_roll_up(weighed({1, 2, 9}), 3), packs({1, 2}));
  EXPECT_EQ(geometric_roll_up(weighed({1, 3, 9}), 4), packs({1, 2, 3}));
}

TEST(RepoRepack, TheChoiceDoesNotDependOnTheOrderGiven) {
  auto given = weighed({1, 1, 1, 5, 40});
  const auto expected = geometric_roll_up(given);
  EXPECT_EQ(expected, packs({1, 2, 3, 4}));
  std::reverse(given.begin(), given.end());
  EXPECT_EQ(geometric_roll_up(given), expected);
  std::rotate(given.begin(), given.begin() + 2, given.end());
  EXPECT_EQ(geometric_roll_up(given), expected);
}

TEST(RepoRepack, WhatCannotBeChosenFromIsRefused) {
  EXPECT_THROW((void)geometric_roll_up(weighed({1, 2}), 1), std::invalid_argument);
  EXPECT_THROW((void)geometric_roll_up(weighed({1, 2}), 0), std::invalid_argument);
  auto twice = weighed({1, 2});
  twice.push_back(twice.front());
  EXPECT_THROW((void)geometric_roll_up(twice), std::invalid_argument);
  // The same pack with two counts is listed twice too.
  auto recounted = weighed({1, 2, 4});
  recounted.push_back({pack(1), 8});
  EXPECT_THROW((void)geometric_roll_up(recounted), std::invalid_argument);
  EXPECT_THROW((void)geometric_roll_up(weighed({UINT64_MAX / 2 + 1, UINT64_MAX})), std::invalid_argument);
}

git::ObjectId oid(uint8_t n) {
  std::array<uint8_t, 20> raw{};
  raw.fill(n);
  return *git::ObjectId::from_raw(sha1, raw);
}

std::vector<uint8_t> text(const std::string& value) { return {value.begin(), value.end()}; }

// A delta making `base` followed by `tail`: copy all of the base, insert the
// tail (gitformat-pack, "Deltified representation"); both under 128 bytes.
std::vector<uint8_t> appending(const std::vector<uint8_t>& base, const std::vector<uint8_t>& tail) {
  std::vector<uint8_t> out{static_cast<uint8_t>(base.size()), static_cast<uint8_t>(base.size() + tail.size())};
  out.push_back(0x80 | 0x10);
  out.push_back(static_cast<uint8_t>(base.size()));
  out.push_back(static_cast<uint8_t>(tail.size()));
  out.insert(out.end(), tail.begin(), tail.end());
  return out;
}

struct Built {
  std::vector<uint8_t> bytes;
  git::PackIndex index;
};

// A real pack, scanned, resolved and indexed as a push stores one.
Built indexed(std::vector<uint8_t> bytes) {
  git::PackScanner scanner(sha1, {});
  std::vector<git::PackEntry> entries;
  scanner.feed(bytes, entries);
  scanner.finish();
  const auto resolved =
      repo::testing::resolve_deltas(sha1, entries, git::memory_reader(bytes, sha1, 1 << 20), [](const git::ObjectId&) { return std::nullopt; }, {});
  const git::PackBytes where{bytes.size(), bytes.size(), {git::PackName{}}};
  auto index = git::PackIndex::parse(git::index_of(sha1, resolved, where));
  return {std::move(bytes), std::move(index)};
}

// Each source's bytes from 12 to its checksum, `piece` bytes at a time.
void feed_all(RollWriter& writer, const std::vector<const Built*>& sources, size_t piece) {
  for (const auto* source : sources) {
    const std::span<const uint8_t> all(source->bytes.data() + 12, source->bytes.size() - 12 - 20);
    for (size_t at = 0; at < all.size(); at += piece) writer.feed(all.subspan(at, std::min(piece, all.size() - at)));
  }
}

TEST(RepoRepack, ARolledPackHoldsEachObjectOnceWithItsDeltasRepointed) {
  const auto x = text("the base object, held by both sources, forty-odd bytes");
  const auto z = text("an object only the newer source holds");
  const auto y_tail = text(" and y");
  const auto w_tail = text(" and w");
  const auto v_tail = text(" and v");
  auto concat = [](std::vector<uint8_t> a, const std::vector<uint8_t>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
  };
  const auto id = [](const std::vector<uint8_t>& content) { return git::object_id(sha1, git::ObjectType::blob, content); };

  std::vector<uint8_t> older_bytes;
  {
    git::PackWriter writer(sha1, 2, [&](std::span<const uint8_t> b) { older_bytes.insert(older_bytes.end(), b.begin(), b.end()); });
    const auto at_x = writer.add_object(git::ObjectType::blob, x);
    writer.add_ofs_delta(at_x, appending(x, y_tail));
    writer.finish();
  }
  std::vector<uint8_t> newer_bytes;
  {
    git::PackWriter writer(sha1, 4, [&](std::span<const uint8_t> b) { newer_bytes.insert(newer_bytes.end(), b.begin(), b.end()); });
    writer.add_object(git::ObjectType::blob, z);
    const auto at_x = writer.add_object(git::ObjectType::blob, x);
    writer.add_ofs_delta(at_x, appending(x, w_tail));
    writer.add_ref_delta(id(x), appending(x, v_tail));
    writer.finish();
  }
  const auto older = indexed(older_bytes);
  const auto newer = indexed(newer_bytes);
  const std::vector<RollSource> sources{{&older.index, 2}, {&newer.index, 4}};
  EXPECT_EQ(kept_by_source(sources), (std::vector<uint64_t>{2, 3}));

  std::vector<uint8_t> out;
  RollWriter writer(sha1, sources, [&](std::span<const uint8_t> b) { out.insert(out.end(), b.begin(), b.end()); });
  EXPECT_EQ(writer.count(), 5u);
  // Seven bytes at a time, so headers straddle the pieces.
  feed_all(writer, {&older, &newer}, 7);
  const auto checksum = writer.finish();
  ASSERT_EQ(out.size(), writer.written());
  EXPECT_EQ(git::ObjectId::from_raw(sha1, std::span<const uint8_t>(out).last(20)), checksum);

  // The pack reads whole, holds five entries, and resolves without help.
  const auto rolled = indexed(out);
  std::map<git::ObjectId, git::IndexEntry> by_id;
  for (size_t at = 0; at < rolled.index.size(); ++at) by_id.insert_or_assign(rolled.index.entry(at).id, rolled.index.entry(at));
  const std::set<git::ObjectId> expected{id(x), id(z), id(concat(x, y_tail)), id(concat(x, w_tail)), id(concat(x, v_tail))};
  std::set<git::ObjectId> held;
  for (const auto& [object, entry] : by_id) held.insert(object);
  EXPECT_EQ(held, expected);
  EXPECT_EQ((uint32_t{out[8]} << 24) | (uint32_t{out[9]} << 16) | (uint32_t{out[10]} << 8) | out[11], 5u);

  // The writer's own index is what a scan of the pack makes.
  auto entries = writer.entries();
  std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
  std::vector<git::IndexEntry> scanned;
  for (const auto& [object, entry] : by_id) scanned.push_back(entry);
  EXPECT_EQ(entries, scanned);

  // w's delta named the newer source's copy of x, which was not kept: it now
  // names the older source's, the first entry.
  const auto w = by_id.at(id(concat(x, w_tail)));
  const auto header = git::parse_entry_header(sha1, w.offset, std::span<const uint8_t>(out).subspan(w.offset));
  ASSERT_TRUE(header);
  EXPECT_EQ(header->kind, git::PackEntryKind::ofs_delta);
  ASSERT_TRUE(header->base_offset);
  EXPECT_EQ(*header->base_offset, 12u);
  EXPECT_EQ(by_id.at(id(x)).offset, 12u);
}

// A synthetic source of `length` bytes: the index lists each entry, and the
// bytes are each entry's header followed by zeros (the roll-up copies a
// stream without reading it). An entry with a base is an OFS_DELTA on the
// entry at that offset.
struct Synthetic {
  uint64_t length;
  struct At {
    uint8_t n;
    uint64_t offset;
    std::optional<uint64_t> base;
  };
  std::vector<At> at;

  static std::vector<uint8_t> header(const At& entry) {
    // Type and a size of 10, in one byte.
    std::vector<uint8_t> out{static_cast<uint8_t>(((entry.base ? 6 : 3) << 4) | 10)};
    if (entry.base) {
      uint64_t distance = entry.offset - *entry.base;
      std::vector<uint8_t> ofs{static_cast<uint8_t>(distance & 0x7f)};
      while (distance >>= 7) ofs.insert(ofs.begin(), static_cast<uint8_t>(0x80 | (--distance & 0x7f)));
      out.insert(out.end(), ofs.begin(), ofs.end());
    }
    return out;
  }

  git::PackIndex index() const {
    git::PackBytes bytes{length, gib, {}};
    bytes.pieces.resize((length + gib - 1) / gib);
    for (size_t piece = 0; piece < bytes.pieces.size(); ++piece) bytes.pieces[piece].fill(static_cast<uint8_t>(piece + 1));
    std::vector<git::IndexEntry> entries;
    for (const auto& entry : at) entries.push_back({oid(entry.n), git::ObjectType::blob, 10, 0, entry.offset});
    return git::PackIndex::parse(git::encode_pack_index(sha1, bytes, entries));
  }

  // Bytes [12, length - 20), a large piece at a time.
  void feed(RollWriter& writer) const {
    constexpr uint64_t piece = uint64_t{64} << 20;
    std::vector<uint8_t> buffer;
    for (uint64_t from = 12; from < length - 20; from += piece) {
      const auto to = std::min(from + piece, length - 20);
      buffer.assign(to - from, 0);
      for (const auto& entry : at) {
        const auto bytes = header(entry);
        for (size_t i = 0; i < bytes.size(); ++i)
          if (entry.offset + i >= from && entry.offset + i < to) buffer[entry.offset + i - from] = bytes[i];
      }
      writer.feed(buffer);
    }
  }
};

TEST(RepoRepack, TheRolledPackPast4And8GiBKeepsItsDistancesAndRepointsAcrossThem) {
  const Synthetic a{3 * gib, {{1, 12, {}}, {2, 1000, {}}, {3, 3 * gib - 100, {}}}};
  // Object 5 is an OFS_DELTA on object 4, a distance that crosses 4 GiB once
  // rolled.
  const Synthetic b{2 * gib, {{4, 12, {}}, {5, 2 * gib - 100, 12}}};
  // Object 1 again, not kept; object 7 a delta on that copy.
  const Synthetic c{4 * gib, {{6, 12, {}}, {1, 4 * gib - 100, {}}, {7, 4 * gib - 50, 4 * gib - 100}}};
  const auto ia = a.index();
  const auto ib = b.index();
  const auto ic = c.index();
  const std::vector<RollSource> sources{{&ia, 3}, {&ib, 2}, {&ic, 3}};
  EXPECT_EQ(kept_by_source(sources), (std::vector<uint64_t>{3, 2, 2}));

  // The bytes kept near object 7's new place, to read its header back.
  const uint64_t s1 = 12 + 3 * gib - 32;
  const uint64_t s2 = s1 + 2 * gib - 32;
  const uint64_t at7 = s2 + (4 * gib - 100) - 12;
  uint64_t position = 0;
  std::vector<uint8_t> near7;
  RollWriter writer(sha1, sources, [&](std::span<const uint8_t> bytes) {
    for (size_t i = 0; i < bytes.size(); ++i)
      if (position + i >= at7 && position + i < at7 + 16) near7.push_back(bytes[i]);
    position += bytes.size();
  });
  EXPECT_EQ(writer.count(), 7u);
  a.feed(writer);
  b.feed(writer);
  c.feed(writer);
  writer.finish();

  auto entries = writer.entries();
  std::sort(entries.begin(), entries.end(), [](const auto& x, const auto& y) { return x.id < y.id; });
  const std::vector<git::IndexEntry> expected{
      {oid(1), git::ObjectType::blob, 10, 0, 12},
      {oid(2), git::ObjectType::blob, 10, 0, 1000},
      {oid(3), git::ObjectType::blob, 10, 0, 3 * gib - 100},
      {oid(4), git::ObjectType::blob, 10, 0, s1},
      {oid(5), git::ObjectType::blob, 10, 0, s1 + 2 * gib - 100 - 12},
      {oid(6), git::ObjectType::blob, 10, 0, s2},
      {oid(7), git::ObjectType::blob, 10, 0, at7},
  };
  EXPECT_EQ(entries, expected);
  EXPECT_GT(at7, 8 * gib);
  EXPECT_LT(s1, 4 * gib);
  EXPECT_GT(s1 + 2 * gib - 100 - 12, 4 * gib);
  // Object 7's base was 50 bytes back, one byte of distance; now it is object
  // 1 at 12, past 8 GiB back, five bytes: its entry grew by four.
  EXPECT_EQ(writer.written(), at7 + 30 + 4 + 20);
  EXPECT_EQ(position, writer.written());
  const auto header = git::parse_entry_header(sha1, at7, near7);
  ASSERT_TRUE(header);
  EXPECT_EQ(header->kind, git::PackEntryKind::ofs_delta);
  ASSERT_TRUE(header->base_offset);
  EXPECT_EQ(*header->base_offset, 12u);
  EXPECT_EQ(header->length, 6u);

  // It is an index the rolled pack's bytes can carry.
  git::PackBytes bytes{writer.written(), gib, {}};
  bytes.pieces.resize((writer.written() + gib - 1) / gib);
  const auto index = git::PackIndex::parse(git::encode_pack_index(sha1, bytes, entries));
  ASSERT_TRUE(index.find(oid(7)));
  EXPECT_EQ(index.find(oid(7))->offset, at7);
}

TEST(RepoRepack, ARollUpItCannotMakeIsRefused) {
  const Synthetic one{gib, {{1, 12, {}}}};
  const Synthetic two{gib, {{2, 12, {}}}};
  const Synthetic late{gib, {{3, 13, {}}}};
  const auto a = one.index();
  const auto b = two.index();
  const auto l = late.index();
  const auto sink = [](std::span<const uint8_t>) {};
  const auto make = [&](std::vector<RollSource> sources, git::ObjectFormat format = sha1) { RollWriter writer(format, std::move(sources), sink); };
  EXPECT_THROW(make({}), std::invalid_argument);
  EXPECT_THROW(make({{&a, 1}, {nullptr, 1}}), std::invalid_argument);
  // A header counting entries its index does not list.
  EXPECT_THROW(make({{&a, 2}, {&b, 1}}), std::invalid_argument);
  // Bytes between the header and the first entry the index lists.
  EXPECT_THROW(make({{&a, 1}, {&l, 1}}), std::invalid_argument);
  EXPECT_THROW(make({{&a, 1}, {&b, 1}}, git::ObjectFormat::sha256), std::invalid_argument);
  const std::vector<git::IndexedPack> both{{git::PackName{}, &a}};
  const auto multi = git::PackIndex::parse(git::multi_pack_index_of(sha1, both));
  EXPECT_THROW(make({{&a, 1}, {&multi, 1}}), std::invalid_argument);
  EXPECT_THROW((void)kept_by_source(std::vector<RollSource>{{&a, 1}, {nullptr, 1}}), std::invalid_argument);

  // Finished early, or given more than the sources hold.
  const Synthetic small_one{100, {{1, 12, {}}}};
  const auto s = small_one.index();
  {
    RollWriter writer(sha1, {{&s, 1}}, sink);
    EXPECT_THROW((void)writer.finish(), std::invalid_argument);
  }
  {
    RollWriter writer(sha1, {{&s, 1}}, sink);
    small_one.feed(writer);
    const std::vector<uint8_t> more(1, 0);
    EXPECT_THROW(writer.feed(more), std::invalid_argument);
  }
}

}  // namespace
}  // namespace ilmarinen::repo
