//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The pack index's version 1 (pack_index.h; TODO/2026-11-29-design.md,
// section 4.1): a single pack's index and the multi-pack index, each with
// every object's type and size; what is encoded parses back and finds every
// id, in either object format; a multi-pack index names its packs in number
// order and is built from the packs' own indexes, the newest holding an
// object winning; an id not there is not found; a pack's index is as many
// bytes as is said before it is made; and every malformation of stored bytes
// is refused, the version first.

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

PackName name(uint8_t fill) {
  PackName out;
  out.fill(fill);
  return out;
}

const std::vector<PackName> three_packs{name(0xc0), name(0x0a), name(0x55)};

std::vector<IndexEntry> spread(ObjectFormat format) {
  return {{id(format, 0xff, 1), ObjectType::blob, 70000, 1, 4096},
          {id(format, 0x00, 7), ObjectType::tree, 33, 0, 12},
          {id(format, 0x80, 2), ObjectType::commit, 250, 1, 1ull << 40},
          {id(format, 0x80, 1), ObjectType::tag, 140, 0, 99},
          {id(format, 0x00, 1), ObjectType::blob, 0, 2, 0}};
}

// Every entry in pack 0, each within the pack: the first entry is at 12.
std::vector<IndexEntry> in_one_pack(ObjectFormat format) {
  auto out = spread(format);
  for (auto& entry : out) {
    entry.pack = 0;
    if (entry.offset < 12) entry.offset = 12;
  }
  return out;
}

// A pack past 2^40 bytes (spread's furthest entry), in 4 GiB pieces: 257 of them.
PackBytes stored() {
  PackBytes out{(1ull << 40) + 1000, 1ull << 32, {}};
  for (int piece = 0; piece < 257; ++piece) out.pieces.push_back(name(static_cast<uint8_t>(piece)));
  return out;
}

TEST(GitPackIndex, APacksIndexRoundTripsAndFindsEveryIdInBothFormats) {
  for (const auto format : {ObjectFormat::sha1, ObjectFormat::sha256}) {
    const auto index = PackIndex::parse(encode_pack_index(format, stored(), in_one_pack(format)));
    EXPECT_EQ(index.format(), format);
    EXPECT_FALSE(index.multi());
    EXPECT_EQ(index.packs(), 1u);
    EXPECT_TRUE(index.pack_names().empty());
    EXPECT_EQ(index.pack_bytes(), stored());
    ASSERT_EQ(index.size(), 5u);
    for (const auto& entry : in_one_pack(format)) EXPECT_EQ(index.find(entry.id), entry);
    // In id order.
    for (size_t at = 1; at < index.size(); ++at) EXPECT_LT(index.entry(at - 1).id, index.entry(at).id);
    EXPECT_FALSE(index.find(id(format, 0x80, 3)));
    EXPECT_FALSE(index.find(id(format, 0x7f, 1)));
  }
}

// By the layout in pack_index.h: 20 bytes of header, 16 of length and piece
// size, 257 piece ids of 32, 1024 of fan-out, and five entries of an id and 21.
TEST(GitPackIndex, APacksIndexIsTheSizeSaidBeforeItIsMade) {
  EXPECT_EQ(pack_index_size(ObjectFormat::sha1, 5, stored().length, stored().piece_bytes), 9489u);
  EXPECT_EQ(pack_index_size(ObjectFormat::sha256, 5, stored().length, stored().piece_bytes), 9549u);
  for (const auto format : {ObjectFormat::sha1, ObjectFormat::sha256})
    EXPECT_EQ(encode_pack_index(format, stored(), in_one_pack(format)).size(), pack_index_size(format, 5, stored().length, stored().piece_bytes));
}

