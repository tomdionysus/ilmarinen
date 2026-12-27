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
//   every node, and the build that follows covers the new set; the pack a
//   clone of main is served afterwards is taken in by the real `git` as
//   `clone` takes it in (`index-pack --stdin --fix-thin`), and `git fsck
//   --full --strict` finds the clone clean;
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
// - test 9: a run whose copy is held (its blocking work parked) while the
//   stepped time passes several lease absence windows, the node a member
//   throughout, keeps the lease (another node asking finds it held) and
//   commits; the same run with its node split off past the window, while
//   another node, its copy of the record behind, takes the lease and rolls:
//   every node names that roll-up and the largest and reads every object
//   (the held run's commit refused waits on Dagda's fenced commit, skipped);
// - test 10: a pack rolled from sources sharing an object holds it once:
//   the real `git index-pack`, `git verify-pack` and `git index-pack
//   --strict` all accept it (Tom's (b));
// - test 12: a spool short of the copy and its reserve refuses the repack,
//   logging the repository, the bytes needed and the bytes free, with
//   nothing written; a repack spool left behind is removed when the node's
//   maintenance first runs, and no other spool file is.
// - a source whose bytes are known lost is left out and named, and the others
//   are rolled; one only out of reach ends the run, named, with none left out.
// A run whose lease ended while it copied (repo/work_leases.h) withdraws
// nothing: every source stays named, and the next run rolls them.

#include <gtest/gtest.h>
#include <sys/wait.h>

#include <algorithm>
#include <array>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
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
#include "dannan/test/fixtures/temp_dir.h"
#include "ilmarinen/git/object.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/v2.h"
#include "ilmarinen/repo/fetch_command.h"
#include "ilmarinen/repo/maintenance.h"
#include "ilmarinen/repo/object_reader.h"
#include "ilmarinen/repo/serve.h"
#include "ilmarinen/repo/snapshot.h"
#include "ilmarinen/repo/work_leases.h"
#include "ilmarinen/test/fixtures/scripted_work_leases.h"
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

// The real `git` run with `arguments` in `directory`, with no user or
// system configuration: its exit code and what it printed, both streams.
std::pair<int, std::string> run_git(const std::filesystem::path& directory, const std::string& arguments) {
  const std::string command =
      "cd '" + directory.string() + "' && env -i PATH=/usr/bin:/bin HOME='" + directory.string() + "' GIT_CONFIG_NOSYSTEM=1 git " + arguments + " 2>&1";
  FILE* pipe = popen(command.c_str(), "r");
  if (pipe == nullptr) return {-1, "popen failed"};
  std::string printed;
  std::array<char, 256> buffer{};
  while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) printed += buffer.data();
  const int status = pclose(pipe);
  return {WIFEXITED(status) ? WEXITSTATUS(status) : -1, printed};
}

// The pack in a v2 fetch response: side-band channel 1 after "packfile".
std::vector<uint8_t> pack_of(const std::string& response) {
  std::vector<uint8_t> pack;
  protocol::PktLineReader reader;
  reader.feed(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(response.data()), response.size()));
  bool in_pack = false;
  while (auto packet = reader.next()) {
    if (packet->kind != protocol::PacketKind::data) continue;
    if (in_pack) {
      if (!packet->payload.empty() && packet->payload[0] == 1) pack.insert(pack.end(), packet->payload.begin() + 1, packet->payload.end());
    } else {
      in_pack = packet->text() == "packfile";
    }
  }
  return pack;
}

class RepackRunTest : public testing::SimRepositories {
 protected:
  RepackRunTest() : RepackRunTest(store_options()) {}
  explicit RepackRunTest(const dagda::test::SimStoreOptions& store, size_t count = 3) : SimRepositories(store, count) {
    for (size_t i = 0; i < nodes.size(); ++i) maintenance.push_back(make_maintenance(i, run_options()));
  }

  MaintenanceOptions run_options() const {
    MaintenanceOptions options;
    options.repack.auto_packs = 2;
    options.repack.spool = spool;
    return options;
  }

