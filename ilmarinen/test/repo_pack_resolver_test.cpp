//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A received pack's records on the spool, and its deltas resolved over them
// (TODO/2026-12-25-pack-bounds.md, "Step 2, worked out"; tests 3 and 11):
// - the memory kept for a pack's objects is the same for a hundred thousand as
//   for a million, counted by what the tables hold;
// - a pack is resolved the same whether its tables fit memory or not;
// - an entry is resolved once, whatever the pack repeats;
// - a base the repository holds is no outside base when the pack holds it too,
//   in whatever order the pack names them;
// - a delta on an outside base may be the base of another the repository lacks;
// - a table that cannot be read fails with its path;
// - no table is left behind.

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "ilmarinen/git/delta.h"
#include "ilmarinen/git/object.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/repo/pack_resolver.h"
#include "ilmarinen/repo/pack_tables.h"
#include "ilmarinen/test/fixtures/memory_spool.h"
#include "ilmarinen/test/fixtures/table_resolver.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectFormat;
using git::ObjectId;
using git::ObjectType;

constexpr auto sha1 = ObjectFormat::sha1;

std::span<const uint8_t> bytes_of(const std::string& text) { return {reinterpret_cast<const uint8_t*>(text.data()), text.size()}; }
ObjectId blob_id(const std::string& content) { return git::object_id(sha1, ObjectType::blob, bytes_of(content)); }

// Version `n` of one file.
std::string version(int n) {
  std::string out(3000, 'a');
  for (int i = 1; i <= n; ++i) out.replace(static_cast<size_t>(i) * 20, 5, "v" + std::to_string(1000 + i));
  return out;
}
std::vector<uint8_t> delta(const std::string& from, const std::string& to) { return *git::create_delta(bytes_of(from), bytes_of(to), 1 << 20); }

struct Pack {
  std::vector<uint8_t> bytes;
  git::PackWriter writer;
  explicit Pack(uint32_t count) : writer(sha1, count, [this](std::span<const uint8_t> b) { bytes.insert(bytes.end(), b.begin(), b.end()); }) {}

  std::vector<git::PackEntry> entries() {
    writer.finish();
    git::PackScanner scanner(sha1, {});
    std::vector<git::PackEntry> out;
    scanner.feed(bytes, out);
    scanner.finish();
    return out;
  }
  git::EntryReader reader() const { return git::memory_reader(bytes, sha1, 1 << 20); }
};

// The repository's blobs, and which of them were asked for.
struct Held {
  std::map<ObjectId, std::string> blobs;
  std::vector<ObjectId> asked;
  explicit Held(const std::vector<std::string>& contents) {
    for (const auto& content : contents) blobs.emplace(blob_id(content), content);
  }
  git::BaseLookup lookup() {
    return [this](const ObjectId& id) -> std::optional<git::OutsideObject> {
      asked.push_back(id);
      const auto found = blobs.find(id);
      if (found == blobs.end()) return std::nullopt;
      const auto bytes = bytes_of(found->second);
      return git::OutsideObject{ObjectType::blob, {bytes.begin(), bytes.end()}};
    };
  }
};

std::vector<ObjectId> ids_of(const git::ResolvedPack& pack) {
  std::vector<ObjectId> out;
  for (const auto& object : pack.objects) out.push_back(object.id);
  return out;
}

ObjectId made_up_id(uint64_t number) {
  std::vector<uint8_t> raw(20);
  const uint64_t spread = number * 0x9E3779B97F4A7C15u;
  for (size_t i = 0; i < 8; ++i) {
    raw[i] = static_cast<uint8_t>(spread >> (56 - 8 * i));
    raw[12 + i] = static_cast<uint8_t>(number >> (56 - 8 * i));
  }
  return *ObjectId::from_raw(sha1, raw);
}