TEST(GitPackIndex, AMultiPackIndexNamesItsPacksInNumberOrder) {
  for (const auto format : {ObjectFormat::sha1, ObjectFormat::sha256}) {
    const auto index = PackIndex::parse(encode_multi_pack_index(format, three_packs, spread(format)));
    EXPECT_TRUE(index.multi());
    EXPECT_EQ(index.packs(), 3u);
    EXPECT_EQ(index.pack_names(), three_packs);
    EXPECT_EQ(index.pack_bytes(), PackBytes{});
    ASSERT_EQ(index.size(), 5u);
    for (const auto& entry : spread(format)) EXPECT_EQ(index.find(entry.id), entry);
  }
}

TEST(GitPackIndex, AnIdIsLocatedAtTheNumberOfItsEntry) {
  for (const auto format : {ObjectFormat::sha1, ObjectFormat::sha256}) {
    const auto index = PackIndex::parse(encode_multi_pack_index(format, three_packs, spread(format)));
    for (size_t at = 0; at < index.size(); ++at) EXPECT_EQ(index.locate(index.entry(at).id), at);
    EXPECT_FALSE(index.locate(id(format, 0x80, 3)));
    EXPECT_FALSE(index.locate(id(format == ObjectFormat::sha1 ? ObjectFormat::sha256 : ObjectFormat::sha1, 0x80, 2)));
  }
}

TEST(GitPackIndex, AMultiPackIndexIsBuiltFromPacksIndexesTheNewestWinningATie) {
  const auto format = ObjectFormat::sha1;
  // The newer pack holds 00 07 again, as a pack received after a repack may.
  const auto newer = PackIndex::parse(
      encode_pack_index(format, stored(), {{id(format, 0x00, 7), ObjectType::tree, 33, 0, 500}, {id(format, 0x42, 1), ObjectType::blob, 8, 0, 12}}));
  const auto older = PackIndex::parse(encode_pack_index(format, stored(), in_one_pack(format)));
  const std::vector<IndexedPack> packs{{name(0xa1), &newer}, {name(0xa2), &older}};
  const auto index = PackIndex::parse(multi_pack_index_of(format, packs));
  EXPECT_EQ(index.pack_names(), (std::vector<PackName>{name(0xa1), name(0xa2)}));
  ASSERT_EQ(index.size(), 6u);
  EXPECT_EQ(index.find(id(format, 0x00, 7)), (IndexEntry{id(format, 0x00, 7), ObjectType::tree, 33, 0, 500}));
  EXPECT_EQ(index.find(id(format, 0x42, 1)), (IndexEntry{id(format, 0x42, 1), ObjectType::blob, 8, 0, 12}));
  for (const auto& entry : in_one_pack(format)) {
    if (entry.id == id(format, 0x00, 7)) continue;
    auto expected = entry;
    expected.pack = 1;
    EXPECT_EQ(index.find(entry.id), expected);
  }
}

TEST(GitPackIndex, AMultiPackIndexIsBuiltOnlyFromPacksIndexesOfItsFormat) {
  const auto one = PackIndex::parse(encode_pack_index(ObjectFormat::sha1, stored(), in_one_pack(ObjectFormat::sha1)));
  const auto wide = PackIndex::parse(encode_pack_index(ObjectFormat::sha256, stored(), in_one_pack(ObjectFormat::sha256)));
  const auto multi = PackIndex::parse(encode_multi_pack_index(ObjectFormat::sha1, three_packs, spread(ObjectFormat::sha1)));
  EXPECT_THROW(multi_pack_index_of(ObjectFormat::sha1, std::vector<IndexedPack>{{name(1), &wide}}), std::invalid_argument);
  EXPECT_THROW(multi_pack_index_of(ObjectFormat::sha1, std::vector<IndexedPack>{{name(1), &multi}}), std::invalid_argument);
  EXPECT_THROW(multi_pack_index_of(ObjectFormat::sha1, std::vector<IndexedPack>{{name(1), &one}, {name(1), &one}}), std::invalid_argument);
  EXPECT_THROW(multi_pack_index_of(ObjectFormat::sha1, std::vector<IndexedPack>{{name(1), nullptr}}), std::invalid_argument);
  EXPECT_EQ(PackIndex::parse(multi_pack_index_of(ObjectFormat::sha1, {})).size(), 0u);
}

