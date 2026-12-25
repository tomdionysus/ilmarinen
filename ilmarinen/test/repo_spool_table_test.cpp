//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A push's tables on the spool (repo/spool_table.h; the design of
// 2026-12-25, "pack bounds"): records come back whole and in order however
// many times the buffer filled and however many passes the merge took; the
// memory a table holds is its buffer's and its fence's, whatever its length;
// a disk that fails or a file cut short throws, naming the file; no file is
// left once a table is gone, however it ended; and the room refuses the write
// that would pass the reserve, and no write before it.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "ilmarinen/repo/spool_table.h"
#include "ilmarinen/test/fixtures/memory_spool.h"

namespace ilmarinen::repo {
namespace {

using testing::MemorySpool;
using Order = SpoolTable::Order;

const std::filesystem::path spool_dir = "/node/spool";
const std::filesystem::path table_path = spool_dir / "push-0011223344556677.table";

// A record of 12 bytes: an 8-byte key, big-endian, and 4 that name its place
// in the order it was written.
constexpr size_t width = 12;
using Record = std::array<uint8_t, width>;

Record record(uint64_t key, uint32_t place) {
  Record out{};
  for (size_t i = 0; i < 8; ++i) out[i] = static_cast<uint8_t>(key >> (56 - 8 * i));
  for (size_t i = 0; i < 4; ++i) out[8 + i] = static_cast<uint8_t>(place >> (24 - 8 * i));
  return out;
}

std::array<uint8_t, 8> key_of(uint64_t key) {
  const auto whole = record(key, 0);
  std::array<uint8_t, 8> out{};
  std::copy_n(whole.begin(), out.size(), out.begin());
  return out;
}

// `count` records in a fixed shuffled order, each key twice: 0, 0, 3, 3, 6 ...
std::vector<Record> shuffled(uint32_t count) {
  std::vector<Record> out;
  // 7919 is prime and divides no count used here, so every place comes once.
  for (uint32_t i = 0; i < count; ++i) {
    const auto place = static_cast<uint32_t>(uint64_t{i} * 7919 % count);
    out.push_back(record(uint64_t{place / 2} * 3, place));
  }
  return out;
}

// Four records to the buffer and two to a window, so merges are two ways and
// a thousand records take eight passes; a fence of eight.
constexpr SpoolTableOptions small{.buffer_bytes = 4 * width, .window_bytes = 2 * width, .fence_records = 8};

struct SpoolTableTest : ::testing::Test {
  MemorySpool files;
  SpoolRoom room{files, spool_dir, 0};

