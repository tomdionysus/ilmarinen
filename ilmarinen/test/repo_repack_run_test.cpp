//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The geometric repack as maintenance runs it (TODO/2026-12-13-repack.md,
// "The roll-up" and "Tests"), on three simulated nodes:
// - test 1: a repository past `auto_packs` has its out-of-progression packs
//   rolled into one, the largest kept; every object reads back as it was on
//   every node, and the build that follows covers the new set;
// - test 2: an OFS_DELTA in a source moved to a new place in the rolled
//   pack reads back, its distance to its base held by the copy;
// - test 3: an object held by two sources is indexed once and served, and
//   the rolled pack's header counts every source's entries;
// - test 5: a push committed while a run copies is kept: its pack and the
//   rolled pack are both named afterwards, and nothing is lost;
// - test 6: two runs on the two sides of a split, node 0 alone and nodes 1
//   and 2: once healed, every node reads every object and names no more
//   packs than before either run, and the majority's side has rolled;
// - test 7: a clone that loaded its snapshot before the run reads every
//   object through that snapshot after the sources are withdrawn;
// - test 8: a factor below 2 is refused at start; `max_bytes` caps one run
//   and the next rolls the rest;
// - test 12: a spool short of the copy and its reserve refuses the repack,
//   logging the repository, the bytes needed and the bytes free, with
//   nothing written; a repack spool left behind is removed when the node's
//   maintenance first runs, and no other spool file is.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/status/log.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "ilmarinen/git/object.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/repo/maintenance.h"
#include "ilmarinen/repo/object_reader.h"
#include "ilmarinen/repo/serve.h"
#include "ilmarinen/repo/snapshot.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::repo {
namespace {

using testing::call;

const auto sha1 = git::ObjectFormat::sha1;
const git::ObjectId null = git::ObjectId::null(sha1);

RepoId a_repo() {
  RepoId repo;
  repo.bytes.fill(1);
  return repo;
}

std::string hex_of(const RepoId& repo) {
  auto prefix = repo_prefix(repo);
  if (!prefix.empty() && prefix.back() == '/') prefix.pop_back();
  return prefix;
}

// A pack of blobs with these contents, and their ids.
std::pair<std::vector<uint8_t>, std::vector<git::ObjectId>> blob_pack(const std::vector<std::string>& contents) {
  std::vector<uint8_t> pack;
  std::vector<git::ObjectId> ids;
  git::PackWriter writer(sha1, static_cast<uint32_t>(contents.size()), [&](std::span<const uint8_t> b) { pack.insert(pack.end(), b.begin(), b.end()); });
  for (const auto& content : contents) {
    const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(content.data()), content.size());
    writer.add_object(git::ObjectType::blob, bytes);
    ids.push_back(git::object_id(sha1, git::ObjectType::blob, bytes));
  }
  writer.finish();
  return {pack, ids};
}

void put_varint(std::vector<uint8_t>& out, uint64_t value) {
  do {
    uint8_t byte = value & 0x7f;
    value >>= 7;
    if (value) byte |= 0x80;
    out.push_back(byte);
  } while (value);
}

// A git delta: the whole of `base` (under 64 KiB) copied, then `tail`
// inserted (under 128 bytes).
std::vector<uint8_t> copy_then_insert(const std::string& base, const std::string& tail) {
  std::vector<uint8_t> delta;
  put_varint(delta, base.size());
  put_varint(delta, base.size() + tail.size());
  delta.push_back(0x80 | 0x10 | 0x20);  // copy from offset 0, two size bytes
  delta.push_back(static_cast<uint8_t>(base.size() & 0xff));
  delta.push_back(static_cast<uint8_t>(base.size() >> 8));
  delta.push_back(static_cast<uint8_t>(tail.size()));
  delta.insert(delta.end(), tail.begin(), tail.end());
  return delta;
}

class RepackRunTest : public testing::SimRepositories {
 protected:
  RepackRunTest() {
    MaintenanceOptions options;
    options.repack.auto_packs = 2;
    options.repack.spool = spool;
    for (size_t i = 0; i < nodes.size(); ++i) maintenance.push_back(make_maintenance(i, options));
  }

  std::shared_ptr<Maintenance> make_maintenance(size_t i, const MaintenanceOptions& options) {
    return Maintenance::make(stores.api(i), packs.at(i), files, world.io.get_executor(), dannan::status::ScopedLogger(sink, "maint"), options);
  }