  std::shared_ptr<Maintenance> make_maintenance(size_t i, const MaintenanceOptions& options) { return make_maintenance(i, options, world.io.get_executor()); }
  std::shared_ptr<Maintenance> make_maintenance(size_t i, const MaintenanceOptions& options, boost::asio::any_io_executor on) {
    return Maintenance::make(
        std::make_shared<DagdaWorkLeases>(stores.api(i), maintenance_scope), [this, i] { return members(i); }, packs.at(i), files, on,
        dannan::status::ScopedLogger(sink, "maint" + std::to_string(i)), options);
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

  // The whole of the pack `name` in node `i`'s snapshot.
  std::vector<uint8_t> pack_whole(size_t i, const git::PackName& name) {
    const auto snapshot = loaded(i);
    if (!snapshot) return {};
    const auto bytes = snapshot->bytes_of(name);
    const auto got = call<RangeRead>(world, [&](auto executor, auto done) { packs.at(i)->read(bytes, 0, bytes.length, deadline, executor, done); });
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

  // A clone of main from node 2, served from the new set, taken in by git.
  const auto snapshot = loaded(2);
  ASSERT_TRUE(snapshot);
  std::string response;
  const RefResolver resolve = [snapshot](const std::string& name) { return snapshot->resolve(name); };
  auto fetch = std::make_shared<FetchCommand>(sha1, protocol::parse_fetch(sha1, {"want " + r.c3.hex(), "done", "ofs-delta"}), resolve, snapshot->tags(),
                                              snapshot->locator(), snapshot->packs, [&](std::string_view bytes) { response.append(bytes); });
  const auto served =
      call<Served>(world, [&](auto executor, auto done) { serve(stored_ranges(packs.at(2), snapshot), commanded(fetch), time, deadline, executor, done); });
  ASSERT_TRUE(served && served->finished) << (served ? served->why : "never answered");
  const auto pack = pack_of(response);
  ASSERT_FALSE(pack.empty()) << "no pack was served";

  dannan::test::TempDir directory;
  {
    std::ofstream out(directory.path() / "clone.pack", std::ios::binary);
    out.write(reinterpret_cast<const char*>(pack.data()), static_cast<std::streamsize>(pack.size()));
    ASSERT_TRUE(out.good());
  }
  const auto [made, made_said] = run_git(directory.path(), "init -q --bare clone.git");
  ASSERT_EQ(made, 0) << made_said;
  const auto clone = directory.path() / "clone.git";
  const auto [indexed, indexed_said] = run_git(clone, "index-pack --stdin --fix-thin < ../clone.pack");
  ASSERT_EQ(indexed, 0) << "git index-pack: " << indexed_said;
  const auto [updated, updated_said] = run_git(clone, "update-ref refs/heads/main " + r.c3.hex());
  ASSERT_EQ(updated, 0) << "git update-ref: " << updated_said;
  const auto [headed, headed_said] = run_git(clone, "symbolic-ref HEAD refs/heads/main");
  ASSERT_EQ(headed, 0) << headed_said;
  const auto [checked, checked_said] = run_git(clone, "fsck --full --strict --no-dangling");
  EXPECT_EQ(checked, 0) << "git fsck: " << checked_said;
  EXPECT_EQ(checked_said, "") << "git fsck says something of the clone";
}

TEST_F(RepackRunTest, ARunWhoseLeaseEndedWhileItCopiedWithdrawsNothing) {
  const auto ids = four_packs();
  const auto leases = std::make_shared<ilmarinen::testing::ScriptedWorkLeases>();
  leases->answer({{.stands_for = 0}});
  const auto ended = Maintenance::make(
      leases, [this] { return members(0); }, packs.at(0), files, world.io.get_executor(), dannan::status::ScopedLogger(sink, "ended"), run_options());

  const auto ran = maintain(0, ended);
  ASSERT_TRUE(ran) << "never answered";
  EXPECT_FALSE(ran->finished);
  EXPECT_EQ(ran->repacked, 0u);
  EXPECT_NE(ran->why.find("no longer stands: its term ended"), std::string::npos) << ran->why;
  EXPECT_EQ(*leases->given_up, 0u) << "a lease already lost was given up";
  EXPECT_TRUE(files.files().empty()) << "the spool is removed";
  const auto kept = loaded(0);
  ASSERT_TRUE(kept);
  EXPECT_EQ(kept->packs.size(), 4u);

  const auto next = maintain(0);
  ASSERT_TRUE(next && next->finished) << (next ? next->why : "never answered");
  EXPECT_EQ(next->repacked, 1u);
  for (const auto& [id, looked] : read_back(0, ids)) EXPECT_TRUE(looked) << id.hex();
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
  EXPECT_EQ((uint32_t{head[8]} << 24) | (uint32_t{head[9]} << 16) | (uint32_t{head[10]} << 8) | head[11], 3u) << "the header counts each object once";
  const auto read = read_back(1, {x, xy.back(), z});
  for (const auto& [id, looked] : read) {
    ASSERT_TRUE(looked) << id.hex();
    EXPECT_EQ(looked->type, git::ObjectType::blob);
  }
  EXPECT_EQ(std::string(read.at(x)->content.begin(), read.at(x)->content.end()), "x");
}

// Node 0's maintenance does its blocking work on `parked`, which the test
// runs only while it is not holding; the lease's absence window is short
// enough to pass several times. The nodes stop as the composition root stops
// its node (tools/ilmarinend.cpp, on_stop), a run in flight or not.
class RepackLeaseTest : public RepackRunTest {
 protected:
  static constexpr std::chrono::milliseconds absence{3000};

  static dagda::test::SimStoreOptions short_absence() {
    auto out = store_options();
    out.configure = [](size_t, dagda::NodeOptions& node) {
      node.leases.absence = absence;
      node.leases.rank_step = std::chrono::milliseconds(500);
    };
    return out;
  }

  RepackLeaseTest() : RepackRunTest(short_absence()) { maintenance.at(0) = make_maintenance(0, run_options(), parked->get_executor()); }
  ~RepackLeaseTest() override { stop_as_the_root_does(); }

  // The root's order: maintenance drained (each held lease released, within
  // a bound, the store still running) and stopped, so no run calls the store
  // again, and dropped; then each node stopped, its store first, which
  // answers what it had in flight on the executors those calls named, still
  // alive; then those answers run out and the blocking pool joined and
  // dropped. `parked` is node 0's blocking pool.
  void stop_as_the_root_does() {
    holding = false;
    drain_maintenance();
    keep.reset();
    for (auto& each : maintenance) {
      if (each) each->stop();
      each.reset();
    }
    for (size_t i = 0; i < nodes.size(); ++i) nodes.stop(i);
    // The answers and what they post onward, between the pool and the world's
    // io, until neither has work left.
    for (size_t ran = 1; ran > 0;) {
      ran = 0;
      if (parked) {
        parked->restart();
        ran += parked->poll();
      }
      world.io.restart();
      ran += world.io.poll();
    }
    blocking.join();
    parked.reset();
  }

  // Drains every node's maintenance, as the root's drain step does, and steps
  // the world until each has answered.
  bool drain_maintenance(std::chrono::milliseconds within = std::chrono::milliseconds(2000)) {
    auto left = std::make_shared<std::atomic<size_t>>(0);
    for (auto& each : maintenance)
      if (each) {
        ++*left;
        each->drain(within, [left] { --*left; });
      }
    return step_until([&] { return left->load() == 0; });
  }

  // Steps the world until `done`, running node 0's parked work unless held.
  bool step_until(const std::function<bool()>& done) {
    return dagda::test::run_paced(world, [&] {
      if (!holding && parked) parked->poll();
      return done();
    });
  }

  // Starts node 0's run and holds it once its repack spool is being written.
  std::shared_ptr<std::optional<Maintained>> start_held() {
    auto ended = std::make_shared<std::optional<Maintained>>();
    start_maintain(0, ended);
    const auto copying = [&] {
      const auto held = files.files();
      return std::any_of(held.begin(), held.end(), [](const auto& path) { return path.filename().string().starts_with("repack-"); });
    };
    EXPECT_TRUE(step_until([&] { return copying() || ended->has_value(); }));
    EXPECT_TRUE(copying()) << "the run ended before its copy: " << (*ended ? (*ended)->why : "");
    holding = true;
    return ended;
  }

  // Lets the world's time pass `span` with node 0's run held.
  void pass(std::chrono::milliseconds span) {
    const auto from = world.now_ms();
    ASSERT_TRUE(step_until([&] { return world.now_ms() >= from + static_cast<uint64_t>(span.count()); }));
  }

  // Node 0's run held while node 0 is cut off past the lease's window and node
  // 1 takes the lease and rolls, then let go: one roll-up is named on every
  // node and every object reads back. `repacked` is what the held run says it
  // committed.
  void dropped_past_the_window(size_t& repacked);

  std::set<git::PackName> names_on(size_t i) {
    std::set<git::PackName> out;
    const auto snapshot = loaded(i);
    EXPECT_TRUE(snapshot) << "node " << i << " could not load";
    if (snapshot)
      for (const auto& pack : snapshot->packs) out.insert(pack.name);
    return out;
  }

  // Node `i` names these packs and reads every object.
  void whole_on(size_t i, const std::set<git::PackName>& named, const std::vector<git::ObjectId>& ids) {
    EXPECT_EQ(names_on(i), named) << "node " << i;
    const auto read = read_back(i, ids);
    for (const auto& id : ids) EXPECT_TRUE(read.count(id) && read.at(id)) << "node " << i << ": " << id.hex();
  }

  // Lets node 0's held work on a step at a time until its own head names the
  // roll-up, and no further: `named` is what it names then.
  void run_to_the_commit(const std::shared_ptr<std::optional<Maintained>>& ended, std::set<git::PackName>& named) {
    const auto until = world.now_ms() + 60000;
    for (named = names_on(0); named.size() == 4 && world.now_ms() < until; named = names_on(0)) {
      parked->poll();
      pass(std::chrono::milliseconds(10));
    }
    ASSERT_EQ(named.size(), 2u) << "the roll-up and the largest pack: " << (*ended ? (*ended)->why : "still running");
    ASSERT_FALSE(ended->has_value()) << "the run ended before node 0 was cut off: " << (*ended)->why;
  }

  // Node 0 back and its held run let go: every node names `named` and reads every object.
  void healed(const std::shared_ptr<std::optional<Maintained>>& ended, const std::set<git::PackName>& named, const std::vector<git::ObjectId>& ids) {
    nodes.network().heal();
    holding = false;
    ASSERT_TRUE(step_until([&] { return ended->has_value(); })) << "node 0's run never answered";
    std::string short_of;
    ASSERT_TRUE(caught_up(0, &short_of)) << "node 0 never came ready after the heal: " << short_of;
    for (size_t i = 0; i < nodes.size(); ++i) whole_on(i, named, ids);
  }

  std::unique_ptr<boost::asio::io_context> parked = std::make_unique<boost::asio::io_context>();
  std::optional<boost::asio::executor_work_guard<boost::asio::io_context::executor_type>> keep{std::in_place, parked->get_executor()};
  bool holding = false;
};

TEST_F(RepackLeaseTest, ACopyHeldAcrossSeveralAbsenceWindowsCommits) {
  const auto ids = four_packs();
  const auto ended = start_held();
  ASSERT_TRUE(holding);
  pass(3 * absence);
  const auto asked = maintain(1);
  ASSERT_TRUE(asked) << "node 1 never answered";
  EXPECT_TRUE(asked->held_elsewhere) << "node 1 took the lease from a member: " << asked->why;
  EXPECT_EQ(asked->repacked, 0u);

  holding = false;
  ASSERT_TRUE(step_until([&] { return ended->has_value(); })) << "the held run never answered";
  EXPECT_TRUE((*ended)->finished) << (*ended)->why;
  EXPECT_EQ((*ended)->repacked, 1u) << "the held run did not commit: " << (*ended)->why;
  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto snapshot = loaded(i);
    ASSERT_TRUE(snapshot);
    EXPECT_EQ(snapshot->packs.size(), 2u) << "node " << i;
    const auto read = read_back(i, ids);
    for (const auto& id : ids) EXPECT_TRUE(read.count(id) && read.at(id)) << "node " << i << ": " << id.hex();
  }
}

// Step 4's durability (Lir, 2026-12-14): the commit withdraws sources every
// replica holds, so the rolled pack must outlive the node that wrote it. A
// run whose node is cut off from the others once its copy has begun cannot
// write its pieces at `replicated`, and so ends without committing,
// withdrawing nothing, on its own node too; after the heal every node names
// the four packs and reads every object. This is the test that guards the
// pieces being replicated before the commit; no other here does.
TEST_F(RepackLeaseTest, ARunWhoseNodeCannotReachTheOthersCommitsNothing) {
  // Each step bounded so that the write no other node can take ends within
  // the test's real time.
  auto options = run_options();
  options.build = std::chrono::seconds(5);
  maintenance.at(0) = make_maintenance(0, options, parked->get_executor());
  const auto ids = four_packs();
  const auto ended = start_held();
  ASSERT_TRUE(holding);
  nodes.network().block(0, 1);
  nodes.network().block(0, 2);
  holding = false;
  ASSERT_TRUE(step_until([&] { return ended->has_value(); })) << "the run never answered";
  EXPECT_FALSE((*ended)->finished) << "a run that wrote its pack nowhere else finished";
  EXPECT_EQ((*ended)->repacked, 0u) << (*ended)->why;
  // Its commit would fail for want of a majority too, so the reason is what
  // tells that it stopped at the pieces.
  EXPECT_NE((*ended)->why.find("the repacked pack could not be written"), std::string::npos) << (*ended)->why;
  const auto here = loaded(0);
  ASSERT_TRUE(here);
  EXPECT_EQ(here->packs.size(), 4u) << "node 0 committed the roll-up while cut off";
  nodes.network().heal();

  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto snapshot = loaded(i);
    ASSERT_TRUE(snapshot);
    EXPECT_EQ(snapshot->packs.size(), 4u) << "node " << i;
    const auto read = read_back(i, ids);
    for (const auto& id : ids) EXPECT_TRUE(read.count(id) && read.at(id)) << "node " << i << ": " << id.hex();
  }
}

