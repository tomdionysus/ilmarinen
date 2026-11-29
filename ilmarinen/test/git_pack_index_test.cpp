//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The pack index's version 1 (pack_index.h; TODO/2026-11-29-design.md,
// section 4.1): what is encoded parses back and finds every id, in either
// object format; an id not there is not found; and every malformation of
// stored bytes is refused, the version first.

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "ilmarinen/git/pack_index.h"

namespace ilmarinen::git {
namespace {

ObjectId id(ObjectFormat format, uint8_t first, uint8_t second) {
  std::vector<uint8_t> raw(raw_size(format), 0x11);
  raw[0] = first;
  raw[1] = second;
  return *ObjectId::from_raw(format, raw);
}

std::vector<IndexEntry> entries(ObjectFormat format) {
  return {{id(format, 0xff, 1), 1, 4096},
          {id(format, 0x00, 7), 0, 12},
          {id(format, 0x80, 2), 1, 1ull << 40},
          {id(format, 0x80, 1), 0, 99},
          {id(format, 0x00, 1), 2, 0}};
}

TEST(GitPackIndex, RoundTripsAndFindsEveryIdInBothFormats) {
  for (const auto format : {ObjectFormat::sha1, ObjectFormat::sha256}) {
    const auto bytes = encode_pack_index(format, 3, entries(format));
    const auto index = PackIndex::parse(bytes);
    EXPECT_EQ(index.format(), format);
    EXPECT_EQ(index.packs(), 3u);
    ASSERT_EQ(index.size(), 5u);
    for (const auto& entry : entries(format)) {
      EXPECT_EQ(index.find(entry.id), entry);
    }
    // In id order.
    for (size_t at = 1; at < index.size(); ++at) EXPECT_LT(index.entry(at - 1).id, index.entry(at).id);
    EXPECT_FALSE(index.find(id(format, 0x80, 3)));
    EXPECT_FALSE(index.find(id(format, 0x7f, 1)));
  }
}

TEST(GitPackIndex, AnEmptyIndexFindsNothing) {
  const auto index = PackIndex::parse(encode_pack_index(ObjectFormat::sha1, 0, {}));
  EXPECT_EQ(index.size(), 0u);
  EXPECT_FALSE(index.find(id(ObjectFormat::sha1, 1, 1)));
}

TEST(GitPackIndex, AnIdOfTheOtherFormatIsNotFound) {
  const auto index = PackIndex::parse(encode_pack_index(ObjectFormat::sha1, 3, entries(ObjectFormat::sha1)));
  EXPECT_FALSE(index.find(id(ObjectFormat::sha256, 0x00, 7)));
}

TEST(GitPackIndex, EncodingRefusesWhatCannotBeAnIndex) {
  auto twice = entries(ObjectFormat::sha1);
  twice.push_back(twice.front());
  EXPECT_THROW(encode_pack_index(ObjectFormat::sha1, 3, twice), std::invalid_argument);
  EXPECT_THROW(encode_pack_index(ObjectFormat::sha1, 2, entries(ObjectFormat::sha1)), std::invalid_argument);
  EXPECT_THROW(encode_pack_index(ObjectFormat::sha256, 3, entries(ObjectFormat::sha1)), std::invalid_argument);
}

TEST(GitPackIndex, ParsingRefusesEveryMalformation) {
  const auto good = encode_pack_index(ObjectFormat::sha1, 3, entries(ObjectFormat::sha1));
  // Header: magic 0-3, version 4-7, format 8, zeros 9-11, packs 12-15, count 16-19, fan-out from 20.
  const size_t ids = 20 + 256 * 4;
  const size_t pack_numbers = ids + 5 * 20;
  std::vector<std::vector<uint8_t>> bad;
  const auto with = [&good](size_t at, uint8_t value) {
    auto out = good;
    out[at] = value;
    return out;
  };
  bad.push_back(with(0, 'X'));            // magic
  bad.push_back(with(7, 2));              // version 2
  bad.push_back(with(8, 3));              // object format
  bad.push_back(with(9, 1));              // reserved bytes
  bad.push_back(with(19, 6));             // count past the bytes
  bad.push_back(with(20 + 4 * 3, 0xff));  // fan-out not increasing
  // Sorted, the ids begin 00 01, 00 07, 80 01, 80 02, ff 01.
  bad.push_back(with(ids + 20 + 1, 0x00));                            // the second id now below the first
  bad.push_back(with(ids + 2 * 20, 0x7f));                            // still increasing, but under the wrong fan-out byte
  bad.push_back(with(pack_numbers + 3, 3));                           // a pack number not below the pack count
  bad.push_back(std::vector<uint8_t>(good.begin(), good.end() - 1));  // cut off
  auto longer = good;
  longer.push_back(0);
  bad.push_back(longer);  // trailing bytes
  bad.push_back({});
  for (size_t index = 0; index < bad.size(); ++index) {
    SCOPED_TRACE(index);
    EXPECT_THROW(PackIndex::parse(bad[index]), MalformedIndex);
  }
}

}  // namespace
}  // namespace ilmarinen::git