  void create() { ASSERT_TRUE(commit(0, {CreateRepo{a_repo(), {sha1, "refs/heads/main"}}}).done()); }

  // The stored repository's pack on node 0, main at c3.
  void make() {
    create();
    const auto pack = store_pack(0, a_repo(), r.pack);
    ASSERT_TRUE(pack);
    ASSERT_TRUE(commit(0, {*pack, UpdateRef{a_repo(), "refs/heads/main", null, r.c3}}, true).done());
  }

  // A pack of blobs pushed through node `i`; their ids.
  std::vector<git::ObjectId> push_blobs(size_t i, const std::vector<std::string>& contents) {
    const auto [bytes, ids] = blob_pack(contents);
    const auto added = store_pack(i, a_repo(), bytes);
    EXPECT_TRUE(added);
    if (added) {
      converge(i, a_repo());
      const auto pushed = commit(i, {*added}, true);
      EXPECT_TRUE(pushed.done()) << pushed.why;
    }
    lengths.push_back(bytes.size());
    return ids;
  }

  // A pack of a blob and an OFS_DELTA blob on it, pushed through node 0;
  // the delta's id.
  git::ObjectId push_delta(const std::string& base, const std::string& tail) {
    std::vector<uint8_t> bytes;
    git::PackWriter writer(sha1, 2, [&](std::span<const uint8_t> b) { bytes.insert(bytes.end(), b.begin(), b.end()); });
    const auto base_offset = writer.add_object(git::ObjectType::blob, {reinterpret_cast<const uint8_t*>(base.data()), base.size()});
    writer.add_ofs_delta(base_offset, copy_then_insert(base, tail));
    writer.finish();
    const auto added = store_pack(0, a_repo(), bytes);
    EXPECT_TRUE(added);
    if (added) {
      const auto pushed = commit(0, {*added}, true);
      EXPECT_TRUE(pushed.done()) << pushed.why;
    }
    lengths.push_back(bytes.size());
    const auto target = base + tail;
    return git::object_id(sha1, git::ObjectType::blob, {reinterpret_cast<const uint8_t*>(target.data()), target.size()});
  }

  std::optional<Maintained> maintain(size_t i, std::shared_ptr<Maintenance> with = nullptr) {
    auto& m = with ? with : maintenance.at(i);
    return call<Maintained>(world, [&](auto executor, auto done) { m->maintain(repositories.at(i), a_repo(), executor, done); });
  }

  std::shared_ptr<const Snapshot> loaded(size_t i) {
    converge(i, a_repo());
    const auto got = call<SnapshotLoaded>(
        world, [&](auto executor, auto done) { load_snapshot(repositories.at(i), packs.at(i), a_repo(), true, deadline, executor, done); });
    if (!got || !got->finished) return nullptr;
    return got->snapshot;
  }

  // `ids` as node `i` reads them now: type, size and content.
  std::map<git::ObjectId, std::optional<Looked>> read_back(size_t i, const std::vector<git::ObjectId>& ids) {
    const auto snapshot = loaded(i);
    if (!snapshot) {
      ADD_FAILURE() << "node " << i << " could not load";
      return {};
    }
    return read_through(i, snapshot, ids);
  }

  // `ids` as node `i` reads them through `snapshot`, however old.
  std::map<git::ObjectId, std::optional<Looked>> read_through(size_t i, std::shared_ptr<const Snapshot> snapshot, const std::vector<git::ObjectId>& ids) {
    std::map<git::ObjectId, std::optional<Looked>> out;
    PackLayouts layouts(sha1, snapshot->packs);
    auto reader = std::make_shared<ObjectReader>(sha1, snapshot->locator(), layouts);
    std::vector<std::pair<git::ObjectId, bool>> wanted;
    for (const auto& id : ids) wanted.emplace_back(id, true);
    const auto read = call<ObjectsRead>(world, [&](auto executor, auto done) {
      read_objects(stored_ranges(packs.at(i), snapshot), reader, wanted, packs.at(i)->time(), deadline, executor, done);
    });
    if (!read || !read->finished) {
      ADD_FAILURE() << "node " << i << ": " << (read ? read->why : "never answered");
      return out;
    }
    for (const auto& [id, looked] : read->objects) out[id] = looked;
    return out;
  }