// A node stopped while its run waits on the store (Lir, 2026-12-14): the
// store answers what it had in flight as it stops, on the executor each call
// named, so the run's executor must outlive the store's stop; the run ends on
// those answers, promptly on the world's time, not at its own deadline. The
// stop runs in a child process, so a crash is this test's failure, not the
// suite's; the child's exit code says which check failed.
TEST_F(RepackLeaseTest, ANodeStoppedWithARunInFlightStopsCleanly) {
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(
      {
        auto options = run_options();
        options.build = std::chrono::seconds(20);
        maintenance.at(0) = make_maintenance(0, options, parked->get_executor());
        (void)four_packs();
        const auto ended = start_held();
        nodes.network().block(0, 1);
        nodes.network().block(0, 2);
        holding = false;
        pass(std::chrono::milliseconds(2000));  // the run now waits on its replicated write
        if (ended->has_value()) std::_Exit(2);  // it was to be in flight
        const auto from = world.now_ms();
        stop_as_the_root_does();
        if (!ended->has_value()) std::_Exit(3);            // the stop left the run unanswered
        if (world.now_ms() - from >= 5000) std::_Exit(4);  // it waited out a deadline, not the stop
        std::_Exit(0);
      },
      ::testing::ExitedWithCode(0), "");
}

// A node drained while its run holds the lease (Lir, 2026-12-14): the run
// releases the lease before ending, its last call to the store, which still
// runs, so another node takes the lease at once, without waiting out an
// absence window, node 0 still a member.
TEST_F(RepackLeaseTest, ANodeDrainedWithARunHoldingTheLeaseReleasesItForAnother) {
  (void)four_packs();
  const auto ended = start_held();
  ASSERT_TRUE(holding);
  auto drained = std::make_shared<std::atomic<bool>>(false);
  maintenance.at(0)->drain(std::chrono::milliseconds(2000), [drained] { *drained = true; });
  holding = false;
  ASSERT_TRUE(step_until([&] { return drained->load() && ended->has_value(); })) << "the drain or the run never answered";
  EXPECT_FALSE((*ended)->finished);
  EXPECT_EQ((*ended)->why, "maintenance stopped");
  EXPECT_EQ((*ended)->repacked, 0u);
  const auto asked = maintain(1);
  ASSERT_TRUE(asked) << "node 1 never answered";
  EXPECT_FALSE(asked->held_elsewhere) << "the drained run left its lease held: " << asked->why;
  EXPECT_TRUE(asked->finished) << asked->why;
}