TEST(GitPackIndex, AnEmptyIndexFindsNothing) {
  // The empty pack: its header and checksum, in one piece.
  const PackBytes empty{32, 1 << 24, {name(9)}};
  for (const auto& bytes : {encode_pack_index(ObjectFormat::sha1, empty, {}), encode_multi_pack_index(ObjectFormat::sha1, {}, {})}) {
    const auto index = PackIndex::parse(bytes);
    EXPECT_EQ(index.size(), 0u);
    EXPECT_FALSE(index.find(id(ObjectFormat::sha1, 1, 1)));
  }
}

TEST(GitPackIndex, AnIdOfTheOtherFormatIsNotFound) {
  const auto index = PackIndex::parse(encode_multi_pack_index(ObjectFormat::sha1, three_packs, spread(ObjectFormat::sha1)));
  EXPECT_FALSE(index.find(id(ObjectFormat::sha256, 0x00, 7)));
}

TEST(GitPackIndex, EncodingRefusesWhatCannotBeAnIndex) {
  auto twice = spread(ObjectFormat::sha1);
  twice.push_back(twice.front());
  EXPECT_THROW(encode_multi_pack_index(ObjectFormat::sha1, three_packs, twice), std::invalid_argument);
  const std::vector<PackName> two(three_packs.begin(), three_packs.begin() + 2);
  EXPECT_THROW(encode_multi_pack_index(ObjectFormat::sha1, two, spread(ObjectFormat::sha1)), std::invalid_argument);
  EXPECT_THROW(encode_multi_pack_index(ObjectFormat::sha256, three_packs, spread(ObjectFormat::sha1)), std::invalid_argument);
  const std::vector<PackName> repeated{name(1), name(2), name(1)};
  EXPECT_THROW(encode_multi_pack_index(ObjectFormat::sha1, repeated, spread(ObjectFormat::sha1)), std::invalid_argument);
  // A pack's index holds pack 0 only.
  EXPECT_THROW(encode_pack_index(ObjectFormat::sha1, stored(), spread(ObjectFormat::sha1)), std::invalid_argument);
}

TEST(GitPackIndex, APacksBytesMustHoldItsEntries) {
  const auto sha1 = ObjectFormat::sha1;
  const auto entries = in_one_pack(sha1);
  auto pack = stored();
  pack.pieces.pop_back();  // one short of the length
  EXPECT_THROW(encode_pack_index(sha1, pack, entries), std::invalid_argument);
  pack = stored();
  pack.pieces.push_back(name(0xee));  // one past it
  EXPECT_THROW(encode_pack_index(sha1, pack, entries), std::invalid_argument);
  EXPECT_THROW(encode_pack_index(sha1, PackBytes{32, 0, {}}, {}), std::invalid_argument);               // pieces of no bytes
  EXPECT_THROW(encode_pack_index(sha1, PackBytes{31, 1 << 24, {name(1)}}, {}), std::invalid_argument);  // shorter than header and checksum
  // An entry in the header, and one in the checksum.
  EXPECT_THROW(encode_pack_index(sha1, PackBytes{100, 1 << 24, {name(1)}}, {{entries[0].id, ObjectType::blob, 1, 0, 11}}), std::invalid_argument);
  EXPECT_THROW(encode_pack_index(sha1, PackBytes{100, 1 << 24, {name(1)}}, {{entries[0].id, ObjectType::blob, 1, 0, 80}}), std::invalid_argument);
  EXPECT_NO_THROW(encode_pack_index(sha1, PackBytes{100, 1 << 24, {name(1)}}, {{entries[0].id, ObjectType::blob, 1, 0, 79}}));
  // Pieces of exactly the length: no empty last piece.
  EXPECT_EQ(PackIndex::parse(encode_pack_index(sha1, PackBytes{64, 32, {name(1), name(2)}}, {})).pack_bytes().pieces.size(), 2u);
  EXPECT_THROW(encode_pack_index(sha1, PackBytes{64, 32, {name(1), name(2), name(3)}}, {}), std::invalid_argument);
}