  // The first `length` bytes of the pack `name` in node `i`'s snapshot.
  std::vector<uint8_t> pack_head(size_t i, const git::PackName& name, uint64_t length) {
    const auto snapshot = loaded(i);
    if (!snapshot) return {};
    const auto got =
        call<RangeRead>(world, [&](auto executor, auto done) { packs.at(i)->read(snapshot->bytes_of(name), 0, length, deadline, executor, done); });
    if (!got || !got->finished) return {};
    return got->bytes;
  }

  // Starts node `i`'s maintenance without stepping the world; `ended` is
  // set when it answers.
  void start_maintain(size_t i, std::shared_ptr<std::optional<Maintained>> ended) {
    maintenance.at(i)->maintain(repositories.at(i), a_repo(), world.io.get_executor(), [ended](Maintained got) { *ended = std::move(got); });
  }

  // The stored repository and three pushes, through nodes 0, 1 and 2: four
  // packs, three of them out of progression. Every object's id.
  std::vector<git::ObjectId> four_packs() {
    make();
    auto ids = stored_ids();
    for (const auto& more : {push_blobs(0, {"one"}), push_blobs(1, {"two"}), push_blobs(2, {"three"})}) ids.insert(ids.end(), more.begin(), more.end());
    return ids;
  }

  std::vector<git::ObjectId> stored_ids() const { return {r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3}; }

  // Declared before the maintenance that writes to it.
  std::shared_ptr<dannan::test::RecordingSink> sink = std::make_shared<dannan::test::RecordingSink>();
  testing::StoredRepository r;
  std::vector<std::shared_ptr<Maintenance>> maintenance;
  std::vector<uint64_t> lengths;
};

TEST_F(RepackRunTest, PacksOutOfProgressionAreRolledUpAndEveryObjectReadsBack) {
  make();
  auto ids = stored_ids();
  for (const auto& more : {push_blobs(0, {"one"}), push_blobs(1, {"two"}), push_blobs(2, {"three"})}) ids.insert(ids.end(), more.begin(), more.end());
  const auto before = read_back(2, ids);
  ASSERT_EQ(before.size(), ids.size());
  for (const auto& [id, looked] : before) ASSERT_TRUE(looked) << id.hex();
  const auto largest = loaded(0)->packs.back().name;  // the oldest: the stored repository's

  const auto ran = maintain(0);
  ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
  EXPECT_EQ(ran->repacked, 1u);
  EXPECT_GE(ran->built, 1u);

  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto snapshot = loaded(i);
    ASSERT_TRUE(snapshot);
    ASSERT_EQ(snapshot->packs.size(), 2u) << "node " << i;
    EXPECT_EQ(snapshot->packs.back().name, largest) << "node " << i << ": the largest is kept";
    EXPECT_EQ(snapshot->packs.front().index->size(), 3u) << "node " << i;
    EXPECT_FALSE(snapshot->indexes_behind()) << "node " << i << ": the build covers the new set";
    const auto after = read_back(i, ids);
    ASSERT_EQ(after.size(), before.size());
    for (const auto& [id, looked] : before) {
      ASSERT_TRUE(after.at(id)) << "node " << i << ": " << id.hex();
      EXPECT_EQ(after.at(id)->type, looked->type) << id.hex();
      EXPECT_EQ(after.at(id)->size, looked->size) << id.hex();
      EXPECT_EQ(after.at(id)->content, looked->content) << id.hex();
    }
  }
  EXPECT_TRUE(files.files().empty()) << "the spool is removed";
}

TEST_F(RepackRunTest, AnOfsDeltaMovedByTheCopyReadsBack) {
  make();
  const std::string base = "the base of a delta, long enough that copying it is worth an instruction";
  push_blobs(0, {"first"});
  const auto delta = push_delta(base, " and its tail");
  push_blobs(0, {"last"});
  const auto base_id = git::object_id(sha1, git::ObjectType::blob, {reinterpret_cast<const uint8_t*>(base.data()), base.size()});

  const auto ran = maintain(0);
  ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
  ASSERT_EQ(ran->repacked, 1u);
  const auto snapshot = loaded(2);
  ASSERT_TRUE(snapshot);
  ASSERT_EQ(snapshot->packs.size(), 2u);
  const auto& rolled = *snapshot->packs.front().index;
  EXPECT_EQ(rolled.size(), 4u);
  const auto entry = rolled.find(delta);
  ASSERT_TRUE(entry);
  EXPECT_GT(entry->offset, lengths[0] - 20) << "the delta's source is not the first copied: its offsets moved";

  const auto read = read_back(2, {delta, base_id});
  ASSERT_TRUE(read.at(delta)) << "the delta is not read back";
  EXPECT_EQ(std::string(read.at(delta)->content.begin(), read.at(delta)->content.end()), base + " and its tail");
  ASSERT_TRUE(read.at(base_id));
  EXPECT_EQ(std::string(read.at(base_id)->content.begin(), read.at(base_id)->content.end()), base);
}

