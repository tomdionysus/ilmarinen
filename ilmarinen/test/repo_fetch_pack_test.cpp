//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The pack a fetch sends (repo/fetch_pack.h; design, section 4.5): every
// listed object once, in a pack git reads (gitformat-pack), with no base
// outside it; stored deltas reused where their base goes too, written after
// it, as ofs-deltas only for a client that takes them; any other delta
// rebuilt whole from its chain, within the chain's bound. Streamed in stored
// order: the header at once, then spans that never cross a piece, a bounded
// number at once, whatever order they are answered in.

#include <gtest/gtest.h>

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "ilmarinen/git/delta.h"
#include "ilmarinen/git/object.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/fetch_pack.h"
#include "ilmarinen/test/fixtures/stored_packs.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectFormat;
using git::ObjectId;
using git::ObjectType;
using git::PackIndex;
using git::PackName;

const auto sha1 = ObjectFormat::sha1;
using testing::as_bytes;
using Stored = testing::StoredPacks;

struct Read {
  std::vector<git::PackEntry> entries;
  git::ResolvedPack resolved;
  std::set<ObjectId> ids;
  std::optional<ObjectId> checksum;
};

// The written pack read back as a client reads it: no base from outside.
Read read_back(const std::vector<uint8_t>& pack) {
  Read out;
  git::PackScanner scanner(sha1, {});
  scanner.feed(pack, out.entries);
  scanner.finish();
  out.checksum = scanner.checksum();
  out.resolved = git::resolve_deltas(sha1, out.entries, git::memory_reader(pack, sha1, 1 << 20), {}, {});
  for (const auto& object : out.resolved.objects) out.ids.insert(object.id);
  return out;
}

size_t count_kind(const Read& read, git::PackEntryKind kind) {
  size_t n = 0;
  for (const auto& entry : read.entries) n += entry.kind == kind;
  return n;
}

std::vector<Listed> listed(const Stored& s, std::vector<ObjectId> ids) {
  std::vector<Listed> out;
  for (const auto& id : ids) out.push_back({id, id == s.t ? ObjectType::tree : ObjectType::blob});
  return out;
}

TEST(FetchPackTest, EveryObjectGoesOnceWithItsStoredDeltasReused) {
  Stored s;
  const auto locator = s.locator();
  std::vector<uint8_t> out;
  FetchPack pack(sha1, listed(s, {s.t, s.d2, s.d1, s.b0}), locator, s.packs(), [&](auto b) { out.insert(out.end(), b.begin(), b.end()); }, {.ofs_delta = true});
  s.run(pack);
  ASSERT_TRUE(pack.finished());
  const auto read = read_back(out);
  EXPECT_EQ(read.ids, (std::set<ObjectId>{s.t, s.d2, s.d1, s.b0}));
  EXPECT_EQ(read.entries.size(), 4u);
  EXPECT_EQ(read.checksum, pack.checksum());
  EXPECT_EQ(pack.reused_deltas(), 2u);
  EXPECT_EQ(pack.rebuilt(), 0u);
  // Both deltas went as ofs-deltas, each after its base.
  EXPECT_EQ(count_kind(read, git::PackEntryKind::ofs_delta), 2u);
}

TEST(FetchPackTest, AClientWithoutOfsDeltaGetsRefDeltas) {
  Stored s;
  const auto locator = s.locator();
  std::vector<uint8_t> out;
  FetchPack pack(sha1, listed(s, {s.b0, s.d1, s.d2}), locator, s.packs(), [&](auto b) { out.insert(out.end(), b.begin(), b.end()); });
  s.run(pack);
  const auto read = read_back(out);
  EXPECT_EQ(read.ids, (std::set<ObjectId>{s.b0, s.d1, s.d2}));
  EXPECT_EQ(count_kind(read, git::PackEntryKind::ofs_delta), 0u);
  EXPECT_EQ(count_kind(read, git::PackEntryKind::ref_delta), 2u);
  EXPECT_EQ(pack.reused_deltas(), 2u);
}

