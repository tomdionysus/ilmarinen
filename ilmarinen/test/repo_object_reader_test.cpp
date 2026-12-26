//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Reading objects from stored packs (repo/object_reader.h; design, section
// 4.1): an entry's extent from its pack's own index; an object's content
// rebuilt through its chain of ofs- and ref-deltas, across packs, within the
// chain's bound (gitformat-pack, "Deltified representation"); a delta's base
// taken from the delta's own pack when it is there, so that packs holding one
// object in different forms do not make one long chain; a blob's type
// and size from the index alone; what no pack holds answered as nothing;
// the ranges outstanding bounded by the objects in flight (discipline 5);
// and stored bytes that are not what the index says refused.

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "ilmarinen/repo/object_reader.h"
#include "ilmarinen/test/fixtures/stored_packs.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectId;
using git::ObjectType;
using testing::as_bytes;
using Stored = testing::StoredPacks;

const auto sha1 = git::ObjectFormat::sha1;

std::vector<uint8_t> bytes_of(const std::string& text) { return {text.begin(), text.end()}; }

std::map<ObjectId, std::optional<Looked>> read(Stored& s, ObjectReader& reader) {
  s.run(reader);
  std::map<ObjectId, std::optional<Looked>> out;
  for (auto& [id, looked] : reader.take()) out.emplace(id, std::move(looked));
  return out;
}

TEST(PackLayoutsTest, AnEntryRunsToTheNextOrToTheChecksum) {
  Stored s;
  PackLayouts layouts(sha1, s.packs());
  const auto b0 = s.indexes[0].find(s.b0)->offset;
  const auto d1 = s.indexes[0].find(s.d1)->offset;
  EXPECT_EQ(layouts.at(s.older, b0).length, d1 - b0);
  EXPECT_EQ(layouts.at(s.older, b0).id, s.b0);
  EXPECT_EQ(layouts.at(s.older, d1).length, s.bytes.at(s.older).size() - 20 - d1);
  EXPECT_THROW(layouts.at(s.older, b0 + 1), StoredPackError);
  EXPECT_THROW(layouts.at(testing::pack_name(9), b0), std::invalid_argument);
  EXPECT_THROW(PackLayouts(sha1, {{s.older, nullptr}}), std::invalid_argument);
}

TEST(ObjectReaderTest, ReadsWholeObjectsAndRebuildsChainsAcrossPacks) {
  Stored s;
  const auto locator = s.locator();
  PackLayouts layouts(sha1, s.packs());
  ObjectReader reader(sha1, locator, layouts);
  EXPECT_TRUE(reader.idle());
  reader.want(s.b0, true);
  reader.want(s.d1, true);  // an ofs-delta on b0
  reader.want(s.d2, true);  // a ref-delta on d1, in the other pack
  reader.want(s.t);         // a tree: its content always
  EXPECT_FALSE(reader.idle());
  const auto got = read(s, reader);
  EXPECT_TRUE(reader.idle());
  ASSERT_EQ(got.size(), 4u);
  EXPECT_EQ(got.at(s.b0)->content, bytes_of(s.v0));
  EXPECT_EQ(got.at(s.d1)->content, bytes_of(s.v1));
  EXPECT_EQ(got.at(s.d2)->content, bytes_of(s.v2));
  EXPECT_EQ(got.at(s.d2)->type, ObjectType::blob);
  EXPECT_EQ(got.at(s.d2)->size, s.v2.size());
  EXPECT_EQ(got.at(s.t)->type, ObjectType::tree);
  EXPECT_EQ(got.at(s.t)->content, bytes_of(s.tree_bytes));
}

TEST(ObjectReaderTest, ADeltasBaseIsReadFromItsOwnPackWhenItIsThere) {
  // v1 is whole in the older pack, where v2 is a delta on it, and a delta on v0
  // in the newer, which the locator prefers.
  const Stored s;
  const testing::OnePack older(1, 2, 1 << 20, [&](git::PackWriter& w) {
    w.add_object(ObjectType::blob, as_bytes(s.v1));
    w.add_ref_delta(s.d1, *git::create_delta(as_bytes(s.v1), as_bytes(s.v2), 1000));
  });
  const testing::OnePack newer(2, 2, 1 << 20, [&](git::PackWriter& w) {
    w.add_object(ObjectType::blob, as_bytes(s.v0));
    w.add_ref_delta(s.b0, *git::create_delta(as_bytes(s.v0), as_bytes(s.v1), 1000));
  });
  const Locator locator(sha1, {newer.name, older.name}, {}, {{newer.name, &*newer.index}, {older.name, &*older.index}});
  ASSERT_EQ(locator.find(s.d1)->pack, newer.name);
  PackLayouts layouts(sha1, {{newer.name, &*newer.index}, {older.name, &*older.index}});
  ObjectReader reader(sha1, locator, layouts, {.max_delta_depth = 1});
  reader.want(s.d2, true);
  for (int round = 0; round < 100; ++round) {
    const auto ranges = reader.requests();
    if (ranges.empty()) break;
    for (const auto& range : ranges) {
      EXPECT_EQ(range.pack, older.name);
      const auto& pack = range.pack == older.name ? older.bytes : newer.bytes;
      ASSERT_NO_THROW(reader.supply(range, std::span<const uint8_t>(pack).subspan(range.offset, range.length)));
    }
  }
  const auto got = reader.take();
  ASSERT_EQ(got.size(), 1u);
  ASSERT_TRUE(got[0].second);
  EXPECT_EQ(got[0].second->content, bytes_of(s.v2));
}