TEST_F(RepackRunTest, APushCommittedWhileARunCopiesIsKept) {
  auto ids = four_packs();
  bool closed = false;
  files.on_close([&](const std::filesystem::path& path) {
    if (path.filename().string().starts_with("repack-")) closed = true;
  });
  auto ended = std::make_shared<std::optional<Maintained>>();
  start_maintain(0, ended);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return closed || ended->has_value(); }));
  ASSERT_TRUE(closed) << "the run ended before its copy: " << (*ended ? (*ended)->why : "");
  const auto during = push_blobs(1, {"pushed during the run"});
  ids.insert(ids.end(), during.begin(), during.end());
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return ended->has_value(); }));
  ASSERT_TRUE((*ended)->finished) << (*ended)->why;
  EXPECT_EQ((*ended)->repacked, 1u);

  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto snapshot = loaded(i);
    ASSERT_TRUE(snapshot);
    EXPECT_EQ(snapshot->packs.size(), 3u) << "node " << i << ": the rolled pack, the largest and the push's";
    EXPECT_TRUE(std::any_of(snapshot->packs.begin(), snapshot->packs.end(), [&](const auto& pack) { return pack.index->size() == 3; }))
        << "node " << i << ": the rolled pack is named";
    EXPECT_TRUE(std::any_of(snapshot->packs.begin(), snapshot->packs.end(), [&](const auto& pack) { return pack.index->find(during.front()).has_value(); }))
        << "node " << i << ": the push's pack is named";
    const auto read = read_back(i, ids);
    for (const auto& id : ids) EXPECT_TRUE(read.count(id) && read.at(id)) << "node " << i << ": " << id.hex();
  }
}

TEST_F(RepackRunTest, TwoRunsOnTwoSidesOfASplitLeaveEveryObjectAndNoMorePacks) {
  const auto ids = four_packs();
  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto before = loaded(i);
    ASSERT_TRUE(before);
    ASSERT_EQ(before->packs.size(), 4u) << "node " << i;
  }
  nodes.network().partition({{0}, {1, 2}});
  auto alone = std::make_shared<std::optional<Maintained>>();
  auto majority = std::make_shared<std::optional<Maintained>>();
  start_maintain(0, alone);
  start_maintain(1, majority);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return alone->has_value() && majority->has_value(); })) << "a side's run never answered";
  EXPECT_TRUE((*majority)->finished) << (*majority)->why;
  EXPECT_EQ((*majority)->repacked, 1u) << "the majority's side rolls";
  nodes.network().heal();

  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto snapshot = loaded(i);
    ASSERT_TRUE(snapshot);
    EXPECT_LE(snapshot->packs.size(), 4u) << "node " << i;
    const auto read = read_back(i, ids);
    for (const auto& id : ids) EXPECT_TRUE(read.count(id) && read.at(id)) << "node " << i << ": " << id.hex();
  }
}

TEST_F(RepackRunTest, AStartedCloneReadsThroughItsSnapshotAfterTheSourcesAreWithdrawn) {
  const auto ids = four_packs();
  const auto held = loaded(2);  // the clone's, loaded before the run
  ASSERT_TRUE(held);
  ASSERT_EQ(held->packs.size(), 4u);

  const auto ran = maintain(0);
  ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
  ASSERT_EQ(ran->repacked, 1u);
  const auto now = loaded(2);
  ASSERT_TRUE(now);
  ASSERT_EQ(now->packs.size(), 2u) << "the sources are withdrawn";

  const auto read = read_through(2, held, ids);
  for (const auto& id : ids) EXPECT_TRUE(read.count(id) && read.at(id)) << id.hex() << " is not read through the clone's snapshot";
}