// The most the tables of a pack of `count` whole objects hold at any time.
size_t most_held(uint64_t count) {
  testing::MemorySpool files;
  SpoolRoom room(files, "/spool", 0);
  const TableSpace space{files, room, "/spool/push-test", {.buffer_bytes = size_t{64} << 10, .window_bytes = size_t{4} << 10, .fence_records = 256}};
  size_t most = 0;
  PackEntries entries(sha1, space);
  for (uint64_t number = 0; number < count; ++number) {
    git::PackEntry entry;
    entry.offset = 12 + number * 10;
    entry.length = 10;
    entry.size = 1;
    entry.id = made_up_id(number);
    entries.append(entry);
    most = std::max(most, entries.held());
  }
  entries.seal();
  PackObjects objects(sha1, space);
  const git::EntryReader none = [](const git::PackEntry&) -> std::vector<uint8_t> { throw std::logic_error("no object here is a base"); };
  EXPECT_TRUE(resolve_pack(entries, objects, none, {}, {}).empty());
  EXPECT_EQ(objects.size(), count);
  return std::max(most, entries.held() + objects.held());
}

TEST(PackResolver, KeepsTheSameMemoryForAMillionObjectsAsForAHundredThousand) { EXPECT_EQ(most_held(100'000), most_held(1'000'000)); }

TEST(PackResolver, ResolvesTheSameFromMemoryAsFromFiles) {
  // One whole object, a chain on it by offset, and a chain on that by id.
  Pack pack(40);
  auto at = pack.writer.add_object(ObjectType::blob, bytes_of(version(0)));
  for (int n = 1; n < 20; ++n) at = pack.writer.add_ofs_delta(at, delta(version(n - 1), version(n)));
  for (int n = 20; n < 40; ++n) pack.writer.add_ref_delta(blob_id(version(n - 1)), delta(version(n - 1), version(n)));
  const auto entries = pack.entries();

  const auto from_files = testing::resolve_deltas(sha1, entries, pack.reader(), {}, {});
  ASSERT_EQ(from_files.objects.size(), 40u);
  for (int n = 0; n < 40; ++n) {
    const auto& object = from_files.objects[static_cast<size_t>(n)];
    EXPECT_EQ(object.id, blob_id(version(n)));
    EXPECT_EQ(object.depth, static_cast<uint32_t>(n));
    EXPECT_EQ(object.size, version(n).size());
    EXPECT_EQ(object.offset, entries[static_cast<size_t>(n)].offset);
  }

  testing::MemorySpool files;
  SpoolRoom room(files, "/spool", 0);
  const TableSpace space{files, room, "/spool/push-test"};
  PackEntries scanned(sha1, space);
  for (const auto& entry : entries) scanned.append(entry);
  scanned.seal();
  PackObjects objects(sha1, space);
  EXPECT_TRUE(resolve_pack(scanned, objects, pack.reader(), {}, {}).empty());
  EXPECT_TRUE(files.files().empty());
  PackObjects::Reader resolved(objects);
  for (const auto& object : from_files.objects) {
    const auto found = resolved.find(object.id);
    ASSERT_TRUE(found);
    EXPECT_EQ(found->offset, object.offset);
    EXPECT_EQ(found->depth, object.depth);
  }
  EXPECT_FALSE(resolved.find(blob_id("not there")));
}

TEST(PackResolver, ResolvesAnEntryOnceWhateverThePackRepeats) {
  // Each version is there twice, so a resolver that followed every copy would
  // read the last ones 2^10 times.
  Pack pack(22);
  for (int copy = 0; copy < 2; ++copy) pack.writer.add_object(ObjectType::blob, bytes_of(version(0)));
  for (int n = 1; n <= 10; ++n)
    for (int copy = 0; copy < 2; ++copy) pack.writer.add_ref_delta(blob_id(version(n - 1)), delta(version(n - 1), version(n)));
  const auto entries = pack.entries();
  size_t reads = 0;
  const git::EntryReader counted = [&, reader = pack.reader()](const git::PackEntry& entry) {
    ++reads;
    return reader(entry);
  };
  EXPECT_THROW(testing::resolve_deltas(sha1, entries, counted, {}, {}), git::MalformedPack);
  EXPECT_LE(reads, entries.size());
}

// The client sent the second of three versions as a delta on the first, and the
// third as one on the second, not knowing the repository holds the second
// already. Completed with the second, the pack would hold it twice. Bases are
// asked for in order of id, so both orders are here: version 0's id is before
// version 1's, and version 1's after version 2's.
TEST(PackResolver, TakesNoOutsideBaseThePackHoldsToo) {
  ASSERT_LT(blob_id(version(0)), blob_id(version(1)));
  ASSERT_LT(blob_id(version(2)), blob_id(version(1)));
  for (const int from : {0, 1}) {
    for (const bool base_first : {true, false}) {
      SCOPED_TRACE(std::to_string(from) + (base_first ? ", base first" : ", base last"));
      const auto first = version(from), second = version(from + 1), third = version(from + 2);
      Pack pack(2);
      if (base_first) pack.writer.add_ref_delta(blob_id(first), delta(first, second));
      pack.writer.add_ref_delta(blob_id(second), delta(second, third));
      if (!base_first) pack.writer.add_ref_delta(blob_id(first), delta(first, second));
      Held held({first, second});
      const auto resolved = testing::resolve_deltas(sha1, pack.entries(), pack.reader(), held.lookup(), {});
      EXPECT_EQ(resolved.outside_bases, std::vector<ObjectId>{blob_id(first)});
      auto ids = ids_of(resolved);
      if (!base_first) std::reverse(ids.begin(), ids.end());
      EXPECT_EQ(ids, (std::vector<ObjectId>{blob_id(second), blob_id(third)}));
    }
  }
}

TEST(PackResolver, FollowsADeltaOnAnOutsideBaseToTheDeltasOnIt) {
  // Eight versions, each a delta by id on the one before, of which the
  // repository holds only the first: whatever order the ids have, it is the
  // one base used.
  Pack pack(8);
  for (int n = 8; n > 0; --n) pack.writer.add_ref_delta(blob_id(version(n - 1)), delta(version(n - 1), version(n)));
  const auto entries = pack.entries();
  Held held({version(0)});
  const auto resolved = testing::resolve_deltas(sha1, entries, pack.reader(), held.lookup(), {});
  EXPECT_EQ(resolved.outside_bases, std::vector<ObjectId>{blob_id(version(0))});
  EXPECT_EQ(resolved.objects.size(), 8u);
  auto asked = held.asked;
  std::sort(asked.begin(), asked.end());
  EXPECT_EQ(std::adjacent_find(asked.begin(), asked.end()), asked.end());

  Held nothing({});
  EXPECT_THROW(testing::resolve_deltas(sha1, entries, pack.reader(), nothing.lookup(), {}), git::MalformedPack);
}

TEST(PackResolver, NamesTheBasesNoWholeObjectOfThePackIs) {
  Pack pack(4);
  pack.writer.add_object(ObjectType::blob, bytes_of(version(0)));
  pack.writer.add_ref_delta(blob_id(version(0)), delta(version(0), version(1)));
  pack.writer.add_ref_delta(blob_id(version(5)), delta(version(5), version(6)));
  pack.writer.add_ref_delta(blob_id(version(5)), delta(version(5), version(7)));
  testing::MemorySpool files;
  SpoolRoom room(files, "/spool", 0);
  PackEntries scanned(sha1, {files, room, "/spool/push-test", testing::small_tables()});
  for (const auto& entry : pack.entries()) scanned.append(entry);
  scanned.seal();
  EXPECT_EQ(scanned.outside_candidates(), std::vector<ObjectId>{blob_id(version(5))});
}

TEST(PackResolver, FailsWithThePathOfATableItCannotReadAndLeavesNone) {
  testing::MemorySpool files;
  SpoolRoom room(files, "/spool", 0);
  {
    const TableSpace space{files, room, "/spool/push-test", testing::small_tables()};
    PackEntries entries(sha1, space);
    for (uint64_t number = 0; number < 100; ++number) {
      git::PackEntry entry;
      entry.offset = 12 + number * 10;
      entry.id = made_up_id(number);
      entries.append(entry);
    }
    entries.seal();
    PackObjects objects(sha1, space);
    files.fail_reads("entries.0", 45 * 50);
    try {
      resolve_pack(entries, objects, {}, {}, {});
      FAIL() << "resolved over a table that could not be read";
    } catch (const std::runtime_error& error) {
      EXPECT_NE(std::string(error.what()).find("/spool/push-test.entries.0"), std::string::npos) << error.what();
    }
    EXPECT_EQ(files.failed_reads(), 1u);
  }
  EXPECT_TRUE(files.files().empty());
}

}  // namespace
}  // namespace ilmarinen::repo