// The writing node lost at its commit (TODO/2026-12-13-repack.md, "Tests",
// 4). A commit is acknowledged in its own node's head and then spreads (design
// 4.4), so there are two cases. Lost before it spreads, the others still name
// the four sources, whole, and node 1 rolls them itself. It guards against
// lost data, not against a commit before the pieces are replicated: that is
// ARunWhoseNodeCannotReachTheOthersCommitsNothing's.
TEST_F(RepackLeaseTest, ANodeLostBeforeItsCommitSpreadsLeavesTheSourcesReadable) {
  const auto ids = four_packs();
  const auto sources = names_on(1);
  ASSERT_EQ(sources.size(), 4u);
  const auto ended = start_held();
  ASSERT_TRUE(holding);
  std::set<git::PackName> named;
  ASSERT_NO_FATAL_FAILURE(run_to_the_commit(ended, named));
  nodes.network().partition({{0}, {1, 2}});
  ASSERT_EQ(names_on(1), sources) << "the commit had spread to node 1";
  ASSERT_EQ(names_on(2), sources) << "the commit had spread to node 2";
  whole_on(0, named, ids);
  whole_on(1, sources, ids);
  whole_on(2, sources, ids);

  pass(std::chrono::milliseconds(2000) + 2 * absence);  // dead_after, then the window and more
  const auto taken = maintain(1);
  ASSERT_TRUE(taken) << "node 1 never answered";
  EXPECT_TRUE(taken->finished) << taken->why;
  EXPECT_EQ(taken->repacked, 1u) << "node 1 did not roll (held elsewhere " << taken->held_elsewhere << ")";
  const auto rolled = names_on(1);
  EXPECT_EQ(rolled.size(), 2u);
  whole_on(0, named, ids);
  whole_on(1, rolled, ids);
  whole_on(2, rolled, ids);
  healed(ended, rolled, ids);
}