TEST(FetchPackTest, ADeltaWhoseBaseStaysBehindIsRebuiltWhole) {
  Stored s;
  const auto locator = s.locator();
  std::vector<uint8_t> out;
  FetchPack pack(sha1, listed(s, {s.d2}), locator, s.packs(), [&](auto b) { out.insert(out.end(), b.begin(), b.end()); }, {.ofs_delta = true});
  s.run(pack);
  const auto read = read_back(out);
  EXPECT_EQ(read.ids, std::set<ObjectId>{s.d2});
  EXPECT_EQ(read.entries[0].kind, git::PackEntryKind::blob);
  EXPECT_EQ(pack.rebuilt(), 1u);
  EXPECT_EQ(pack.reused_deltas(), 0u);
}

TEST(FetchPackTest, AThinPackSendsADeltaOnABaseTheClientHolds) {
  Stored s;
  const auto locator = s.locator();
  std::vector<uint8_t> out;
  FetchPackOptions options;
  options.ofs_delta = true;
  options.client_has = [&s](const ObjectId& id) { return id == s.d1; };
  FetchPack pack(sha1, listed(s, {s.d2}), locator, s.packs(), [&](auto b) { out.insert(out.end(), b.begin(), b.end()); }, options);
  s.run(pack);
  ASSERT_TRUE(pack.finished());
  EXPECT_EQ(pack.reused_deltas(), 1u);
  EXPECT_EQ(pack.rebuilt(), 0u);
  // The client completes it with d1, as `git index-pack --fix-thin` does.
  git::PackScanner scanner(sha1, {});
  std::vector<git::PackEntry> entries;
  scanner.feed(out, entries);
  ASSERT_EQ(entries.size(), 1u);
  EXPECT_EQ(entries[0].kind, git::PackEntryKind::ref_delta);
  EXPECT_EQ(entries[0].base_id, s.d1);
  const auto resolved = git::resolve_deltas(sha1, entries, git::memory_reader(out, sha1, 1 << 20),
                                            [&s](const ObjectId& id) -> std::optional<git::OutsideObject> {
                                              if (id == s.d1) return git::OutsideObject{ObjectType::blob, std::vector<uint8_t>(s.v1.begin(), s.v1.end())};
                                              return std::nullopt;
                                            },
                                            {});
  EXPECT_EQ(resolved.objects[0].id, s.d2);
  // A base the client does not hold is still rebuilt.
  std::vector<uint8_t> other;
  options.client_has = [](const ObjectId&) { return false; };
  FetchPack rebuilt(sha1, listed(s, {s.d2}), locator, s.packs(), [&](auto b) { other.insert(other.end(), b.begin(), b.end()); }, options);
  s.run(rebuilt);
  EXPECT_EQ(rebuilt.rebuilt(), 1u);
}

TEST(FetchPackTest, AChainCutBelowIsRebuiltWhereItIsCutAndReusedAbove) {
  Stored s;
  const auto locator = s.locator();
  std::vector<uint8_t> out;
  FetchPack pack(sha1, listed(s, {s.d2, s.d1}), locator, s.packs(), [&](auto b) { out.insert(out.end(), b.begin(), b.end()); }, {.ofs_delta = true});
  s.run(pack);
  const auto read = read_back(out);
  EXPECT_EQ(read.ids, (std::set<ObjectId>{s.d1, s.d2}));
  EXPECT_EQ(pack.rebuilt(), 1u);        // d1, whose base b0 stays behind
  EXPECT_EQ(pack.reused_deltas(), 1u);  // d2 on d1
}

TEST(FetchPackTest, AWholeObjectsStreamIsCopiedVerbatim) {
  Stored s;
  const auto locator = s.locator();
  std::vector<uint8_t> out;
  FetchPack pack(sha1, listed(s, {s.b0}), locator, s.packs(), [&](auto b) { out.insert(out.end(), b.begin(), b.end()); });
  s.run(pack);
  const auto read = read_back(out);
  // The stored entry, from its offset to the next, is the written one.
  const auto& stored = s.bytes.at(s.older);
  const auto at = s.indexes[0].find(s.b0)->offset;
  const auto next = s.indexes[0].find(s.d1)->offset;
  ASSERT_EQ(read.entries.size(), 1u);
  EXPECT_EQ(std::vector<uint8_t>(out.begin() + 12, out.begin() + 12 + static_cast<ptrdiff_t>(read.entries[0].length)),
            std::vector<uint8_t>(stored.begin() + static_cast<ptrdiff_t>(at), stored.begin() + static_cast<ptrdiff_t>(next)));
}