TEST_F(RepackRunTest, AnObjectHeldByTwoSourcesIsIndexedOnceAndServed) {
  make();
  const auto x = push_blobs(0, {"x"}).front();
  const auto xy = push_blobs(0, {"x", "y"});
  const auto z = push_blobs(0, {"z"}).front();
  ASSERT_EQ(xy.front(), x);

  const auto ran = maintain(0);
  ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
  ASSERT_EQ(ran->repacked, 1u);

  const auto snapshot = loaded(1);
  ASSERT_TRUE(snapshot);
  ASSERT_EQ(snapshot->packs.size(), 2u);
  const auto& rolled = snapshot->packs.front();
  EXPECT_EQ(rolled.index->size(), 3u) << "x is indexed once";
  const auto head = pack_head(1, rolled.name, 12);
  ASSERT_EQ(head.size(), 12u);
  EXPECT_EQ((uint32_t{head[8]} << 24) | (uint32_t{head[9]} << 16) | (uint32_t{head[10]} << 8) | head[11], 4u) << "the header counts every copy";
  const auto read = read_back(1, {x, xy.back(), z});
  for (const auto& [id, looked] : read) {
    ASSERT_TRUE(looked) << id.hex();
    EXPECT_EQ(looked->type, git::ObjectType::blob);
  }
  EXPECT_EQ(std::string(read.at(x)->content.begin(), read.at(x)->content.end()), "x");
}

TEST_F(RepackRunTest, AFactorBelowTwoIsRefusedAtStart) {
  MaintenanceOptions options;
  options.repack.spool = spool;
  options.repack.geometric_factor = 1;
  EXPECT_THROW((void)make_maintenance(0, options), std::invalid_argument);
  options.repack.geometric_factor = 0;
  EXPECT_THROW((void)make_maintenance(0, options), std::invalid_argument);
}

TEST_F(RepackRunTest, MaxBytesCapsARunAndTheNextRollsTheRest) {
  create();
  std::vector<git::ObjectId> ids;
  for (const auto* content : {"blob-0", "blob-1", "blob-2", "blob-3"}) ids.push_back(push_blobs(0, {content}).front());
  ASSERT_EQ(lengths.size(), 4u);
  MaintenanceOptions options;
  options.repack.spool = spool;
  options.repack.auto_packs = 1;
  options.repack.max_bytes = lengths[0] + lengths[1];
  auto capped = make_maintenance(0, options);

  const auto first = maintain(0, capped);
  ASSERT_TRUE(first && first->finished) << (first ? first->why : "never answered");
  EXPECT_EQ(first->repacked, 1u);
  EXPECT_EQ(loaded(0)->packs.size(), 3u) << "two rolled, two left";

  const auto second = maintain(0, capped);
  ASSERT_TRUE(second && second->finished) << (second ? second->why : "never answered");
  EXPECT_EQ(second->repacked, 1u);
  const auto snapshot = loaded(1);
  ASSERT_TRUE(snapshot);
  EXPECT_EQ(snapshot->packs.size(), 2u) << "the rest rolled by the next run";
  for (const auto& [id, looked] : read_back(1, ids)) EXPECT_TRUE(looked) << id.hex();
}

TEST_F(RepackRunTest, AShortSpoolRefusesTheRepackWithItsLogLine) {
  make();
  push_blobs(0, {"one"});
  push_blobs(0, {"two"});
  push_blobs(0, {"three"});
  files.set_free(uint64_t{1} << 20);  // the reserve alone is 1 GiB

  const auto ran = maintain(0);
  ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
  EXPECT_EQ(ran->repacked, 0u);
  EXPECT_EQ(loaded(0)->packs.size(), 4u);
  EXPECT_TRUE(files.files().empty()) << "nothing written";
  uint64_t needed = uint64_t{1} << 30;
  for (const auto length : lengths) needed += length;
  const auto line = hex_of(a_repo()) + " needs " + std::to_string(needed) + " spool bytes, " + std::to_string(uint64_t{1} << 20) + " free";
  EXPECT_EQ(sink->count(dannan::status::LogLevel::warn, line), 1u) << sink->text();
}

TEST_F(RepackRunTest, ARepackSpoolLeftBehindIsRemovedWhenMaintenanceFirstRuns) {
  make();
  const auto left = spool / ("repack-" + hex_of(a_repo()) + "-7");
  const auto other = spool / "receive-keep";
  files.put(left, {1, 2, 3});
  files.put(other, {4, 5, 6});
  const auto ran = maintain(0);
  ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
  EXPECT_EQ(files.files(), std::vector<std::filesystem::path>{other});
}

}  // namespace
}  // namespace ilmarinen::repo
