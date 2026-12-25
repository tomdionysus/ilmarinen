//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Reading a pack (gitformat-pack; git-index-pack(1)), against packs git
// itself wrote: `git pack-objects` of three commits, a tag, three trees and
// three versions of one file, once with ofs-deltas (--delta-base-offset) and
// once with ref-deltas, and a thin pack (--thin) of the last commit whose
// blob is a delta on the previous version's, outside the pack. Every entry,
// offset, length, id and chain depth below is `git verify-pack -v`'s, and
// each checksum the pack's name `git index-pack` gave it. The design's
// section 6.2 bounds (object count, pack bytes, inflated size, delta depth)
// are each shown refusing; so is everything gitformat-pack does not allow.

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "dannan/encoding/zlib.h"
#include "ilmarinen/git/delta.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/test/fixtures/table_resolver.h"

namespace ilmarinen::git {
namespace {

std::vector<uint8_t> fixture(const std::string& name) {
  std::ifstream in(std::string(ILMARINEN_TEST_FIXTURES) + "/pack/" + name, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

ObjectId id(std::string_view hex) { return *ObjectId::from_hex(ObjectFormat::sha1, hex); }

std::vector<PackEntry> scan(std::span<const uint8_t> pack, size_t piece, PackLimits limits = {}) {
  PackScanner scanner(ObjectFormat::sha1, limits);
  std::vector<PackEntry> entries;
  for (size_t at = 0; at < pack.size(); at += piece) scanner.feed(pack.subspan(at, std::min(piece, pack.size() - at)), entries);
  scanner.finish();
  return entries;
}

struct Expected {
  uint64_t offset;
  const char* id;
  ObjectType type;
  uint64_t size;
  uint64_t length;
  uint32_t depth;
};

// git verify-pack -v of ofs.pack; ref.pack differs only in the two deltas'
// lengths (36, a base id where ofs.pack has a 2-byte offset) and offsets.
const std::vector<Expected> ofs_pack = {
    {12, "dd10169b118d85af896040f7d7e0c171693d47c0", ObjectType::commit, 202, 144, 0},
    {156, "d693c03b276bfa7e0936f7edddd61976c9525a3a", ObjectType::tag, 125, 120, 0},
    {276, "c362222a3041ae03b4739af54bfb03882864b7b5", ObjectType::commit, 200, 141, 0},
    {417, "0fabebec2ba4bdc436ffbea2ab5883dcd2684e72", ObjectType::commit, 152, 110, 0},
    {527, "1921f804f191996082d7ef40e72ee79499f63cdb", ObjectType::tree, 29, 40, 0},
    {567, "8e178a30d80e1f1344bd794e811c48f151f5bbd4", ObjectType::tree, 29, 40, 0},
    {607, "164497346737187f75a6ed9f5449024fa99be143", ObjectType::tree, 29, 40, 0},
    {647, "e695afa1839ab771546774b9728ec1baebce4bab", ObjectType::blob, 4157, 253, 0},
    {900, "1a97f5ed1f4c7ddb3d59bd461e8ead75c28332ef", ObjectType::blob, 4145, 18, 1},
    {918, "417cced7825d9221885e9c8d578406e61a98a34f", ObjectType::blob, 4131, 18, 1},
};

TEST(GitPack, ScansGitsPackInAnyPieces) {
  const auto pack = fixture("ofs.pack");
  ASSERT_EQ(pack.size(), 956u);
  for (const size_t piece : {size_t{1}, size_t{7}, size_t{100}, pack.size()}) {
    SCOPED_TRACE(piece);
    const auto entries = scan(pack, piece);
    ASSERT_EQ(entries.size(), ofs_pack.size());
    for (size_t i = 0; i < entries.size(); ++i) {
      EXPECT_EQ(entries[i].offset, ofs_pack[i].offset);
      EXPECT_EQ(entries[i].length, ofs_pack[i].length);
      if (ofs_pack[i].depth == 0) {
        EXPECT_EQ(entries[i].id, id(ofs_pack[i].id));
        EXPECT_EQ(entries[i].size, ofs_pack[i].size);
      } else {
        EXPECT_EQ(entries[i].kind, PackEntryKind::ofs_delta);
        EXPECT_EQ(entries[i].size, 7u);
        EXPECT_EQ(entries[i].base_offset, 647u);
        EXPECT_FALSE(entries[i].id);
      }
    }
  }
}

TEST(GitPack, ItsChecksumIsGitsNameForIt) {
  PackScanner scanner(ObjectFormat::sha1, {});
  std::vector<PackEntry> entries;
  const auto pack = fixture("ofs.pack");
  scanner.feed(pack, entries);
  EXPECT_TRUE(scanner.finished());
  EXPECT_EQ(scanner.object_count(), 10u);
  ASSERT_TRUE(scanner.checksum());
  EXPECT_EQ(scanner.checksum()->hex(), "374c26d2605aed1c030d5844a777184489bf3a0c");
}

void expect_resolved(const ResolvedPack& resolved, const std::vector<Expected>& expected, bool ofs) {
  ASSERT_EQ(resolved.objects.size(), expected.size());
  for (size_t i = 0; i < expected.size(); ++i) {
    SCOPED_TRACE(expected[i].id);
    if (ofs) {
      EXPECT_EQ(resolved.objects[i].offset, expected[i].offset);
    }
    EXPECT_EQ(resolved.objects[i].id, id(expected[i].id));
    EXPECT_EQ(resolved.objects[i].type, expected[i].type);
    EXPECT_EQ(resolved.objects[i].size, expected[i].size);
    EXPECT_EQ(resolved.objects[i].depth, expected[i].depth);
  }
  EXPECT_TRUE(resolved.outside_bases.empty());
}

TEST(GitPack, ResolvesOfsDeltasAsGitDoes) {
  const auto pack = fixture("ofs.pack");
  const auto entries = scan(pack, pack.size());
  expect_resolved(repo::testing::resolve_deltas(ObjectFormat::sha1, entries, memory_reader(pack, ObjectFormat::sha1, 1 << 20), {}, {}), ofs_pack, true);
}

TEST(GitPack, ResolvesRefDeltasAsGitDoes) {
  const auto pack = fixture("ref.pack");
  const auto entries = scan(pack, 13);
  ASSERT_EQ(entries.size(), 10u);
  EXPECT_EQ(entries[8].kind, PackEntryKind::ref_delta);
  EXPECT_EQ(entries[8].base_id, id("e695afa1839ab771546774b9728ec1baebce4bab"));
  EXPECT_EQ(entries[8].length, 36u);
  EXPECT_EQ(entries[9].offset, 936u);
  expect_resolved(repo::testing::resolve_deltas(ObjectFormat::sha1, entries, memory_reader(pack, ObjectFormat::sha1, 1 << 20), {}, {}), ofs_pack, false);
}

// A push's checks see each object they want once, with the content its id
// hashes: here every commit, tag and tree, and the one blob whose id is
// asked for, a delta at depth 1, but not the blobs not asked for.
TEST(GitPack, ShowsTheVisitorEachObjectItWantsOnce) {
  const auto pack = fixture("ofs.pack");
  const auto entries = scan(pack, pack.size());
  const auto delta_blob = id("1a97f5ed1f4c7ddb3d59bd461e8ead75c28332ef");
  std::map<ObjectId, int> seen;
  ObjectVisitor visitor{[&](ObjectType type, const ObjectId& object) { return type != ObjectType::blob || object == delta_blob; },
                        [&](const ResolvedObject& object, std::span<const uint8_t> content) {
                          EXPECT_EQ(object_id(ObjectFormat::sha1, object.type, content), object.id);
                          EXPECT_EQ(content.size(), object.size);
                          ++seen[object.id];
                        }};
  repo::testing::resolve_deltas(ObjectFormat::sha1, entries, memory_reader(pack, ObjectFormat::sha1, 1 << 20), {}, {}, visitor);
  std::map<ObjectId, int> expected;
  for (const auto& row : ofs_pack) {
    if (row.type != ObjectType::blob) expected[id(row.id)] = 1;
  }
  expected[delta_blob] = 1;
  EXPECT_EQ(seen, expected);
}

TEST(GitPack, ResolvesAThinPackWithTheRepositorysBase) {
  const auto pack = fixture("thin.pack");
  const auto entries = scan(pack, pack.size());
  ASSERT_EQ(entries.size(), 3u);
  const auto reader = memory_reader(pack, ObjectFormat::sha1, 1 << 20);
  // The base is not in the pack: without the repository, it cannot resolve.
  EXPECT_THROW(repo::testing::resolve_deltas(ObjectFormat::sha1, entries, reader, {}, {}), MalformedPack);
  const auto base = id("1a97f5ed1f4c7ddb3d59bd461e8ead75c28332ef");
  std::vector<ObjectId> asked;
  const BaseLookup lookup = [&](const ObjectId& wanted) -> std::optional<OutsideObject> {
    asked.push_back(wanted);
    if (wanted != base) return std::nullopt;
    return OutsideObject{ObjectType::blob, fixture("thin-base.blob")};
  };
  const auto resolved = repo::testing::resolve_deltas(ObjectFormat::sha1, entries, reader, lookup, {});
  EXPECT_EQ(asked, std::vector<ObjectId>{base});
  EXPECT_EQ(resolved.outside_bases, std::vector<ObjectId>{base});
  std::vector<ObjectId> ids;
  for (const auto& object : resolved.objects) ids.push_back(object.id);
  EXPECT_NE(std::find(ids.begin(), ids.end(), id("e695afa1839ab771546774b9728ec1baebce4bab")), ids.end());
  EXPECT_NE(std::find(ids.begin(), ids.end(), id("dd10169b118d85af896040f7d7e0c171693d47c0")), ids.end());
  EXPECT_NE(std::find(ids.begin(), ids.end(), id("1921f804f191996082d7ef40e72ee79499f63cdb")), ids.end());
  // A lookup that does not hold it is refused, not guessed.
  const BaseLookup nothing = [](const ObjectId&) -> std::optional<OutsideObject> { return std::nullopt; };
  EXPECT_THROW(repo::testing::resolve_deltas(ObjectFormat::sha1, entries, reader, nothing, {}), MalformedPack);
}

TEST(GitPack, ADeltaChainPastTheDepthLimitIsRefused) {
  const auto pack = fixture("ofs.pack");
  const auto entries = scan(pack, pack.size());
  PackLimits limits;
  limits.max_delta_depth = 0;
  EXPECT_THROW(repo::testing::resolve_deltas(ObjectFormat::sha1, entries, memory_reader(pack, ObjectFormat::sha1, 1 << 20), {}, limits), MalformedPack);
}

void expect_refused(std::span<const uint8_t> pack, PackLimits limits = {}) {
  PackScanner scanner(ObjectFormat::sha1, limits);
  std::vector<PackEntry> entries;
  EXPECT_THROW(
      {
        scanner.feed(pack, entries);
        scanner.finish();
      },
      MalformedPack);
}

TEST(GitPack, RefusesWhatGitformatPackDoesNotAllow) {
  const auto pack = fixture("ofs.pack");
  auto signature = pack;
  signature[0] = 'Q';
  expect_refused(signature);
  auto version = pack;
  version[7] = 4;
  expect_refused(version);
  auto checksum = pack;
  checksum.back() ^= 1;
  expect_refused(checksum);
  auto after = pack;
  after.push_back(0);
  expect_refused(after);
  auto truncated = pack;
  truncated.pop_back();
  expect_refused(truncated);
  auto stream = pack;
  stream[700] ^= 0x55;  // inside the blob's stream
  expect_refused(stream);
  auto kind = pack;
  kind[12] = static_cast<uint8_t>((kind[12] & 0x8f) | (5 << 4));  // type 5 is reserved
  expect_refused(kind);
}

// ofs.pack with the first delta's offset back, 253 in two bytes at 901,
// spelled as another, and the pack's checksum made right again: what refuses
// it is its base.
std::vector<uint8_t> with_offset_back(uint8_t first, uint8_t second) {
  auto pack = fixture("ofs.pack");
  EXPECT_EQ(pack[901], 0x80);
  EXPECT_EQ(pack[902], 0x7d);
  pack[901] = first;
  pack[902] = second;
  Hasher hasher(ObjectFormat::sha1);
  hasher.update(std::span<const uint8_t>(pack).first(pack.size() - 20));
  const auto checksum = hasher.finish();
  std::copy(checksum.raw().begin(), checksum.raw().end(), pack.end() - 20);
  return pack;
}

TEST(GitPack, AnOfsDeltaOnWhatIsNoEntryIsRefused) {
  // As git wrote it, 253 back is the blob at 647.
  EXPECT_EQ(with_offset_back(0x80, 0x7d), fixture("ofs.pack"));
  // 252 back is inside that blob: the scanner passes it, the resolver does not.
  const auto pack = with_offset_back(0x80, 0x7c);
  const auto entries = scan(pack, pack.size());
  ASSERT_EQ(entries.size(), 10u);
  EXPECT_EQ(entries[8].base_offset, 648u);
  EXPECT_THROW(repo::testing::resolve_deltas(ObjectFormat::sha1, entries, memory_reader(pack, ObjectFormat::sha1, 1 << 20), {}, {}), MalformedPack);
  // 890 back is the pack's own header, and 1023 before the pack: the scanner
  // refuses both.
  expect_refused(with_offset_back(0x85, 0x7a));
  expect_refused(with_offset_back(0x86, 0x7f));
}

TEST(GitPack, RefusesAPackPastItsBounds) {
  const auto pack = fixture("ofs.pack");
  PackLimits objects;
  objects.max_objects = 9;
  expect_refused(pack, objects);
  PackLimits bytes;
  bytes.max_pack_bytes = pack.size() - 1;
  expect_refused(pack, bytes);
  PackLimits size;
  size.max_object_size = 4156;  // the blob is 4157 bytes
  expect_refused(pack, size);
}

// A pack of whole objects, written here as gitformat-pack says.
std::vector<uint8_t> pack_of(const std::vector<std::pair<ObjectType, std::string>>& objects) {
  std::vector<uint8_t> out = {'P', 'A', 'C', 'K', 0, 0, 0, 2, 0, 0, 0, static_cast<uint8_t>(objects.size())};
  for (const auto& [type, content] : objects) {
    uint64_t size = content.size();
    uint8_t byte = static_cast<uint8_t>((static_cast<uint8_t>(type) << 4) | (size & 0x0f));
    size >>= 4;
    while (size != 0) {
      out.push_back(byte | 0x80);
      byte = size & 0x7f;
      size >>= 7;
    }
    out.push_back(byte);
    const auto deflated = dannan::encoding::deflate({reinterpret_cast<const uint8_t*>(content.data()), content.size()});
    out.insert(out.end(), deflated.begin(), deflated.end());
  }
  Hasher hasher(ObjectFormat::sha1);
  hasher.update(out);
  const auto checksum = hasher.finish();
  out.insert(out.end(), checksum.raw().begin(), checksum.raw().end());
  return out;
}

TEST(GitPack, AnEmptyPackIsAPack) {
  const auto pack = pack_of({});
  EXPECT_TRUE(scan(pack, 1).empty());
}

TEST(GitPack, AnObjectTwiceIsRefused) {
  const auto pack = pack_of({{ObjectType::blob, "hello\n"}, {ObjectType::blob, "hello\n"}});
  const auto entries = scan(pack, pack.size());
  ASSERT_EQ(entries.size(), 2u);
  EXPECT_EQ(entries[0].id, id("ce013625030ba8dba906f756967f9e9ca394464a"));
  EXPECT_THROW(repo::testing::resolve_deltas(ObjectFormat::sha1, entries, memory_reader(pack, ObjectFormat::sha1, 1 << 20), {}, {}), MalformedPack);
}

TEST(GitPack, AnEmptyObjectAndALargeOneScan) {
  const std::string large(100000, 'x');  // past one 64 KiB inflate buffer
  const auto pack = pack_of({{ObjectType::blob, ""}, {ObjectType::blob, large}});
  const auto entries = scan(pack, 3);
  ASSERT_EQ(entries.size(), 2u);
  EXPECT_EQ(entries[0].id, id("e69de29bb2d1d6434b8b29ae775ad8c2e48c5391"));
  EXPECT_EQ(entries[1].size, large.size());
  EXPECT_EQ(entries[1].id, object_id(ObjectFormat::sha1, ObjectType::blob, {reinterpret_cast<const uint8_t*>(large.data()), large.size()}));
}

// Writing. A pack written here is read back by the scanner above, which the
// packs git wrote hold to git's format; and copying every stored stream of
// git's own pack verbatim gives back git's pack, byte for byte.

std::span<const uint8_t> as_bytes(const std::string& text) { return {reinterpret_cast<const uint8_t*>(text.data()), text.size()}; }

// An entry's zlib stream: its bytes after the header and base.
std::span<const uint8_t> stream_of(std::span<const uint8_t> pack, const PackEntry& entry) {
  auto bytes = pack.subspan(entry.offset, entry.length);
  size_t at = 0;
  while (bytes[at] & 0x80) ++at;
  ++at;
  if (entry.kind == PackEntryKind::ofs_delta) {
    while (bytes[at] & 0x80) ++at;
    ++at;
  } else if (entry.kind == PackEntryKind::ref_delta) {
    at += 20;
  }
  return bytes.subspan(at);
}

// An entry read at random, as a fetch reads a stored one: at every entry of
// git's packs the header says what the scanner read in passing, and the
// stream starts where it says.
TEST(GitPackEntry, EveryEntryOfGitsPacksReadsAsTheScannerReadIt) {
  for (const auto* name : {"ofs.pack", "ref.pack", "thin.pack"}) {
    SCOPED_TRACE(name);
    const auto pack = fixture(name);
    PackScanner scanner(ObjectFormat::sha1, {});
    std::vector<PackEntry> entries;
    scanner.feed(pack, entries);
    ASSERT_FALSE(entries.empty());
    for (const auto& entry : entries) {
      const auto bytes = std::span<const uint8_t>(pack).subspan(entry.offset);
      const auto header = parse_entry_header(ObjectFormat::sha1, entry.offset, bytes);
      ASSERT_TRUE(header.has_value()) << entry.offset;
      EXPECT_EQ(header->kind, entry.kind);
      EXPECT_EQ(header->size, entry.size);
      EXPECT_EQ(header->base_offset, entry.base_offset);
      EXPECT_EQ(header->base_id, entry.base_id);
      EXPECT_EQ(header->length + stream_of(pack, entry).size(), entry.length);
      // Short of its header, it asks for more.
      for (size_t cut = 0; cut < header->length; ++cut) EXPECT_EQ(parse_entry_header(ObjectFormat::sha1, entry.offset, bytes.first(cut)), std::nullopt);
      // A few bytes past it change nothing.
      const auto first = parse_entry_header(ObjectFormat::sha1, entry.offset, bytes.first(std::min(bytes.size(), max_entry_header)));
      ASSERT_TRUE(first.has_value());
      EXPECT_EQ(first->length, header->length);
    }
  }
}

TEST(GitPackEntry, RefusesWhatAStoredPackCannotHold) {
  const auto sha1 = ObjectFormat::sha1;
  // Type 5 is no entry; nor is 0.
  EXPECT_THROW(parse_entry_header(sha1, 12, std::vector<uint8_t>{0x50}), MalformedPack);
  EXPECT_THROW(parse_entry_header(sha1, 12, std::vector<uint8_t>{0x00}), MalformedPack);
  // A size past 64 bits.
  std::vector<uint8_t> huge{0xbf};
  for (int i = 0; i < 9; ++i) huge.push_back(0xff);
  huge.push_back(0x7f);
  EXPECT_THROW(parse_entry_header(sha1, 12, huge), MalformedPack);
  // An ofs-delta (type 6, size 1) whose base is zero back, before the pack's
  // first entry, or past 64 bits.
  EXPECT_THROW(parse_entry_header(sha1, 100, std::vector<uint8_t>{0x61, 0x00}), MalformedPack);
  EXPECT_THROW(parse_entry_header(sha1, 100, std::vector<uint8_t>{0x61, 0x59}), MalformedPack);  // 89 back: offset 11
  EXPECT_EQ(parse_entry_header(sha1, 100, std::vector<uint8_t>{0x61, 0x58})->base_offset, 12u);  // 88 back: the first entry
  std::vector<uint8_t> far{0x61};
  for (int i = 0; i < 10; ++i) far.push_back(0xff);
  far.push_back(0x7f);
  EXPECT_THROW(parse_entry_header(sha1, 100, far), MalformedPack);
}

TEST(GitPackWriter, CopyingGitsStoredStreamsGivesBackGitsPack) {
  for (const auto* name : {"ofs.pack", "ref.pack"}) {
    SCOPED_TRACE(name);
    const auto pack = fixture(name);
    const auto entries = scan(pack, pack.size());
    std::vector<uint8_t> written;
    PackWriter writer(ObjectFormat::sha1, static_cast<uint32_t>(entries.size()),
                      [&](std::span<const uint8_t> bytes) { written.insert(written.end(), bytes.begin(), bytes.end()); });
    for (const auto& entry : entries) {
      EXPECT_EQ(writer.copy_entry(entry.kind, entry.size, entry.base_offset, entry.base_id, stream_of(pack, entry)), entry.offset);
    }
    const auto checksum = writer.finish();
    EXPECT_EQ(written, pack);
    EXPECT_EQ(std::vector<uint8_t>(checksum.raw().begin(), checksum.raw().end()), std::vector<uint8_t>(pack.end() - 20, pack.end()));
  }
}

TEST(GitPackWriter, AStreamCopiedInPartsIsTheStreamCopiedWhole) {
  for (const auto* name : {"ofs.pack", "ref.pack"}) {
    SCOPED_TRACE(name);
    const auto pack = fixture(name);
    const auto entries = scan(pack, pack.size());
    std::vector<uint8_t> written;
    PackWriter writer(ObjectFormat::sha1, static_cast<uint32_t>(entries.size()),
                      [&](std::span<const uint8_t> bytes) { written.insert(written.end(), bytes.begin(), bytes.end()); });
    EXPECT_THROW(writer.copy_more(std::vector<uint8_t>{1}), std::logic_error);  // no entry begun
    for (const auto& entry : entries) {
      EXPECT_EQ(writer.begin_copy(entry.kind, entry.size, entry.base_offset, entry.base_id), entry.offset);
      const auto stream = stream_of(pack, entry);
      for (size_t at = 0; at < stream.size(); at += 7) writer.copy_more(std::span<const uint8_t>(stream).subspan(at, std::min<size_t>(7, stream.size() - at)));
    }
    EXPECT_EQ(writer.written(), pack.size() - 20);
    writer.finish();
    EXPECT_EQ(written, pack);
    EXPECT_THROW(writer.copy_more(std::vector<uint8_t>{1}), std::logic_error);
  }
}

TEST(GitPackWriter, WritesWholeObjectsAndBothDeltasThatReadBack) {
  for (const auto format : {ObjectFormat::sha1, ObjectFormat::sha256}) {
    const std::string base(3000, 'a');
    std::string second = base;
    second.replace(1000, 5, "hello");
    std::string third = second;
    third.replace(2000, 5, "world");
    const auto ofs = *create_delta(as_bytes(base), as_bytes(second), 1000);
    const auto ref = *create_delta(as_bytes(second), as_bytes(third), 1000);
    const auto second_id = object_id(format, ObjectType::blob, as_bytes(second));

    std::vector<uint8_t> pack;
    size_t pieces = 0;
    PackWriter writer(format, 4, [&](std::span<const uint8_t> bytes) {
      ++pieces;
      pack.insert(pack.end(), bytes.begin(), bytes.end());
    });
    const auto at = writer.add_object(ObjectType::blob, as_bytes(base));
    EXPECT_EQ(at, 12u);
    writer.add_ofs_delta(at, ofs);
    writer.add_ref_delta(second_id, ref);
    writer.add_object(ObjectType::blob, {});
    const auto checksum = writer.finish();
    EXPECT_GT(pieces, 4u);

    PackScanner scanner(format, {});
    std::vector<PackEntry> entries;
    scanner.feed(pack, entries);
    ASSERT_TRUE(scanner.finished());
    EXPECT_EQ(scanner.checksum(), checksum);
    const auto resolved = repo::testing::resolve_deltas(format, entries, memory_reader(pack, format, 1 << 20), {}, {});
    ASSERT_EQ(resolved.objects.size(), 4u);
    EXPECT_EQ(resolved.objects[0].id, object_id(format, ObjectType::blob, as_bytes(base)));
    EXPECT_EQ(resolved.objects[1].id, second_id);
    EXPECT_EQ(resolved.objects[1].depth, 1u);
    EXPECT_EQ(resolved.objects[2].id, object_id(format, ObjectType::blob, as_bytes(third)));
    EXPECT_EQ(resolved.objects[2].depth, 2u);
    EXPECT_EQ(resolved.objects[3].id, object_id(format, ObjectType::blob, {}));

    const PackBytes stored{pack.size(), 1 << 24, {PackName{}}};
    const auto index = PackIndex::parse(index_of(format, resolved, stored));
    EXPECT_EQ(index.pack_bytes(), stored);
    EXPECT_EQ(index.size(), 4u);
    for (const auto& object : resolved.objects) EXPECT_EQ(index.find(object.id), (IndexEntry{object.id, object.type, object.size, 0, object.offset}));
    // The delta's entry carries its object's size, not the delta's.
    EXPECT_EQ(index.find(resolved.objects[2].id)->size, third.size());
  }
}

TEST(GitPackWriter, AnOfsDeltaFarBackSpellsItsOffsetAsGitDoes) {
  // Offsets past one, two and three bytes of git's encoding, each read back.
  std::vector<std::string> blobs;
  for (const size_t size : {size_t{10}, size_t{200}, size_t{20000}, size_t{3000000}}) {
    std::string blob(size, 'b');
    for (size_t i = 0; i < size; i += 7) blob[i] = static_cast<char>('a' + (i * 31 + size) % 26);  // not deflated away
    blobs.push_back(std::move(blob));
  }
  std::vector<uint8_t> pack;
  PackWriter writer(ObjectFormat::sha1, 8, [&](std::span<const uint8_t> bytes) { pack.insert(pack.end(), bytes.begin(), bytes.end()); }, 0);
  const auto first = writer.add_object(ObjectType::blob, as_bytes(blobs[0]));
  for (const auto& blob : blobs) writer.add_object(ObjectType::blob, as_bytes(blob + "x"));
  const auto target = blobs[0] + "y";
  const auto delta = *create_delta(as_bytes(blobs[0]), as_bytes(target), 1000);
  writer.add_ofs_delta(first, delta);
  writer.add_ofs_delta(first, *create_delta(as_bytes(blobs[0]), as_bytes(blobs[0] + "z"), 1000));
  writer.add_object(ObjectType::blob, {});
  // One past the count.
  EXPECT_THROW(writer.add_object(ObjectType::blob, {}), std::logic_error);
  writer.finish();
  PackLimits limits;
  limits.max_object_size = 1 << 22;
  const auto entries = scan(pack, 4096, limits);
  ASSERT_EQ(entries.size(), 8u);
  EXPECT_EQ(entries[5].base_offset, first);
  EXPECT_EQ(entries[6].base_offset, first);
  const auto resolved = repo::testing::resolve_deltas(ObjectFormat::sha1, entries, memory_reader(pack, ObjectFormat::sha1, 1 << 22), {}, limits);
  EXPECT_EQ(resolved.objects[5].id, object_id(ObjectFormat::sha1, ObjectType::blob, as_bytes(target)));
}

TEST(GitPackWriter, AnEmptyPackIsGitsEmptyPack) {
  std::vector<uint8_t> pack;
  PackWriter writer(ObjectFormat::sha1, 0, [&](std::span<const uint8_t> bytes) { pack.insert(pack.end(), bytes.begin(), bytes.end()); });
  writer.finish();
  EXPECT_EQ(pack, pack_of({}));
}

TEST(GitPackWriter, RefusesMisuse) {
  const auto sink = [](std::span<const uint8_t>) {};
  PackWriter short_of_it(ObjectFormat::sha1, 2, sink);
  short_of_it.add_object(ObjectType::blob, {});
  EXPECT_THROW(short_of_it.finish(), std::logic_error);
  PackWriter bad_base(ObjectFormat::sha1, 2, sink);
  const auto at = bad_base.add_object(ObjectType::blob, {});
  EXPECT_THROW(bad_base.add_ofs_delta(at + 1, {}), std::logic_error);
  EXPECT_THROW(bad_base.add_ref_delta(ObjectId::null(ObjectFormat::sha256), {}), std::logic_error);
  PackWriter done(ObjectFormat::sha1, 0, sink);
  done.finish();
  EXPECT_THROW(done.finish(), std::logic_error);
  EXPECT_THROW(done.add_object(ObjectType::blob, {}), std::logic_error);
  EXPECT_THROW(PackWriter(ObjectFormat::sha1, 0, sink, 10), std::logic_error);
}

}  // namespace
}  // namespace ilmarinen::git