TEST(FetchPackTest, AnEmptyListIsAnEmptyPack) {
  Stored s;
  const auto locator = s.locator();
  std::vector<uint8_t> out;
  FetchPack pack(sha1, {}, locator, s.packs(), [&](auto b) { out.insert(out.end(), b.begin(), b.end()); });
  s.run(pack);
  ASSERT_TRUE(pack.finished());
  EXPECT_TRUE(read_back(out).ids.empty());
}

TEST(FetchPackTest, ThePacksHeaderGoesOutBeforeAnythingIsRead) {
  Stored s;
  const auto locator = s.locator();
  std::vector<uint8_t> out;
  FetchPack pack(sha1, listed(s, {s.t, s.d2, s.d1, s.b0}), locator, s.packs(), [&](auto b) { out.insert(out.end(), b.begin(), b.end()); });
  ASSERT_EQ(out.size(), 12u);
  EXPECT_EQ(std::string(out.begin(), out.begin() + 4), "PACK");
  EXPECT_EQ(out[11], 4);  // the count
  EXPECT_EQ(pack.total(), 4u);
  EXPECT_EQ(pack.written(), 0u);
}

// A pack of `entries` written by `write`, indexed at `piece_bytes`, as a
// pushed pack is stored.
struct OnePack {
  git::PackName name;
  std::vector<uint8_t> bytes;
  std::optional<PackIndex> index;

  OnePack(uint8_t n, uint32_t entries, uint64_t piece_bytes, const std::function<void(git::PackWriter&)>& write) : name(testing::pack_name(n)) {
    git::PackWriter writer(sha1, entries, [&](std::span<const uint8_t> b) { bytes.insert(bytes.end(), b.begin(), b.end()); });
    write(writer);
    writer.finish();
    git::PackScanner scanner(sha1, {});
    std::vector<git::PackEntry> scanned;
    scanner.feed(bytes, scanned);
    const auto resolved = git::resolve_deltas(sha1, scanned, git::memory_reader(bytes, sha1, 1 << 20), {}, {});
    std::vector<PackName> pieces((bytes.size() + piece_bytes - 1) / piece_bytes);
    for (size_t i = 0; i < pieces.size(); ++i) pieces[i] = testing::pack_name(static_cast<uint8_t>(100 + i));
    index = PackIndex::parse(git::index_of(sha1, resolved, git::PackBytes{bytes.size(), piece_bytes, pieces}));
  }
  Locator locator() const { return Locator(sha1, {name}, {}, {{name, &*index}}); }
  std::vector<git::IndexedPack> packs() const { return {{name, &*index}}; }
};

TEST(FetchPackTest, EntriesAreReadInStoredOrderInSpansThatNeverCrossAPiece) {
  // Twelve blobs of 400 incompressible-ish bytes, in pieces of 1000 bytes.
  std::vector<std::string> contents;
  for (int i = 0; i < 12; ++i) {
    std::string text;
    for (int j = 0; j < 400; ++j) text.push_back(static_cast<char>((i * 7919 + j * j * 31 + j) % 251));
    contents.push_back(text);
  }
  const OnePack stored(9, 12, 1000, [&](git::PackWriter& w) {
    for (const auto& text : contents) w.add_object(ObjectType::blob, as_bytes(text));
  });
  const auto locator = stored.locator();
  std::vector<Listed> list;
  for (auto it = contents.rbegin(); it != contents.rend(); ++it) list.push_back({git::object_id(sha1, ObjectType::blob, as_bytes(*it)), ObjectType::blob});
  std::vector<uint8_t> out;
  FetchPackOptions options;
  options.span_bytes = 300;
  options.spans_in_flight = 2;
  FetchPack pack(sha1, list, locator, stored.packs(), [&](auto b) { out.insert(out.end(), b.begin(), b.end()); }, options);
  std::vector<Range> all;
  for (int round = 0; round < 1000; ++round) {
    const auto ranges = pack.requests();
    if (ranges.empty()) break;
    EXPECT_LE(ranges.size(), 2u);
    for (const auto& range : ranges) {
      EXPECT_LE(range.length, 300u);
      EXPECT_EQ(range.offset / 1000, (range.offset + range.length - 1) / 1000) << "a span across a piece";
      all.push_back(range);
    }
    // Answered last first: the pack still comes out in order.
    for (auto it = ranges.rbegin(); it != ranges.rend(); ++it) pack.supply(*it, std::span<const uint8_t>(stored.bytes).subspan(it->offset, it->length));
  }
  ASSERT_TRUE(pack.finished());
  // One stretch, read in order from the first entry to the checksum.
  ASSERT_FALSE(all.empty());
  EXPECT_EQ(all.front().offset, 12u);
  for (size_t i = 1; i < all.size(); ++i) EXPECT_EQ(all[i].offset, all[i - 1].offset + all[i - 1].length);
  EXPECT_EQ(all.back().offset + all.back().length, stored.bytes.size() - 20);
  EXPECT_EQ(pack.written(), 12u);
  // Stored order is written order: the pack is the stored pack, byte for byte.
  EXPECT_EQ(out, stored.bytes);
  EXPECT_EQ(read_back(out).ids.size(), 12u);
}

