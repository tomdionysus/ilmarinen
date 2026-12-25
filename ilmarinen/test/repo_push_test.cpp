//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A push to a repository in Dagda (design, sections 4.1, 4.4 and 6.2) on
// three simulated nodes: a push's request and pack, fed to one node in
// pieces, are checked, stored and committed, and reported as receive-pack
// reports them; the ref and the pack are then served from another node, a
// fresh load there holding the push straight after it was acknowledged. A
// second push whose pack names objects only the repository holds is taken;
// a non-fast-forward is refused with nothing committed; a pack that is not
// one is "unpacker error" for every command; a body the protocol refuses
// fails its feed; a push whose index no other node could be sent is refused
// with its reason before a piece of it is stored; the push says when its body is whole without its end,
// as a stream transport needs (design 6.3); a push of a pack and as
// many commands as receive-pack takes is committed whole; a push of more
// than 2^20 objects, which git has no bound on, is committed and served from
// another node (TODO/2026-12-25-pack-bounds.md, test 1); a spool read
// failing while the pieces are written ends the push with the spool's path,
// nothing committed; and a push that would leave the spool's filesystem less
// than its reserve is refused by name, one that leaves exactly it taken, no
// spool file left however a push ends, the tables of its pack's records, which
// take from the same room, included.

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <future>
#include <random>
#include <string>
#include <vector>

#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/receive_pack.h"
#include "ilmarinen/repo/push.h"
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

std::vector<uint8_t> bytes_of(const std::string& text) { return {text.begin(), text.end()}; }