TEST(ObjectReaderTest, ABlobsTypeAndSizeComeFromTheIndexAlone) {
  Stored s;
  const auto locator = s.locator();
  PackLayouts layouts(sha1, s.packs());
  ObjectReader reader(sha1, locator, layouts);
  reader.want(s.d2);
  EXPECT_TRUE(reader.requests().empty());
  const auto got = reader.take();
  ASSERT_EQ(got.size(), 1u);
  EXPECT_EQ(got[0].second->type, ObjectType::blob);
  EXPECT_EQ(got[0].second->size, s.v2.size());
  EXPECT_TRUE(got[0].second->content.empty());
}

TEST(ObjectReaderTest, WhatNoPackHoldsIsNothing) {
  Stored s;
  const auto locator = s.locator();
  PackLayouts layouts(sha1, s.packs());
  ObjectReader reader(sha1, locator, layouts);
  const auto stray = git::object_id(sha1, ObjectType::blob, as_bytes("stray"));
  reader.want(stray, true);
  const auto got = read(s, reader);
  ASSERT_EQ(got.size(), 1u);
  EXPECT_FALSE(got.at(stray).has_value());
}

TEST(ObjectReaderTest, ARangeTwoObjectsNeedIsAskedOnce) {
  Stored s;
  const auto locator = s.locator();
  PackLayouts layouts(sha1, s.packs());
  ObjectReader reader(sha1, locator, layouts);
  reader.want(s.d1, true);
  reader.want(s.d2, true);  // its chain runs through d1 and b0 too
  std::vector<Range> all;
  for (int round = 0; round < 100; ++round) {
    const auto ranges = reader.requests();
    if (ranges.empty()) break;
    for (const auto& range : ranges) {
      EXPECT_EQ(std::count(all.begin(), all.end(), range), 0) << "asked twice";
      all.push_back(range);
      const auto& pack = s.bytes.at(range.pack);
      reader.supply(range, std::span<const uint8_t>(pack).subspan(range.offset, range.length));
    }
  }
  EXPECT_EQ(reader.take().size(), 2u);
}

TEST(ObjectReaderTest, TheRangesOutstandingAreBoundedByTheObjectsInFlight) {
  // Twelve blobs of about 400 bytes stored, in pieces of 1000 bytes: about
  // five pieces, every blob asked for at once, answered last first. No bound
  // of pieces holds a range back: as many go out as objects are in flight.
  const auto contents = testing::varied_blobs(12, 400);
  const testing::OnePack stored(9, 12, 1000, [&](git::PackWriter& w) {
    for (const auto& text : contents) w.add_object(ObjectType::blob, as_bytes(text));
  });
  const auto locator = stored.locator();
  for (const size_t bound : {size_t{1}, size_t{3}, size_t{12}}) {
    SCOPED_TRACE(bound);
    PackLayouts layouts(sha1, stored.packs());
    ObjectReader reader(sha1, locator, layouts, ReaderLimits{.in_flight = bound});
    for (const auto& text : contents) reader.want(git::object_id(sha1, ObjectType::blob, as_bytes(text)), true);
    std::vector<Range> held;
    size_t most = 0;
    for (int round = 0; round < 1000; ++round) {
      for (const auto& range : reader.requests()) held.push_back(range);
      if (held.empty()) break;
      EXPECT_LE(held.size(), bound);
      most = std::max(most, held.size());
      const Range range = held.back();
      held.pop_back();
      reader.supply(range, std::span<const uint8_t>(stored.bytes).subspan(range.offset, range.length));
    }
    EXPECT_EQ(most, bound) << "a range was held back below the objects in flight";
    std::map<ObjectId, std::optional<Looked>> got;
    for (auto& [id, looked] : reader.take()) got.emplace(id, std::move(looked));
    ASSERT_EQ(got.size(), contents.size());
    for (const auto& text : contents) EXPECT_EQ(got.at(git::object_id(sha1, ObjectType::blob, as_bytes(text)))->content, bytes_of(text));
    EXPECT_TRUE(reader.idle());
  }
}

TEST(ObjectReaderTest, RefusesWhatCannotBeRead) {
  Stored s;
  const auto locator = s.locator();
  PackLayouts layouts(sha1, s.packs());
  // d2's chain is two deltas deep.
  ObjectReader shallow(sha1, locator, layouts, {.max_delta_depth = 1});
  shallow.want(s.d2, true);
  EXPECT_THROW(s.run(shallow), StoredPackError);
  // Stored bytes that are not an entry.
  ObjectReader garbled(sha1, locator, layouts);
  garbled.want(s.b0, true);
  const auto ranges = garbled.requests();
  ASSERT_FALSE(ranges.empty());
  EXPECT_THROW(garbled.supply(ranges[0], std::vector<uint8_t>(ranges[0].length, 0x50)), StoredPackError);
  // A range not asked for.
  ObjectReader unasked(sha1, locator, layouts);
  EXPECT_THROW(unasked.supply(Range{s.older, 12, 1}, std::vector<uint8_t>{0}), std::logic_error);
}

}  // namespace
}  // namespace ilmarinen::repo