TEST(FetchPackTest, ADeltaStoredBeforeItsBaseGoesAfterItAsADelta) {
  // As index-pack --fix-thin leaves a pushed pack: the bases appended last.
  Stored s;
  const auto delta = *git::create_delta(as_bytes(s.v1), as_bytes(s.v2), 1000);
  const OnePack stored(9, 2, 1 << 20, [&](git::PackWriter& w) {
    w.add_ref_delta(s.d1, delta);
    w.add_object(ObjectType::blob, as_bytes(s.v1));
  });
  const auto locator = stored.locator();
  for (const bool ofs : {false, true}) {
    SCOPED_TRACE(ofs);
    std::vector<uint8_t> out;
    FetchPack pack(sha1, {{s.d2, ObjectType::blob}, {s.d1, ObjectType::blob}}, locator, stored.packs(),
                   [&](auto b) { out.insert(out.end(), b.begin(), b.end()); }, {.ofs_delta = ofs});
    std::map<std::pair<uint64_t, uint64_t>, int> asked;
    for (int round = 0; round < 100 && !pack.finished(); ++round) {
      for (const auto& range : pack.requests()) {
        ++asked[{range.offset, range.length}];
        pack.supply(range, std::span<const uint8_t>(stored.bytes).subspan(range.offset, range.length));
      }
    }
    ASSERT_TRUE(pack.finished());
    EXPECT_EQ(pack.reused_deltas(), 1u);
    EXPECT_EQ(pack.rebuilt(), 0u);
    const auto read = read_back(out);
    EXPECT_EQ(read.ids, (std::set<ObjectId>{s.d1, s.d2}));
    ASSERT_EQ(read.entries.size(), 2u);
    EXPECT_EQ(read.entries[0].kind, git::PackEntryKind::blob);
    EXPECT_EQ(read.entries[1].kind, ofs ? git::PackEntryKind::ofs_delta : git::PackEntryKind::ref_delta);
  }
}

TEST(FetchPackTest, WhatCannotBeMadeIsRefused) {
  Stored s;
  const auto locator = s.locator();
  const auto sink = [](std::span<const uint8_t>) {};
  // An object no pack holds.
  const auto stray = git::object_id(sha1, ObjectType::blob, as_bytes("stray"));
  EXPECT_THROW(FetchPack(sha1, {{stray, ObjectType::blob}}, locator, s.packs(), sink), FetchPackError);
  // A listed type other than the stored one.
  EXPECT_THROW(FetchPack(sha1, {{s.b0, ObjectType::tree}}, locator, s.packs(), sink), FetchPackError);
  // A chain longer than the bound: d2 on d1 on b0, rebuilt, at depth 1.
  FetchPack deep(sha1, listed(s, {s.d2}), locator, s.packs(), sink, {.max_delta_depth = 1});
  EXPECT_THROW(s.run(deep), FetchPackError);
  // Stored bytes that are not what the index says.
  FetchPack garbled(sha1, listed(s, {s.b0}), locator, s.packs(), sink);
  const auto ranges = garbled.requests();
  ASSERT_FALSE(ranges.empty());
  const std::vector<uint8_t> junk(ranges[0].length, 0x50);  // type 5
  EXPECT_THROW(garbled.supply(ranges[0], junk), FetchPackError);
  // A range not asked for.
  FetchPack unasked(sha1, listed(s, {s.b0}), locator, s.packs(), sink);
  EXPECT_THROW(unasked.supply(Range{s.older, 0, 1}, std::vector<uint8_t>{0}), std::logic_error);
  // A pack's index missing.
  EXPECT_THROW(FetchPack(sha1, listed(s, {s.b0}), locator, {}, sink), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::repo
