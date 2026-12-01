//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The object lookup across a repository's packs (repo/locator.h; design,
// section 4.1): the multi-pack index first, then the packs no multi-pack
// index names, newest first; a multi-pack index's entries count only for the
// packs the record still names, since two repacks made apart leave a
// multi-pack index naming a withdrawn pack.

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/locator.h"

namespace ilmarinen::repo {
namespace {

using git::IndexEntry;
using git::ObjectFormat;
using git::ObjectId;
using git::ObjectType;
using git::PackIndex;
using git::PackName;

ObjectId blob(const std::string& text) {
  const std::vector<uint8_t> bytes(text.begin(), text.end());
  return git::object_id(ObjectFormat::sha1, ObjectType::blob, bytes);
}

PackName name(uint8_t n) {
  PackName out{};
  out.fill(n);
  return out;
}

PackIndex pack_index(std::vector<IndexEntry> entries, ObjectFormat format = ObjectFormat::sha1) {
  return PackIndex::parse(git::encode_pack_index(format, git::PackBytes{1000, 1 << 24, {PackName{}}}, std::move(entries)));
}

// The record names P3, P2, P1, newest first; P0 was withdrawn by a repack.
// The multi-pack index covers P1 and P0; P2 and P3 came after it.
struct Repository {
  ObjectId a = blob("a"), b = blob("b"), c = blob("c"), w = blob("w"), absent = blob("absent");
  PackName p0 = name(0), p1 = name(1), p2 = name(2), p3 = name(3);
  PackIndex i0 = pack_index({{w, ObjectType::blob, 1, 0, 100}});
  PackIndex i1 = pack_index({{a, ObjectType::blob, 1, 0, 200}});
  PackIndex i2 = pack_index({{b, ObjectType::blob, 1, 0, 300}});
  PackIndex i3 = pack_index({{b, ObjectType::blob, 1, 0, 400}, {c, ObjectType::blob, 1, 0, 500}, {a, ObjectType::blob, 1, 0, 600}});
  PackIndex midx = multi();

  PackIndex multi() const {
    const std::vector<git::IndexedPack> packs{{p1, &i1}, {p0, &i0}};
    return PackIndex::parse(git::multi_pack_index_of(ObjectFormat::sha1, packs));
  }

  std::vector<PackName> record() const { return {p3, p2, p1}; }

  Locator locator() const { return Locator(ObjectFormat::sha1, record(), {&midx}, {{p3, &i3}, {p2, &i2}}); }
};

TEST(LocatorTest, UncoveredIsThePacksNoMultiPackIndexNamesNewestFirst) {
  Repository r;
  const std::vector<const PackIndex*> multis{&r.midx};
  EXPECT_EQ(uncovered(r.record(), multis), (std::vector<PackName>{r.p3, r.p2}));
  EXPECT_EQ(uncovered(r.record(), {}), r.record());
}

TEST(LocatorTest, AnObjectInTheMultiPackIndexIsFoundThere) {
  Repository r;
  // a is in P3 too; the multi-pack index is searched first.
  EXPECT_EQ(r.locator().find(r.a), (Location{r.p1, 200, ObjectType::blob, 1}));
}

TEST(LocatorTest, AnObjectInPacksSinceIsFoundInTheNewest) {
  Repository r;
  EXPECT_EQ(r.locator().find(r.b), (Location{r.p3, 400, ObjectType::blob, 1}));
  EXPECT_EQ(r.locator().find(r.c), (Location{r.p3, 500, ObjectType::blob, 1}));
}

TEST(LocatorTest, AnObjectOnlyInAWithdrawnPackIsNotFound) {
  Repository r;
  EXPECT_EQ(r.locator().find(r.w), std::nullopt);
  EXPECT_EQ(r.locator().find(r.absent), std::nullopt);
}

TEST(LocatorTest, EitherOfTwoMultiPackIndexesServes) {
  Repository r;
  // A second repack's index covers P2: only P3 is left uncovered.
  const std::vector<git::IndexedPack> packs{{r.p2, &r.i2}};
  const PackIndex second = PackIndex::parse(git::multi_pack_index_of(ObjectFormat::sha1, packs));
  const std::vector<const PackIndex*> multis{&r.midx, &second};
  EXPECT_EQ(uncovered(r.record(), multis), std::vector<PackName>{r.p3});
  const Locator locator(ObjectFormat::sha1, r.record(), multis, {{r.p3, &r.i3}});
  EXPECT_EQ(locator.find(r.a), (Location{r.p1, 200, ObjectType::blob, 1}));
  EXPECT_EQ(locator.find(r.b), (Location{r.p2, 300, ObjectType::blob, 1}));
  EXPECT_EQ(locator.find(r.c), (Location{r.p3, 500, ObjectType::blob, 1}));
}

TEST(LocatorTest, WhatALookupNeedsIsRequired) {
  Repository r;
  // P2's index is missing.
  EXPECT_THROW(Locator(ObjectFormat::sha1, r.record(), {&r.midx}, {{r.p3, &r.i3}}), std::invalid_argument);
  // A pack's index given as the multi-pack index, and the other way round.
  EXPECT_THROW(Locator(ObjectFormat::sha1, r.record(), {&r.i1}, {{r.p3, &r.i3}, {r.p2, &r.i2}}), std::invalid_argument);
  EXPECT_THROW(Locator(ObjectFormat::sha1, r.record(), {&r.midx}, {{r.p3, &r.midx}, {r.p2, &r.i2}}), std::invalid_argument);
  // Another format.
  const PackIndex wide =
      pack_index({{git::object_id(ObjectFormat::sha256, ObjectType::blob, std::vector<uint8_t>{1}), ObjectType::blob, 1, 0, 12}}, ObjectFormat::sha256);
  EXPECT_THROW(Locator(ObjectFormat::sha1, r.record(), {&r.midx}, {{r.p3, &wide}, {r.p2, &r.i2}}), std::invalid_argument);
  // A pack named twice, a null index.
  EXPECT_THROW(Locator(ObjectFormat::sha1, {r.p3, r.p3, r.p1}, {&r.midx}, {{r.p3, &r.i3}}), std::invalid_argument);
  EXPECT_THROW(Locator(ObjectFormat::sha1, r.record(), {nullptr}, {}), std::invalid_argument);
  const std::vector<const PackIndex*> null{nullptr};
  EXPECT_THROW(uncovered(r.record(), null), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::repo