// Lost once the others have its commit, which withdrew the sources, and
// before the run has built anything over the roll-up: the others read every
// object from the roll-up without node 0, and a run on node 1 builds over it.
// It passes with pieces only `persisted`, so it does not guard their
// replication: ARunWhoseNodeCannotReachTheOthersCommitsNothing does.
TEST_F(RepackLeaseTest, ANodeLostAfterItsCommitSpreadsLeavesTheRollUpReadable) {
  const auto ids = four_packs();
  const auto ended = start_held();
  ASSERT_TRUE(holding);
  std::set<git::PackName> named;
  ASSERT_NO_FATAL_FAILURE(run_to_the_commit(ended, named));
  const auto until = world.now_ms() + 60000;
  while (world.now_ms() < until && (names_on(1) != named || names_on(2) != named)) pass(std::chrono::milliseconds(10));
  ASSERT_EQ(names_on(1), named) << "the commit never reached node 1";
  ASSERT_EQ(names_on(2), named) << "the commit never reached node 2";
  ASSERT_FALSE(ended->has_value()) << "the run ended before node 0 was cut off: " << (*ended)->why;
  nodes.network().partition({{0}, {1, 2}});
  whole_on(0, named, ids);
  whole_on(1, named, ids);
  whole_on(2, named, ids);

  pass(std::chrono::milliseconds(2000) + 2 * absence);  // dead_after, then the window and more
  const auto taken = maintain(1);
  ASSERT_TRUE(taken) << "node 1 never answered";
  EXPECT_TRUE(taken->finished) << taken->why;
  EXPECT_EQ(taken->repacked, 0u) << "node 1 rolled again what node 0 had rolled";
  EXPECT_GE(taken->built, 1u) << "node 1 did not build over the roll-up (held elsewhere " << taken->held_elsewhere << ")";
  healed(ended, named, ids);
}