TEST(GitPackIndex, ParsingRefusesEveryMalformation) {
  const auto good = encode_multi_pack_index(ObjectFormat::sha1, three_packs, spread(ObjectFormat::sha1));
  // Header: magic 0-3, version 4-7, format 8, kind 9, zeros 10-11, packs
  // 12-15, count 16-19; then three names, the fan-out, and five entries.
  const size_t names = 20;
  const size_t fanout = names + 3 * 32;
  const size_t ids = fanout + 256 * 4;
  const size_t types = ids + 5 * 20;
  const size_t pack_numbers = types + 5;
  ASSERT_EQ(good.size(), pack_numbers + 5 * (4 + 8 + 8));
  std::vector<std::vector<uint8_t>> bad;
  const auto with = [&good](size_t at, uint8_t value) {
    auto out = good;
    out[at] = value;
    return out;
  };
  bad.push_back(with(0, 'X'));                // magic
  bad.push_back(with(7, 2));                  // version 2
  bad.push_back(with(8, 3));                  // object format
  bad.push_back(with(9, 3));                  // kind
  bad.push_back(with(9, 1));                  // a pack's index of three packs
  bad.push_back(with(10, 1));                 // reserved bytes
  bad.push_back(with(19, 6));                 // count past the bytes
  bad.push_back(with(fanout + 4 * 3, 0xff));  // fan-out not increasing
  // Sorted, the ids begin 00 01, 00 07, 80 01, 80 02, ff 01.
  bad.push_back(with(ids + 20 + 1, 0x00));   // the second id now below the first
  bad.push_back(with(ids + 2 * 20, 0x7f));   // still increasing, but under the wrong fan-out byte
  bad.push_back(with(types, 0));             // no type
  bad.push_back(with(types + 1, 5));         // a type pack entries never have
  bad.push_back(with(types + 2, 6));         // a delta is not an object's type
  bad.push_back(with(pack_numbers + 3, 3));  // a pack number not below the pack count
  // The third name replaced by the first.
  std::vector<uint8_t> repeated(good.begin(), good.begin() + names + 2 * 32);
  repeated.insert(repeated.end(), good.begin() + names, good.begin() + names + 32);
  repeated.insert(repeated.end(), good.begin() + fanout, good.end());
  bad.push_back(repeated);                                            // a pack named twice
  bad.push_back(std::vector<uint8_t>(good.begin(), good.end() - 1));  // cut off
  auto longer = good;
  longer.push_back(0);
  bad.push_back(longer);  // trailing bytes
  bad.push_back({});
  // A pack's index: its length at 20, its piece size at 28, its pieces from 36.
  const auto single =
      encode_pack_index(ObjectFormat::sha1, PackBytes{100, 64, {name(1), name(2)}}, {{id(ObjectFormat::sha1, 1, 1), ObjectType::blob, 1, 0, 50}});
  ASSERT_NO_THROW(PackIndex::parse(single));
  const auto in_single = [&single](size_t at, uint8_t value) {
    auto out = single;
    out[at] = value;
    return out;
  };
  bad.push_back(in_single(15, 2));    // a pack's index of two packs
  bad.push_back(in_single(27, 200));  // a length of 200 takes four pieces of 64
  bad.push_back(in_single(27, 20));   // a length shorter than a pack's header and checksum
  bad.push_back(in_single(35, 0));    // a piece size of zero
  bad.push_back(in_single(35, 128));  // one piece of 128 holds the length, not two
  const size_t single_offsets = 36 + 2 * 32 + 256 * 4 + 20 + 1 + 4;
  bad.push_back(in_single(single_offsets + 7, 11));  // an entry in the pack's header
  bad.push_back(in_single(single_offsets + 7, 80));  // an entry in its checksum
  for (size_t index = 0; index < bad.size(); ++index) {
    SCOPED_TRACE(index);
    EXPECT_THROW(PackIndex::parse(bad[index]), MalformedIndex);
  }
}

}  // namespace
}  // namespace ilmarinen::git