std::vector<std::string> lines_of(const std::string& bytes) {
  std::vector<std::string> out;
  protocol::PktLineReader reader;
  reader.feed(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
  while (auto packet = reader.next()) out.emplace_back(packet->kind == protocol::PacketKind::flush ? "<flush>" : std::string(packet->text()));
  return out;
}

// One pack of whole objects.
std::vector<uint8_t> pack_of(const std::vector<std::pair<git::ObjectType, std::string>>& objects) {
  std::vector<uint8_t> out;
  git::PackWriter writer(sha1, static_cast<uint32_t>(objects.size()), [&](std::span<const uint8_t> b) { out.insert(out.end(), b.begin(), b.end()); });
  for (const auto& [type, content] : objects) writer.add_object(type, bytes_of(content));
  writer.finish();
  return out;
}

class PushTest : public testing::SimRepositories {
 protected:
  void SetUp() override {
    ASSERT_TRUE(commit(0, {CreateRepo{a_repo(), {sha1, "refs/heads/main"}}}).done());
    for (size_t i = 1; i < nodes.size(); ++i) converge(i, a_repo());
  }

  // The body of a push: its commands, a flush, and the pack.
  static std::vector<uint8_t> body(const std::vector<protocol::RefCommand>& commands, const std::vector<uint8_t>& pack) {
    std::string out;
    for (size_t i = 0; i < commands.size(); ++i) {
      std::string line = commands[i].old_id.hex() + " " + commands[i].new_id.hex() + " " + commands[i].ref;
      if (i == 0) line += std::string(1, '\0') + "report-status";
      out += protocol::encode_data(line + "\n");
    }
    out += protocol::encode_flush();
    auto bytes = bytes_of(out);
    bytes.insert(bytes.end(), pack.begin(), pack.end());
    return bytes;
  }

  std::shared_ptr<Push> started(size_t i, bool may_force = false) {
    for (int attempt = 0; attempt < 50; ++attempt) {
      const auto got = call<PushStarted>(world, [&](auto executor, auto done) {
        Push::start(repositories.at(i), packs.at(i), blocking.get_executor(), a_repo(), spool, files, entropy, may_force, options, deadline, executor, done);
      });
      if (got && got->push) return got->push;
      converge(i, a_repo());
    }
    return nullptr;
  }

  // Feeds `body` to a push on node `i` in pieces of `piece` bytes, then
  // finishes it.
  std::optional<Pushed> push(size_t i, const std::vector<uint8_t>& body, size_t piece = 97) {
    auto pushing = started(i);
    if (!pushing) {
      ADD_FAILURE() << "node " << i << " never started the push";
      return std::nullopt;
    }
    for (size_t at = 0; at < body.size(); at += piece) {
      std::vector<uint8_t> part(body.begin() + static_cast<std::ptrdiff_t>(at), body.begin() + static_cast<std::ptrdiff_t>(std::min(body.size(), at + piece)));
      const auto fed = call<std::optional<std::string>>(world, [&](auto executor, auto done) { pushing->feed(std::move(part), executor, done); });
      if (!fed || *fed) {
        ADD_FAILURE() << "feed: " << (fed ? **fed : "never answered");
        return std::nullopt;
      }
    }
    return call<Pushed>(world, [&](auto executor, auto done) { pushing->finish(deadline, executor, done); });
  }

  // The repository as node `i` serves it once `ready` holds of it.
  template <class Ready>
  std::shared_ptr<const Snapshot> served(size_t i, Ready ready) {
    for (int attempt = 0; attempt < 100; ++attempt) {
      converge(i, a_repo());
      const auto got = call<SnapshotLoaded>(
          world, [&](auto executor, auto done) { load_snapshot(repositories.at(i), packs.at(i), a_repo(), true, deadline, executor, done); });
      if (got && got->snapshot && ready(*got->snapshot)) return got->snapshot;
      dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
    }
    return nullptr;
  }

  // Node 0's pack store cutting packs into pieces of `bytes`.
  void pieces_of(uint64_t bytes) {
    PackStoreOptions cut;
    cut.piece_bytes = bytes;
    packs.at(0) = std::make_shared<PackStore>(stores.api(0), nodes.node(0).memory(), time, blocking.get_executor(), cut);
  }

  // Node 0's pack store with `most` bytes the largest index it puts.
  void largest_index(uint64_t most) {
    PackStoreOptions limited;
    limited.piece_bytes = piece_bytes;
    limited.max_index_bytes = most;
    packs.at(0) = std::make_shared<PackStore>(stores.api(0), nodes.node(0).memory(), time, blocking.get_executor(), limited);
  }

  // The index of `r.pack` in bytes, by the format (git/pack_index.h): its
  // header, the pack's length and piece size, the pieces' ids, the fan-out,
  // then 41 bytes an object, whose count the pack's header gives.
  uint64_t index_bytes() const {
    const uint64_t objects = (uint64_t{r.pack[8]} << 24) | (uint64_t{r.pack[9]} << 16) | (uint64_t{r.pack[10]} << 8) | r.pack[11];
    const uint64_t pieces = (r.pack.size() + piece_bytes - 1) / piece_bytes;
    return 20 + 16 + pieces * 32 + 1024 + objects * 41;
  }

  // What refused `pushed` for want of room said, with nothing committed and
  // nothing left on the spool.
  void expect_no_room(const std::optional<Pushed>& pushed) {
    ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
    const auto lines = lines_of(pushed->report);
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_NE(lines[0].find("no room"), std::string::npos) << lines[0];
    EXPECT_NE(lines[0].find(std::to_string(options.spool_reserve) + " bytes free"), std::string::npos) << lines[0];
    EXPECT_EQ(lines[1], "ng refs/heads/main unpacker error");
    EXPECT_FALSE(pushed->committed);
    EXPECT_TRUE(files.files().empty()) << "a spool file was left";
  }

  // Tables so small that every one of them is written to the spool.
  void small_tables() { options.tables = {.buffer_bytes = 64, .window_bytes = 64, .fence_records = 4}; }

  // Whether `path` is a table's file, by a name the sweep at start takes
  // (repo/spool.h): neither the pack as it came nor as it is stored.
  static bool a_table(const std::filesystem::path& path) {
    const auto name = path.filename().string();
    return name.starts_with("push-") && !name.ends_with(".pack") && !name.ends_with(".stored");
  }

  testing::StoredRepository r;
  PushOptions options;
};

TEST_F(PushTest, APushIsStoredCommittedReportedAndServedFromAnotherNode) {
  const auto pushed = push(1, body({{null, r.c3, "refs/heads/main"}}, r.pack));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  EXPECT_GT(drawn(), 0u) << "the spool was not named from the entropy given";
  EXPECT_EQ(lines_of(pushed->report), (std::vector<std::string>{"unpack ok", "ok refs/heads/main", "<flush>"}));
  ASSERT_TRUE(pushed->committed && pushed->committed->done());
  const auto snapshot = served(2, [&](const Snapshot& s) { return s.resolve("refs/heads/main") == r.c3; });
  ASSERT_TRUE(snapshot) << "node 2 never served the push";
  ASSERT_EQ(snapshot->packs.size(), 1u);
  EXPECT_TRUE(snapshot->locator().find(r.blob3));
  // The spool files are gone.
  EXPECT_TRUE(files.files().empty());
}

TEST_F(PushTest, ASecondPushNamesWhatTheRepositoryHolds) {
  const auto first = push(0, body({{null, r.c3, "refs/heads/main"}}, r.pack));
  ASSERT_TRUE(first && first->committed && first->committed->done()) << (first ? first->why : "never answered");
  // Straight after, with no converging, node 2's fresh load holds the push
  // node 0 acknowledged, a peer it hears (design 4.5).
  const auto seen =
      call<SnapshotLoaded>(world, [&](auto executor, auto done) { load_snapshot(repositories.at(2), packs.at(2), a_repo(), true, deadline, executor, done); });
  ASSERT_TRUE(seen && seen->finished && seen->snapshot) << (seen ? seen->why : "never answered");
  EXPECT_EQ(seen->snapshot->resolve("refs/heads/main"), r.c3);
  EXPECT_EQ(seen->snapshot->packs.size(), 1u);
  const auto c4 = git::object_id(sha1, git::ObjectType::commit, bytes_of(testing::StoredRepository::commit(r.t3, r.c3, 1700000600)));
  const auto pushed =
      push(2, body({{r.c3, c4, "refs/heads/main"}}, pack_of({{git::ObjectType::commit, testing::StoredRepository::commit(r.t3, r.c3, 1700000600)}})));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  EXPECT_EQ(lines_of(pushed->report), (std::vector<std::string>{"unpack ok", "ok refs/heads/main", "<flush>"}));
  const auto snapshot = served(1, [&](const Snapshot& s) { return s.resolve("refs/heads/main") == c4; });
  ASSERT_TRUE(snapshot);
  EXPECT_EQ(snapshot->packs.size(), 2u);
}

// receive-pack's bound on a push's commands is one the commit can carry
// beside the push's pack: a push of a pack and as many commands as the
// protocol takes is committed whole.
TEST_F(PushTest, APushOfAPackAndTheMostCommandsTheProtocolTakesIsCommitted) {
  const size_t most = protocol::PushLimits{}.max_commands;
  std::vector<protocol::RefCommand> commands;
  for (size_t i = 0; i < most; ++i) commands.push_back({null, r.c3, "refs/heads/b" + std::to_string(i)});
  const auto pushed = push(0, body(commands, r.pack), 1 << 16);
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  const auto lines = lines_of(pushed->report);
  ASSERT_EQ(lines.size(), most + 2);
  EXPECT_EQ(lines.front(), "unpack ok");
  for (size_t i = 0; i < most; ++i) EXPECT_EQ(lines[i + 1], "ok refs/heads/b" + std::to_string(i));
  ASSERT_TRUE(pushed->committed && pushed->committed->done());
}

// A pack's header counts its objects in 32 bits and git bounds them no
// further: one commit whose tree names 2^20 - 1 files, 2^20 + 1 objects in
// all, is taken, and another node finds every one of them.
TEST_F(PushTest, APushOfMoreThanAMillionObjectsIsCommittedAndServedElsewhere) {
  constexpr uint32_t files_named = (1u << 20) - 1;
  constexpr uint32_t objects = files_named + 2;
  pieces_of(uint64_t{1} << 20);
  std::vector<uint8_t> pack;
  std::vector<git::ObjectId> ids;
  git::PackWriter writer(sha1, objects, [&](std::span<const uint8_t> b) { pack.insert(pack.end(), b.begin(), b.end()); }, 0);
  const auto add = [&](git::ObjectType type, const std::string& content) {
    const auto bytes = bytes_of(content);
    writer.add_object(type, bytes);
    ids.push_back(git::object_id(sha1, type, bytes));
    return ids.back();
  };
  std::string tree;
  for (uint32_t i = 0; i < files_named; ++i) {
    // Of one width, so the order made is the tree's.
    const auto name = std::to_string(10'000'000 + i);
    tree += testing::StoredRepository::entry("100644", name, add(git::ObjectType::blob, name));
  }
  const auto tip = add(git::ObjectType::commit, testing::StoredRepository::commit(add(git::ObjectType::tree, tree), std::nullopt, 1700000800));
  writer.finish();

  const auto pushed = push(0, body({{null, tip, "refs/heads/main"}}, pack), 1 << 20);
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  EXPECT_EQ(lines_of(pushed->report), (std::vector<std::string>{"unpack ok", "ok refs/heads/main", "<flush>"}));
  ASSERT_TRUE(pushed->committed && pushed->committed->done());
  const auto snapshot = served(2, [&](const Snapshot& s) { return s.resolve("refs/heads/main") == tip; });
  ASSERT_TRUE(snapshot) << "node 2 never served the push";
  const auto locator = snapshot->locator();
  size_t missing = 0;
  for (const auto& id : ids) missing += locator.find(id) ? 0 : 1;
  EXPECT_EQ(missing, 0u) << "of " << ids.size() << " objects";
  EXPECT_TRUE(files.files().empty()) << "a spool file was left";
}

TEST_F(PushTest, ANonFastForwardIsRefusedWithNothingCommitted) {
  ASSERT_TRUE(push(0, body({{null, r.c3, "refs/heads/main"}}, r.pack)));
  // orphan is no descendant of c3; its objects are all held already.
  const auto pushed = push(0, body({{r.c3, r.orphan, "refs/heads/main"}}, pack_of({})));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  EXPECT_EQ(lines_of(pushed->report), (std::vector<std::string>{"unpack ok", "ng refs/heads/main non-fast-forward", "<flush>"}));
  EXPECT_FALSE(pushed->committed);
  EXPECT_TRUE(pushed->pack_refused.empty());
}

TEST_F(PushTest, APackThatIsNotOneIsAnUnpackerErrorForEveryCommand) {
  const auto pushed = push(0, body({{null, r.c3, "refs/heads/main"}, {null, r.c2, "refs/heads/dev"}}, bytes_of("PACK but not one at all, nowhere near")));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  const auto lines = lines_of(pushed->report);
  ASSERT_EQ(lines.size(), 4u);
  EXPECT_TRUE(lines[0].starts_with("unpack ")) << lines[0];
  EXPECT_NE(lines[0], "unpack ok");
  EXPECT_EQ(lines[1], "ng refs/heads/main unpacker error");
  EXPECT_EQ(lines[2], "ng refs/heads/dev unpacker error");
  EXPECT_FALSE(pushed->committed);
  EXPECT_EQ("unpack " + pushed->pack_refused, lines[0]) << "the node's log says why";
}

// The spool is read through its port (repo/spool.h) when the pack is cut
// into pieces: a read that fails part-way through ends the push with the
// spool's path and why, every command refused, nothing committed and no
// spool file left.
TEST_F(PushTest, ASpoolReadFailingWhileThePiecesAreWrittenEndsThePushWithThePathAndCommitsNothing) {
  std::mt19937_64 seeded(7);
  std::string blob(4000, '\0');
  for (auto& c : blob) c = static_cast<char>(seeded());
  const auto blob_id = git::object_id(sha1, git::ObjectType::blob, bytes_of(blob));
  const auto tree = testing::StoredRepository::entry("100644", "noise", blob_id);
  const auto tree_id = git::object_id(sha1, git::ObjectType::tree, bytes_of(tree));
  const auto commit = testing::StoredRepository::commit(tree_id, std::nullopt, 1700000700);
  const auto commit_id = git::object_id(sha1, git::ObjectType::commit, bytes_of(commit));
  const auto pack = pack_of({{git::ObjectType::blob, blob}, {git::ObjectType::tree, tree}, {git::ObjectType::commit, commit}});
  ASSERT_GT(pack.size(), 3 * piece_bytes) << "the pack is cut into more than one piece";
  // The first piece is read; the second fails.
  files.fail_reads(".stored", piece_bytes);
  const auto pushed = push(0, body({{null, commit_id, "refs/heads/main"}}, pack), 1 << 12);
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  EXPECT_GT(files.failed_reads(), 0u) << "the pieces were not read through the spool given";
  const auto lines = lines_of(pushed->report);
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_NE(lines[0], "unpack ok");
  EXPECT_EQ(lines[1], "ng refs/heads/main unpacker error");
  EXPECT_NE(pushed->pack_refused.find(spool.string()), std::string::npos) << pushed->pack_refused;
  EXPECT_NE(pushed->pack_refused.find(".stored could not be read"), std::string::npos) << pushed->pack_refused;
  EXPECT_FALSE(pushed->committed);
  EXPECT_TRUE(files.files().empty()) << "a spool file was left";
  const auto seen =
      call<SnapshotLoaded>(world, [&](auto executor, auto done) { load_snapshot(repositories.at(0), packs.at(0), a_repo(), true, deadline, executor, done); });
  ASSERT_TRUE(seen && seen->finished && seen->snapshot) << (seen ? seen->why : "never answered");
  EXPECT_FALSE(seen->snapshot->resolve("refs/heads/main")) << "a half-written push was committed";
  EXPECT_TRUE(seen->snapshot->packs.empty());
}

// The pack is spooled as it comes and again as it is stored: with room above
// the reserve for both it is taken, with a byte less it is refused.
TEST_F(PushTest, APushThatLeavesTheReserveIsTakenAndOneByteMoreIsRefused) {
  options.spool_reserve = 100'000;
  files.set_capacity(options.spool_reserve + 2 * r.pack.size() - 1);
  expect_no_room(push(0, body({{null, r.c3, "refs/heads/main"}}, r.pack)));
  files.set_capacity(options.spool_reserve + 2 * r.pack.size());
  const auto pushed = push(0, body({{null, r.c3, "refs/heads/main"}}, r.pack));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  EXPECT_EQ(lines_of(pushed->report), (std::vector<std::string>{"unpack ok", "ok refs/heads/main", "<flush>"}));
  EXPECT_TRUE(files.files().empty()) << "a spool file was left";
}

// Out of room part-way through the body: the rest is read and dropped, the
// client is told why, and what was spooled is gone before the body ends.
TEST_F(PushTest, APushOutOfRoomInItsBodyIsRefusedByNameAndItsSpoolGivenBack) {
  options.spool_reserve = 100'000;
  files.set_capacity(options.spool_reserve + r.pack.size() / 2);
  size_t removed_while_fed = 0;
  bool finishing = false;
  files.on_remove([&](const std::filesystem::path&) { removed_while_fed += finishing ? 0 : 1; });
  auto pushing = started(0);
  ASSERT_TRUE(pushing);
  const auto all = body({{null, r.c3, "refs/heads/main"}}, r.pack);
  for (size_t at = 0; at < all.size(); at += 97) {
    std::vector<uint8_t> part(all.begin() + static_cast<std::ptrdiff_t>(at), all.begin() + static_cast<std::ptrdiff_t>(std::min(all.size(), at + 97)));
    const auto fed = call<std::optional<std::string>>(world, [&](auto executor, auto done) { pushing->feed(std::move(part), executor, done); });
    ASSERT_TRUE(fed && !*fed) << (fed ? **fed : "never answered");
  }
  EXPECT_EQ(removed_while_fed, 1u);
  finishing = true;
  expect_no_room(call<Pushed>(world, [&](auto executor, auto done) { pushing->finish(deadline, executor, done); }));
}

TEST_F(PushTest, NoSpoolIsLeftByAPushDroppedInItsBodyOrFailedByTheDisk) {
  const auto all = body({{null, r.c3, "refs/heads/main"}}, r.pack);
  // The last hold on a push may be the blocking executor's, so its going is
  // waited for by the file's.
  const auto removed = [&] {
    auto gone = std::make_shared<std::promise<void>>();
    files.on_remove([gone](const std::filesystem::path&) { gone->set_value(); });
    return gone->get_future();
  };
  auto dropped = removed();
  {
    auto pushing = started(0);
    ASSERT_TRUE(pushing);
    std::vector<uint8_t> most(all.begin(), all.end() - 30);
    const auto fed = call<std::optional<std::string>>(world, [&](auto executor, auto done) { pushing->feed(std::move(most), executor, done); });
    ASSERT_TRUE(fed && !*fed);
    EXPECT_EQ(files.files().size(), 1u);
  }
  EXPECT_EQ(dropped.wait_for(deadline), std::future_status::ready) << "a push dropped in its body left its spool";
  EXPECT_TRUE(files.files().empty());

  auto failed = removed();
  files.fail_writes_past(r.pack.size() / 2);
  {
    auto pushing = started(0);
    ASSERT_TRUE(pushing);
    const auto fed = call<std::optional<std::string>>(world, [&](auto executor, auto done) { pushing->feed(all, executor, done); });
    ASSERT_TRUE(fed && *fed);
    EXPECT_NE((*fed)->find("could not be written"), std::string::npos) << **fed;
  }
  EXPECT_EQ(failed.wait_for(deadline), std::future_status::ready) << "a push the disk failed left its spool";
  EXPECT_TRUE(files.files().empty());
}

TEST_F(PushTest, ThePacksTablesGoToTheSpoolAndAreGoneWhenItIsCommitted) {
  small_tables();
  size_t tables = 0;
  files.on_remove([&](const std::filesystem::path& path) { tables += a_table(path) ? 1 : 0; });
  const auto pushed = push(0, body({{null, r.c3, "refs/heads/main"}}, r.pack));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  EXPECT_EQ(lines_of(pushed->report), (std::vector<std::string>{"unpack ok", "ok refs/heads/main", "<flush>"}));
  EXPECT_GT(tables, 0u) << "no table was on the spool";
  EXPECT_TRUE(files.files().empty()) << "a spool file was left";
}

// Room for the pack twice is enough for a push whose tables fit in memory
// (above); one whose tables are on the spool needs theirs as well.
TEST_F(PushTest, ThePacksTablesTakeFromTheSameRoom) {
  small_tables();
  options.spool_reserve = 100'000;
  files.set_capacity(options.spool_reserve + 2 * r.pack.size());
  expect_no_room(push(0, body({{null, r.c3, "refs/heads/main"}}, r.pack)));
}

TEST_F(PushTest, NoTableIsLeftByAPushRefusedOrDroppedInItsBody) {
  small_tables();
  // The pack's last byte is its checksum's: every entry is scanned before the
  // pack is refused.
  auto broken = r.pack;
  broken.back() ^= 1;
  size_t tables = 0;
  files.on_remove([&](const std::filesystem::path& path) { tables += a_table(path) ? 1 : 0; });
  const auto refused = push(0, body({{null, r.c3, "refs/heads/main"}}, broken));
  ASSERT_TRUE(refused && refused->finished) << (refused ? refused->why : "never answered");
  EXPECT_FALSE(refused->pack_refused.empty());
  EXPECT_FALSE(refused->committed);
  EXPECT_GT(tables, 0u) << "no table was on the spool";
  EXPECT_TRUE(files.files().empty()) << "a spool file was left";

  // The last hold on a push may be the blocking executor's, so the last
  // file's going is waited for.
  auto gone = std::make_shared<std::promise<void>>();
  auto dropped = gone->get_future();
  files.on_remove([this, gone](const std::filesystem::path&) {
    if (files.files().empty()) gone->set_value();
  });
  {
    auto pushing = started(0);
    ASSERT_TRUE(pushing);
    auto most = body({{null, r.c3, "refs/heads/main"}}, r.pack);
    most.resize(most.size() - 30);
    const auto fed = call<std::optional<std::string>>(world, [&](auto executor, auto done) { pushing->feed(std::move(most), executor, done); });
    ASSERT_TRUE(fed && !*fed);
    const auto held = files.files();
    EXPECT_TRUE(std::any_of(held.begin(), held.end(), a_table)) << "no table was on the spool";
  }
  EXPECT_EQ(dropped.wait_for(deadline), std::future_status::ready) << "a push dropped in its body left a spool file";
}

// A pack's index is one object every node must hold to serve the repository
// (design 4.1). One larger than a peer takes would never leave this node, so
// its push is refused, told to the client as something it can mend.
TEST_F(PushTest, APushWhoseIndexNoOtherNodeCouldBeSentIsRefusedWithItsReason) {
  largest_index(index_bytes() - 1);
  const auto pushed = push(0, body({{null, r.c3, "refs/heads/main"}}, r.pack));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  const auto lines = lines_of(pushed->report);
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_TRUE(lines[0].starts_with("unpack the pack holds ")) << lines[0];
  EXPECT_NE(lines[0].find(std::to_string(index_bytes()) + " bytes"), std::string::npos) << lines[0];
  EXPECT_NE(lines[0].find("push it in parts"), std::string::npos) << lines[0];
  EXPECT_EQ(lines[1], "ng refs/heads/main unpacker error");
  EXPECT_FALSE(pushed->committed) << "a push only its own node could ever hold was acknowledged";
  EXPECT_EQ("unpack " + pushed->pack_refused, lines[0]) << "the node's log says why";
  EXPECT_TRUE(files.files().empty()) << "a spool file was left";
}

// Refused by its size alone, before the store is given a piece: every read of
// the pack to be cut would fail here.
TEST_F(PushTest, APushWhoseIndexIsTooLargeIsRefusedBeforeAPieceIsStored) {
  largest_index(index_bytes() - 1);
  files.fail_reads(".stored", 0);
  const auto pushed = push(0, body({{null, r.c3, "refs/heads/main"}}, r.pack));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  EXPECT_FALSE(pushed->committed);
  EXPECT_EQ(files.failed_reads(), 0u) << "a piece was read to be stored";
}

TEST_F(PushTest, APushWhoseIndexIsTheLargestAPeerTakesIsCommittedAndServedElsewhere) {
  largest_index(index_bytes());
  const auto pushed = push(0, body({{null, r.c3, "refs/heads/main"}}, r.pack));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  EXPECT_EQ(lines_of(pushed->report), (std::vector<std::string>{"unpack ok", "ok refs/heads/main", "<flush>"}));
  ASSERT_TRUE(served(2, [&](const Snapshot& s) { return s.resolve("refs/heads/main") == r.c3; })) << "node 2 never served the push";
}

TEST_F(PushTest, ABodyTheProtocolRefusesFailsItsFeed) {
  auto pushing = started(0);
  ASSERT_TRUE(pushing);
  const auto fed = call<std::optional<std::string>>(world, [&](auto executor, auto done) { pushing->feed(bytes_of("zzzz"), executor, done); });
  ASSERT_TRUE(fed);
  EXPECT_TRUE(*fed);
  const auto finished = call<Pushed>(world, [&](auto executor, auto done) { pushing->finish(deadline, executor, done); });
  ASSERT_TRUE(finished);
  EXPECT_FALSE(finished->finished);
}

// Over a stream (SSH) the body has no end of its own: git's send-pack keeps
// its side open after a delete-only push and reads the report. The push says
// when the body is whole, the commands' flush with no pack owed, or the
// pack's checksum read, and not a byte before.
TEST_F(PushTest, ThePushSaysWhenItsBodyIsWholeWithoutItsEnd) {
  const auto whole_after = [&](std::shared_ptr<Push> pushing, std::vector<uint8_t> bytes) {
    const auto fed = call<std::optional<std::string>>(world, [&](auto executor, auto done) { pushing->feed(std::move(bytes), executor, done); });
    EXPECT_TRUE(fed && !*fed) << (fed && *fed ? **fed : "");
    return pushing->whole();
  };

  auto with_pack = started(0);
  ASSERT_TRUE(with_pack);
  EXPECT_FALSE(with_pack->whole());
  const auto all = body({{null, r.c3, "refs/heads/main"}}, r.pack);
  const auto commands_end = all.size() - r.pack.size();
  EXPECT_FALSE(whole_after(with_pack, std::vector<uint8_t>(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(commands_end - 1))));
  EXPECT_FALSE(whole_after(with_pack, std::vector<uint8_t>(all.begin() + static_cast<std::ptrdiff_t>(commands_end - 1), all.end() - 1)))
      << "the pack's checksum is one byte short";
  EXPECT_TRUE(whole_after(with_pack, std::vector<uint8_t>(all.end() - 1, all.end())));
  const auto pushed = call<Pushed>(world, [&](auto executor, auto done) { with_pack->finish(deadline, executor, done); });
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  EXPECT_EQ(lines_of(pushed->report), (std::vector<std::string>{"unpack ok", "ok refs/heads/main", "<flush>"}));

  auto delete_only = started(0);
  ASSERT_TRUE(delete_only);
  const auto deletion = body({{r.c3, null, "refs/heads/main"}}, {});
  EXPECT_FALSE(whole_after(delete_only, std::vector<uint8_t>(deletion.begin(), deletion.end() - 1)));
  EXPECT_TRUE(whole_after(delete_only, std::vector<uint8_t>(deletion.end() - 1, deletion.end()))) << "no pack follows a delete";

  auto nothing = started(0);
  ASSERT_TRUE(nothing);
  EXPECT_TRUE(whole_after(nothing, bytes_of(protocol::encode_flush()))) << "a push of nothing is a flush alone";
}

}  // namespace
}  // namespace ilmarinen::repo
