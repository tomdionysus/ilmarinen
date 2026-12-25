//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// What a received pack's objects name, in tables on the spool
// (TODO/2026-12-25-pack-bounds.md, "Step 2, worked out"):
// - links come back in order of id, each type an id is named as beside it, with
//   a referrer that names it so;
// - what successive trees share is written once;
// - no link is lost to the filter that does so, whatever ids fall together;
// - ids come back in order and are found by lookup;
// - the memory kept does not grow with how many there are.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/object_id.h"
#include "ilmarinen/repo/pack_tables.h"
#include "ilmarinen/test/fixtures/table_resolver.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectFormat;
using git::ObjectId;
using git::ObjectType;

// Id `number`, its first bytes spread over all they can be, or all the same.
ObjectId id_for(ObjectFormat format, uint64_t number, bool together = false) {
  std::vector<uint8_t> raw(git::raw_size(format));
  const uint64_t spread = together ? 0 : number * 0x9E3779B97F4A7C15u;
  for (size_t i = 0; i < 8; ++i) {
    raw[i] = static_cast<uint8_t>(spread >> (56 - 8 * i));
    raw[raw.size() - 8 + i] = static_cast<uint8_t>(number >> (56 - 8 * i));
  }
  return *ObjectId::from_raw(format, raw);
}

using Named = std::pair<ObjectId, ObjectType>;

std::vector<Named> read(const PackLinks& links) {
  std::vector<Named> out;
  PackLinks::Reader reader(links);
  for (uint64_t index = 0; index < links.size(); ++index) {
    const auto link = reader.at(index);
    out.emplace_back(link.id, link.type);
  }
  return out;
}

TEST(PackLinks, ComeBackInOrderOfIdEachWithAReferrerThatNamesIt) {
  for (const auto format : {ObjectFormat::sha1, ObjectFormat::sha256}) {
    testing::TestTables tables;
    PackLinks links(format, tables.space);
    std::set<Named> named;
    for (uint64_t number = 0; number < 500; ++number) {
      const auto id = id_for(format, number);
      links.add(id, ObjectType::blob, id_for(format, number + 10'000));
      named.emplace(id, ObjectType::blob);
      if (number % 7 != 0) continue;
      links.add(id, ObjectType::tree, id_for(format, number + 20'000));
      named.emplace(id, ObjectType::tree);
    }
    links.seal();
    ASSERT_EQ(links.size(), named.size());
    PackLinks::Reader reader(links);
    std::set<Named> found;
    std::optional<ObjectId> before;
    for (uint64_t index = 0; index < links.size(); ++index) {
      const auto link = reader.at(index);
      if (before) {
        EXPECT_FALSE(link.id < *before);
      }
      before = link.id;
      found.emplace(link.id, link.type);
      bool referrer = false;
      for (uint64_t number = 0; number < 500 && !referrer; ++number) {
        referrer = link.id == id_for(format, number) && link.referrer == id_for(format, number + (link.type == ObjectType::tree ? 20'000 : 10'000));
      }
      EXPECT_TRUE(referrer) << link.id.hex();
    }
    EXPECT_EQ(found, named);
  }
}

TEST(PackLinks, WhatSuccessiveTreesShareIsWrittenOnce) {
  testing::TestTables tables;
  PackLinks links(ObjectFormat::sha1, tables.space);
  // A hundred trees of a thousand entries, each with one entry of its own.
  for (uint64_t tree = 0; tree < 100; ++tree) {
    const auto referrer = id_for(ObjectFormat::sha1, 1'000'000 + tree);
    for (uint64_t entry = 0; entry < 999; ++entry) links.add(id_for(ObjectFormat::sha1, entry), ObjectType::blob, referrer);
    links.add(id_for(ObjectFormat::sha1, 2'000 + tree), ObjectType::blob, referrer);
  }
  links.seal();
  EXPECT_EQ(links.size(), 999u + 100u);
}

TEST(PackLinks, LoseNothingWhenTheirIdsFallTogether) {
  testing::TestTables tables;
  PackLinks links(ObjectFormat::sha1, tables.space);
  std::set<Named> named;
  for (int round = 0; round < 3; ++round) {
    for (uint64_t number = 0; number < 50; ++number) {
      const auto id = id_for(ObjectFormat::sha1, number, true);
      links.add(id, ObjectType::blob, id);
      named.emplace(id, ObjectType::blob);
    }
  }
  links.seal();
  const auto found = read(links);
  EXPECT_TRUE(std::is_sorted(found.begin(), found.end()));
  EXPECT_EQ(std::set<Named>(found.begin(), found.end()), named);
}

TEST(PackLinks, KeepTheSameMemoryForAHundredThousandAsForTenThousand) {
  const auto held = [](uint64_t count) {
    testing::TestTables tables;
    PackLinks links(ObjectFormat::sha1, tables.space);
    size_t most = 0;
    for (uint64_t number = 0; number < count; ++number) {
      links.add(id_for(ObjectFormat::sha1, number), ObjectType::blob, id_for(ObjectFormat::sha1, number));
      most = std::max(most, links.held());
    }
    links.seal();
    EXPECT_EQ(links.size(), count);
    return std::max(most, links.held());
  };
  EXPECT_EQ(held(10'000), held(100'000));
}

TEST(PackIds, ComeBackInOrderAndAreFound) {
  for (const auto format : {ObjectFormat::sha1, ObjectFormat::sha256}) {
    testing::TestTables tables;
    PackIds ids(format, tables.space, "ids");
    std::vector<ObjectId> added;
    for (uint64_t number = 0; number < 300; ++number) {
      const auto id = id_for(format, 2 * number);
      ids.add(id);
      ids.add(id);  // as successive trees name the same .gitmodules
      added.push_back(id);
    }
    ids.seal();
    std::sort(added.begin(), added.end());
    PackIds::Reader reader(ids);
    std::vector<ObjectId> found;
    for (uint64_t index = 0; index < ids.size(); ++index) found.push_back(reader.at(index));
    EXPECT_EQ(found, added);
    for (uint64_t number = 0; number < 300; ++number) {
      EXPECT_TRUE(reader.contains(id_for(format, 2 * number)));
      EXPECT_FALSE(reader.contains(id_for(format, 2 * number + 1)));
    }
  }
}

TEST(PackIds, NoneHoldsNothing) {
  testing::TestTables tables;
  PackIds ids(ObjectFormat::sha1, tables.space, "ids");
  ids.seal();
  EXPECT_EQ(ids.size(), 0u);
  EXPECT_FALSE(PackIds::Reader(ids).contains(id_for(ObjectFormat::sha1, 1)));
}

}  // namespace
}  // namespace ilmarinen::repo