void RepackLeaseTest::dropped_past_the_window(size_t& repacked) {
  const auto ids = four_packs();
  const auto ended = start_held();
  ASSERT_TRUE(holding);
  nodes.network().partition({{0}, {1, 2}});
  pass(std::chrono::milliseconds(2000) + 2 * absence);  // dead_after, then the window and more
  const auto taken = maintain(1);
  ASSERT_TRUE(taken) << "node 1 never answered";
  EXPECT_TRUE(taken->finished) << taken->why;
  EXPECT_EQ(taken->repacked, 1u) << "node 1 did not take the lease and roll (held elsewhere " << taken->held_elsewhere << ", built " << taken->built
                                 << "): " << taken->why;
  const auto rolled = loaded(1);
  ASSERT_TRUE(rolled);
  std::set<git::PackName> named;
  for (const auto& pack : rolled->packs) named.insert(pack.name);
  EXPECT_EQ(named.size(), 2u) << "node 1 names other than its roll-up and the largest pack";
  nodes.network().heal();

  holding = false;
  ASSERT_TRUE(step_until([&] { return ended->has_value(); })) << "the held run never answered";
  EXPECT_TRUE((*ended)->finished || !(*ended)->why.empty()) << "the held run ended with no word";
  // Node 0 serves again only once caught up with the others (design 4.5).
  std::string short_of;
  ASSERT_TRUE(caught_up(0, &short_of)) << "node 0 never came ready after the heal: " << short_of;
  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto snapshot = loaded(i);
    ASSERT_TRUE(snapshot);
    std::set<git::PackName> here;
    for (const auto& pack : snapshot->packs) here.insert(pack.name);
    EXPECT_EQ(here.size(), named.size()) << "node " << i << " names a pack other than node 1's roll-up and the largest";
    EXPECT_EQ(here, named) << "node " << i;
    const auto read = read_back(i, ids);
    for (const auto& id : ids) EXPECT_TRUE(read.count(id) && read.at(id)) << "node " << i << ": " << id.hex();
  }
  repacked = (*ended)->repacked;
}

TEST_F(RepackLeaseTest, ARunWhoseNodeWasDroppedPastTheWindowLeavesOneRollUpAndEveryObjectReadable) {
  size_t repacked = 0;
  dropped_past_the_window(repacked);
}

// The held run's commit is refused for certain only by a commit fenced by the
// lease's epoch, which Dagda does not offer yet: the standing check reads this
// node's copy of the record, which may not have heard the takeover, so this
// can pass or fail by chance until then. It is enabled at the repin to the
// Dagda that has it (E9, 0.9.0), and never deleted (Lir, 2026-12-21).
TEST_F(RepackLeaseTest, DISABLED_ARunWhoseNodeWasDroppedPastTheWindowHasItsCommitRefused) {
  size_t repacked = 1;
  ASSERT_NO_FATAL_FAILURE(dropped_past_the_window(repacked));
  EXPECT_EQ(repacked, 0u) << "node 0's commit was accepted after node 1 took its lease";
}

TEST_F(RepackRunTest, GitAcceptsARolledPackFromSourcesSharingAnObject) {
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
  const auto& rolled = snapshot->packs.front();
  ASSERT_EQ(rolled.index->size(), 3u);
  const auto pack = pack_whole(1, rolled.name);
  ASSERT_EQ(pack.size(), snapshot->bytes_of(rolled.name).length);

  dannan::test::TempDir directory;
  {
    std::ofstream out(directory.path() / "rolled.pack", std::ios::binary);
    out.write(reinterpret_cast<const char*>(pack.data()), static_cast<std::streamsize>(pack.size()));
    ASSERT_TRUE(out.good());
  }
  const auto [made, made_said] = run_git(directory.path(), "init -q repository");
  ASSERT_EQ(made, 0) << made_said;
  const auto in_repository = directory.path() / "repository";

  // Tom, 2026-12-14, choice (b): the roll-up keeps each object once, so
  // git's plain and strict readers all accept what is stored.
  const auto [indexed, indexed_said] = run_git(in_repository, "index-pack ../rolled.pack");
  EXPECT_EQ(indexed, 0) << "git index-pack: " << indexed_said;
  const auto [shown, shown_said] = run_git(in_repository, "show-index < ../rolled.idx");
  EXPECT_EQ(shown, 0) << shown_said;
  for (const auto& id : {x, xy.back(), z}) EXPECT_NE(shown_said.find(id.hex()), std::string::npos) << id.hex() << " is not in git's index: " << shown_said;
  const auto [verified, verified_said] = run_git(in_repository, "verify-pack -v ../rolled.idx");
  EXPECT_EQ(verified, 0) << "git verify-pack: " << verified_said;
  const auto [strict, strict_said] = run_git(in_repository, "index-pack --strict -o ../strict.idx ../rolled.pack");
  EXPECT_EQ(strict, 0) << "git index-pack --strict: " << strict_said;
}