  static std::vector<Record> all(const SpoolTable& table) {
    SpoolTable::Reader reader(table);
    std::vector<Record> out;
    for (uint64_t i = 0; i < table.size(); ++i) {
      const auto at = reader.at(i);
      Record each{};
      std::copy(at.begin(), at.end(), each.begin());
      out.push_back(each);
    }
    return out;
  }
};

TEST_F(SpoolTableTest, RecordsComeBackInTheOrderAppended) {
  const auto records = shuffled(1000);
  SpoolTable table(files, room, table_path, width, Order::appended, small);
  for (const auto& each : records) table.append(each);
  table.seal();
  EXPECT_EQ(table.size(), 1000u);
  EXPECT_EQ(all(table), records);
}

TEST_F(SpoolTableTest, SortedRecordsComeBackInOrderAtEveryLength) {
  // Nothing, one, a full buffer and one past it, a whole number of runs, one
  // more, and lengths whose last pass merges a run with a short one.
  for (const uint32_t count : {0u, 1u, 4u, 5u, 8u, 9u, 16u, 17u, 33u, 1000u}) {
    auto records = shuffled(count);
    SpoolTable table(files, room, table_path, width, Order::sorted, small);
    for (const auto& each : records) table.append(each);
    table.seal();
    std::sort(records.begin(), records.end());
    EXPECT_EQ(all(table), records) << count;
  }
  EXPECT_TRUE(files.files().empty());
}

TEST_F(SpoolTableTest, ALookupFindsTheFirstRecordNotBelowItsKey) {
  for (const uint32_t count : {0u, 3u, 4u, 5u, 16u, 1000u}) {
    auto records = shuffled(count);
    SpoolTable table(files, room, table_path, width, Order::sorted, small);
    for (const auto& each : records) table.append(each);
    table.seal();
    std::sort(records.begin(), records.end());
    SpoolTable::Reader reader(table);
    for (uint64_t key = 0; key <= uint64_t{count} / 2 * 3 + 1; ++key) {
      const auto wanted = std::lower_bound(records.begin(), records.end(), record(key, 0)) - records.begin();
      ASSERT_EQ(reader.lower_bound(key_of(key)), static_cast<uint64_t>(wanted)) << "key " << key << " of " << count;
    }
  }
}

TEST_F(SpoolTableTest, TwoReadersReadApart) {
  const auto records = shuffled(100);
  SpoolTable table(files, room, table_path, width, Order::appended, small);
  for (const auto& each : records) table.append(each);
  table.seal();
  SpoolTable::Reader one(table);
  SpoolTable::Reader other(table, width);
  const auto first = one.at(0);
  const auto last = other.at(99);
  EXPECT_TRUE(std::equal(first.begin(), first.end(), records[0].begin()));
  EXPECT_TRUE(std::equal(last.begin(), last.end(), records[99].begin()));
  EXPECT_THROW((void)one.at(100), std::out_of_range);
}

TEST_F(SpoolTableTest, WhatFitsTheBufferMakesNoFile) {
  SpoolTable table(files, room, table_path, width, Order::sorted, small);
  for (const auto& each : shuffled(4)) table.append(each);
  table.seal();
  EXPECT_TRUE(files.files().empty());
  EXPECT_EQ(all(table).size(), 4u);
}

TEST_F(SpoolTableTest, TheMemoryHeldDoesNotGrowWithTheLength) {
  const size_t most = small.buffer_bytes + small.fence_records * width;
  for (const uint32_t count : {100u, 10000u}) {
    SpoolTable table(files, room, table_path, width, Order::sorted, small);
    for (const auto& each : shuffled(count)) {
      table.append(each);
      ASSERT_LE(table.held(), most);
    }
    table.seal();
    EXPECT_LE(table.held(), most) << count;
  }
}

TEST_F(SpoolTableTest, AFailedReadOrAFileCutShortThrowsNamingTheFile) {
  std::optional<SpoolTable> table;
  table.emplace(files, room, table_path, width, Order::appended, small);
  for (const auto& each : shuffled(100)) table->append(each);
  table->seal();
  const auto held = files.files();
  ASSERT_EQ(held.size(), 1u);
  const auto told = [&](uint64_t index) -> std::string {
    SpoolTable::Reader reader(*table);
    try {
      (void)reader.at(index);
    } catch (const std::runtime_error& e) {
      return e.what();
    }
    return "nothing";
  };
  files.fail_reads(held[0].filename().string(), 50 * width);
  EXPECT_EQ(told(0), "nothing");
  EXPECT_NE(told(99).find(held[0].string()), std::string::npos) << told(99);
  files.put(held[0], std::vector<uint8_t>(10 * width));
  EXPECT_NE(told(20).find(held[0].string()), std::string::npos) << told(20);
  table.reset();
  EXPECT_TRUE(files.files().empty());
}

TEST_F(SpoolTableTest, NoFileIsLeftWhereverItStopped) {
  // Dropped while it was being filled.
  {
    SpoolTable table(files, room, table_path, width, Order::sorted, small);
    for (const auto& each : shuffled(100)) table.append(each);
    EXPECT_FALSE(files.files().empty());
  }
  EXPECT_TRUE(files.files().empty());
  // A read that fails in the merge.
  {
    SpoolTable table(files, room, table_path, width, Order::sorted, small);
    for (const auto& each : shuffled(100)) table.append(each);
    files.fail_reads(".0", 50 * width);
    EXPECT_THROW(table.seal(), std::runtime_error);
    EXPECT_FALSE(files.files().empty());
  }
  EXPECT_TRUE(files.files().empty());
  // A write that fails while it is being filled.
  files.fail_writes_past(20 * width);
  {
    SpoolTable table(files, room, table_path, width, Order::sorted, small);
    EXPECT_THROW(for (const auto& each : shuffled(100)) table.append(each), std::runtime_error);
    EXPECT_FALSE(files.files().empty());
  }
  EXPECT_TRUE(files.files().empty());
}

TEST(SpoolRoomTest, WhatIsLeftAboveTheReserveIsTakenAndNotAByteMore) {
  MemorySpool files;
  files.set_free(1500);
  SpoolRoom room(files, spool_dir, 1000, 64);
  EXPECT_NO_THROW(room.take(500));
  SpoolRoom other(files, spool_dir, 1000, 64);
  EXPECT_THROW(other.take(501), SpoolFull);
  files.set_free(999);
  SpoolRoom none(files, spool_dir, 1000, 64);
  EXPECT_THROW(none.take(1), SpoolFull);
}

TEST(SpoolRoomTest, WritesOneAfterAnotherStopAtTheReserve) {
  MemorySpool files;
  files.set_capacity(1500);
  SpoolRoom room(files, spool_dir, 1000, 64);
  const auto file = files.create(spool_dir / "push-0011223344556677.pack");
  uint64_t written = 0;
  EXPECT_THROW(
      while (written < 1500) {
        room.take(7);
        file->write(std::vector<uint8_t>(7));
        written += 7;
      },
      SpoolFull);
  // 71 writes of 7 are 497; one more would leave 996.
  EXPECT_EQ(written, 497u);
}

TEST_F(SpoolTableTest, ATableTakesItsWritesFromTheRoom) {
  // Room for one copy of the records and not for the merge's second.
  files.set_capacity(1000 + 150 * width);
  SpoolRoom tight(files, spool_dir, 1000, 64);
  {
    SpoolTable table(files, tight, table_path, width, Order::sorted, small);
    for (const auto& each : shuffled(100)) table.append(each);
    EXPECT_THROW(table.seal(), SpoolFull);
  }
  EXPECT_TRUE(files.files().empty());
}

}  // namespace
}  // namespace ilmarinen::repo