TEST_F(RepackRunTest, AFactorBelowTwoIsRefusedAtStart) {
  MaintenanceOptions options;
  options.repack.spool = spool;
  options.repack.geometric_factor = 1;
  EXPECT_THROW((void)make_maintenance(0, options), std::invalid_argument);
  options.repack.geometric_factor = 0;
  EXPECT_THROW((void)make_maintenance(0, options), std::invalid_argument);
}

TEST_F(RepackRunTest, AnIndexNoNodeNeedHoldIsRefusedAtStart) {
  MaintenanceOptions options;
  options.repack.spool = spool;
  options.repack.index_holders = 0;
  EXPECT_THROW((void)make_maintenance(0, options), std::invalid_argument);
}

// The rolled pack's index is held by a majority of the agreed roster before
// the commit names it (Lir, 2026-12-14): 2 of 3, 3 of 4 or 5. RepackOptions
// may ask more, never fewer.
TEST(RepackIndexHolders, AMajorityOfTheAgreedRosterOrMoreIfAsked) {
  EXPECT_EQ(repack_index_holders(1, std::nullopt), 1u);
  EXPECT_EQ(repack_index_holders(3, std::nullopt), 2u);
  EXPECT_EQ(repack_index_holders(4, std::nullopt), 3u);
  EXPECT_EQ(repack_index_holders(5, std::nullopt), 3u) << "two of five is short";
  EXPECT_EQ(repack_index_holders(5, 2), 3u) << "an option lowered the majority";
  EXPECT_EQ(repack_index_holders(5, 4), 4u);
}

// Five nodes, two of them stopped and past dead_after: the agreed roster
// still counts five, so the index needs three holders, and the three left
// hold it; the run commits and every node left reads every object. Asked
// for four, the same run ends short, committing nothing.
class RepackFiveNodeTest : public RepackRunTest {
 protected:
  RepackFiveNodeTest() : RepackRunTest(store_options(), 5) {}

  void stop(size_t i) {
    maintenance.at(i).reset();
    packs.at(i).reset();
    repositories.at(i).reset();
    nodes.stop(i);
  }
};

TEST_F(RepackFiveNodeTest, AnIndexNeedsThreeOfFiveAndTwoStoppedLeaveThree) {
  const auto ids = four_packs();
  stop(3);
  stop(4);
  const auto from = world.now_ms();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return world.now_ms() >= from + 4000; }));  // dead_after twice
  ASSERT_EQ(members(0), 5u) << "a stopped node left the agreed roster";

  auto options = run_options();
  options.repack.index_holders = 4;
  options.build = std::chrono::seconds(20);
  const auto asked = maintain(0, make_maintenance(0, options));
  ASSERT_TRUE(asked) << "never answered";
  EXPECT_FALSE(asked->finished) << "an index three nodes hold was taken as held by four";
  EXPECT_EQ(asked->repacked, 0u);
  EXPECT_NE(asked->why.find("short of 4"), std::string::npos) << asked->why;
  ASSERT_TRUE(loaded(0));
  EXPECT_EQ(loaded(0)->packs.size(), 4u);

  const auto ran = maintain(0);
  ASSERT_TRUE(ran) << "never answered";
  EXPECT_TRUE(ran->finished) << ran->why;
  EXPECT_EQ(ran->repacked, 1u) << ran->why;
  for (size_t i = 0; i < 3; ++i) {
    const auto snapshot = loaded(i);
    ASSERT_TRUE(snapshot) << "node " << i;
    EXPECT_EQ(snapshot->packs.size(), 2u) << "node " << i;
    const auto read = read_back(i, ids);
    for (const auto& id : ids) EXPECT_TRUE(read.count(id) && read.at(id)) << "node " << i << ": " << id.hex();
  }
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

// The rolled pack's index must fit what a peer takes in one object
// (repo/pack_store.h): the newest packs past it are left to the next run,
// before anything is copied. Four blobs of 3000 bytes that do not compress, in
// pieces of 1000: by the format (git/pack_index.h) two make an index of 1366
// bytes, three of 1503, and the multi-pack index over three packs is 1304.
TEST_F(RepackRunTest, ARollUpWhoseIndexNoPeerWouldTakeIsMadeOfFewerPacks) {
  create();
  PackStoreOptions limited;
  limited.piece_bytes = piece_bytes;
  limited.max_index_bytes = 1400;
  packs.at(0) = std::make_shared<PackStore>(std::make_shared<DagdaPackObjects>(stores.api(0)), std::make_shared<DagdaControlReads>(stores.api(0)),
                                            nodes.node(0).memory(), time, blocking.get_executor(), limited);
  std::mt19937_64 seeded(11);
  std::vector<git::ObjectId> ids;
  for (int n = 0; n < 4; ++n) {
    std::string blob(3000, '\0');
    for (auto& c : blob) c = static_cast<char>(seeded());
    ids.push_back(push_blobs(0, {blob}).front());
  }
  MaintenanceOptions options;
  options.repack.spool = spool;
  options.repack.auto_packs = 1;
  auto run = make_maintenance(0, options);

  const auto first = maintain(0, run);
  ASSERT_TRUE(first && first->finished) << (first ? first->why : "never answered");
  EXPECT_EQ(first->repacked, 1u);
  EXPECT_EQ(loaded(0)->packs.size(), 3u) << "two rolled, two left";

  const auto second = maintain(0, run);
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

// Four packs, one of them of several pieces and written by node 1, so node 0
// has read none of it: its name, and the ids of what the others hold.
class RepackLostPackTest : public RepackRunTest {
 protected:
  void lay() {
    make();
    others = stored_ids();
    const auto one = push_blobs(0, {"one"});
    std::string big;
    uint32_t state = 1;
    for (int i = 0; i < 3500; ++i) big.push_back(static_cast<char>((state = state * 1664525u + 1013904223u) >> 24));
    push_blobs(1, {big});
    const auto snapshot = loaded(0);
    ASSERT_TRUE(snapshot);
    lost = snapshot->packs.front().name;
    pieces = snapshot->bytes_of(lost).pieces;
    ASSERT_GE(pieces.size(), 3u);
    const auto three = push_blobs(0, {"three"});
    others.insert(others.end(), one.begin(), one.end());
    others.insert(others.end(), three.begin(), three.end());
  }
  bool names(size_t i, const git::PackName& pack) {
    const auto snapshot = loaded(i);
    return snapshot && std::any_of(snapshot->packs.begin(), snapshot->packs.end(), [&](const auto& held) { return held.name == pack; });
  }
  // The run on node 0 with the lost pack's piece `at` answered `answer`.
  void rolls_the_others(size_t at, ObjectAnswer answer) {
    ASSERT_NO_FATAL_FAILURE(lay());
    pack_objects.at(0)->answer(object_of(pieces.at(at)), answer);
    const auto ran = maintain(0);
    ASSERT_TRUE(ran && ran->finished) << (ran ? ran->why : "never answered");
    EXPECT_EQ(ran->repacked, 1u);
    EXPECT_EQ(loaded(0)->packs.size(), 3u) << "the largest, the lost and the rolled";
    EXPECT_TRUE(names(0, lost)) << "its record is kept";
    EXPECT_EQ(sink->count(dannan::status::LogLevel::warn, dagda::store::to_string(object_of(lost))), 1u) << sink->text();
    EXPECT_TRUE(files.files().empty()) << "no spool is left";
    for (const auto& [id, looked] : read_back(0, others)) EXPECT_TRUE(looked) << id.hex();
  }

  git::PackName lost{};
  std::vector<git::PackName> pieces;
  std::vector<git::ObjectId> others;
};

TEST_F(RepackLostPackTest, APackGoneAtItsFirstPieceIsLeftOutAndNamed) { rolls_the_others(0, ObjectAnswer::gone); }
TEST_F(RepackLostPackTest, APackNoNodeHoldsIsLeftOutAndNamed) { rolls_the_others(0, ObjectAnswer::not_found); }
TEST_F(RepackLostPackTest, APackFoundLostWhileItIsCopiedIsLeftOutAndNamed) { rolls_the_others(2, ObjectAnswer::gone); }

TEST_F(RepackLostPackTest, APackOutOfReachEndsTheRunByNameAndIsNotLeftOut) {
  ASSERT_NO_FATAL_FAILURE(lay());
  for (const size_t at : {size_t{0}, size_t{2}}) {
    SCOPED_TRACE(at);
    const auto piece = object_of(pieces.at(at));
    pack_objects.at(0)->answer(piece, ObjectAnswer::unreachable);
    const auto ran = maintain(0);
    ASSERT_TRUE(ran);
    EXPECT_FALSE(ran->finished);
    EXPECT_EQ(ran->repacked, 0u);
    EXPECT_NE(ran->why.find(dagda::store::to_string(object_of(lost))), std::string::npos) << ran->why;
    EXPECT_EQ(loaded(0)->packs.size(), 4u);
    EXPECT_TRUE(files.files().empty()) << "no spool is left";
    pack_objects.at(0)->forget(piece);
  }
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
