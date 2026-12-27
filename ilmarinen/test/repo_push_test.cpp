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
// many commands as receive-pack takes is committed whole; and a spool read
// failing while the pieces are written ends the push with the spool's path,
// nothing committed. While the repository has a lost pack (repo/snapshot.h), a
// push that needs what may be in it is refused with the pack's name, never as
// a fault of the push's; and a push that brings the lost pack again is taken.
// A push whose checks fail is answered only once every read of its pack is
// back, so none is left to read a file the push has let go (law 1); and a
// push is finished once: a second finish is refused as the caller's mistake.

#include <gtest/gtest.h>

#include <random>
#include <string>
#include <vector>

#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/receive_pack.h"
#include "ilmarinen/repo/push.h"
#include "ilmarinen/repo/snapshot.h"
#include "ilmarinen/test/fixtures/held_executor.h"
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
        Push::start(repositories.at(i), packs.at(i), blocking.get_executor(), a_repo(), spool, files, entropy, may_force, {}, deadline, executor, done);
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

  // The stored repository pushed through node 0, its one pack then lost to
  // node 1, which has never read it.
  PackId lose_first_pack() {
    const auto first = push(0, body({{null, r.c3, "refs/heads/main"}}, r.pack));
    EXPECT_TRUE(first && first->committed && first->committed->done()) << (first ? first->why : "never answered");
    const auto seen = served(2, [&](const Snapshot& s) { return s.resolve("refs/heads/main") == r.c3; });
    if (!seen || seen->packs.size() != 1) {
      ADD_FAILURE() << "node 2 never served the push";
      return {};
    }
    const auto lost = object_of(seen->packs.front().name);
    control_reads.at(1)->answer(lost, ObjectAnswer::gone);
    return lost;
  }

  // Node 0's pack store with `most` bytes the largest index it puts.
  void largest_index(uint64_t most) {
    PackStoreOptions options;
    options.piece_bytes = piece_bytes;
    options.max_index_bytes = most;
    packs.at(0) = std::make_shared<PackStore>(std::make_shared<DagdaPackObjects>(stores.api(0)), std::make_shared<DagdaControlReads>(stores.api(0)),
                                              nodes.node(0).memory(), time, blocking.get_executor(), options);
  }

  // The index of `r.pack` in bytes, by the format (git/pack_index.h): its
  // header, the pack's length and piece size, the pieces' ids, the fan-out,
  // then 41 bytes an object, whose count the pack's header gives.
  uint64_t index_bytes() const {
    const uint64_t objects = (uint64_t{r.pack[8]} << 24) | (uint64_t{r.pack[9]} << 16) | (uint64_t{r.pack[10]} << 8) | r.pack[11];
    const uint64_t pieces = (r.pack.size() + piece_bytes - 1) / piece_bytes;
    return 20 + 16 + pieces * 32 + 1024 + objects * 41;
  }

  testing::StoredRepository r;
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

TEST_F(PushTest, ANonFastForwardIsRefusedWithNothingCommitted) {
  ASSERT_TRUE(push(0, body({{null, r.c3, "refs/heads/main"}}, r.pack)));
  // orphan is no descendant of c3; its objects are all held already.
  const auto pushed = push(0, body({{r.c3, r.orphan, "refs/heads/main"}}, pack_of({})));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  EXPECT_EQ(lines_of(pushed->report), (std::vector<std::string>{"unpack ok", "ng refs/heads/main non-fast-forward", "<flush>"}));
  EXPECT_FALSE(pushed->committed);
  EXPECT_TRUE(pushed->pack_refused.empty());
}

TEST_F(PushTest, APackLeaningOnALostPackIsRefusedNamingIt) {
  const auto lost = lose_first_pack();
  const auto content = testing::StoredRepository::commit(r.t3, r.c3, 1700000600);
  const auto c4 = git::object_id(sha1, git::ObjectType::commit, bytes_of(content));
  const auto pushed = push(1, body({{r.c3, c4, "refs/heads/main"}}, pack_of({{git::ObjectType::commit, content}})));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  const auto lines = lines_of(pushed->report);
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_TRUE(lines[0].starts_with("unpack ")) << lines[0];
  EXPECT_TRUE(lines[0].ends_with("; the repository has lost pack " + dagda::store::to_string(lost))) << lines[0];
  EXPECT_EQ(lines[1], "ng refs/heads/main unpacker error");
  EXPECT_FALSE(pushed->committed);
}

TEST_F(PushTest, RefsMovedOverALostPackAreRefusedNamingIt) {
  const auto named = "the repository has lost pack " + dagda::store::to_string(lose_first_pack());
  const auto pushed = push(1, body({{r.c3, r.c2, "refs/heads/main"}, {null, r.c2, "refs/heads/dev"}}, pack_of({})));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  const auto lines = lines_of(pushed->report);
  ASSERT_EQ(lines.size(), 4u);
  EXPECT_EQ(lines[0], "unpack ok");
  EXPECT_TRUE(lines[1].starts_with("ng refs/heads/main ")) << lines[1];
  EXPECT_TRUE(lines[1].ends_with(": " + named)) << lines[1];
  EXPECT_EQ(lines[2], "ng refs/heads/dev missing necessary objects: " + named);
  EXPECT_FALSE(pushed->committed);
}

// Its record is there already: the shard takes it again, and the repository is
// whole once the pack's index reads.
TEST_F(PushTest, APushThatBringsALostPackAgainIsTaken) {
  const auto lost = lose_first_pack();
  const auto pushed = push(1, body({{null, r.c2, "refs/heads/again"}}, r.pack));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  EXPECT_EQ(lines_of(pushed->report), (std::vector<std::string>{"unpack ok", "ok refs/heads/again", "<flush>"}));
  ASSERT_TRUE(pushed->committed && pushed->committed->done());
  control_reads.at(1)->forget(lost);
  const auto whole = served(1, [&](const Snapshot& s) { return s.resolve("refs/heads/again") == r.c2; });
  ASSERT_TRUE(whole) << "node 1 never served the push";
  EXPECT_TRUE(whole->lost.empty());
  ASSERT_EQ(whole->packs.size(), 1u);
  EXPECT_EQ(object_of(whole->packs.front().name), lost);
  EXPECT_TRUE(whole->locator().find(r.c3));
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

// Two branches moved forward in one push: both new tips are read from the new
// pack before anything of them is known. The first of those reads fails with
// the second still queued behind it on a busy pool.
TEST_F(PushTest, APushWhoseReadFailsIsAnsweredOnlyOnceItsOtherReadsAreBack) {
  const auto first = push(0, body({{null, r.c3, "refs/heads/main"}, {null, r.c3, "refs/heads/next"}}, r.pack));
  ASSERT_TRUE(first && first->committed && first->committed->done()) << (first ? first->why : "never answered");
  const auto one = testing::StoredRepository::commit(r.t3, r.c3, 1700000600);
  const auto two = testing::StoredRepository::commit(r.t3, r.c3, 1700000700);
  const auto one_id = git::object_id(sha1, git::ObjectType::commit, bytes_of(one));
  const auto two_id = git::object_id(sha1, git::ObjectType::commit, bytes_of(two));
  const auto second =
      body({{r.c3, one_id, "refs/heads/main"}, {r.c3, two_id, "refs/heads/next"}}, pack_of({{git::ObjectType::commit, one}, {git::ObjectType::commit, two}}));

  const ilmarinen::testing::HeldExecutor held(world.io);
  const auto started = call<PushStarted>(world, [&](auto executor, auto done) {
    Push::start(repositories.at(0), packs.at(0), held, a_repo(), spool, files, entropy, false, {}, deadline, executor, done);
  });
  ASSERT_TRUE(started && started->push) << (started ? started->why : "never started");
  std::optional<std::optional<std::string>> fed;
  started->push->feed(second, world.io.get_executor(), [&](std::optional<std::string> refused) { fed = std::move(refused); });
  ASSERT_TRUE(dagda::test::run_paced(world, [&] {
    held.run_one();
    return fed.has_value();
  }));
  ASSERT_FALSE(*fed) << **fed;

  // The pool runs what it is given up to the new pack's file being whole;
  // all it is given after that is reads of it.
  bool whole = false;
  files.on_close([&](const std::filesystem::path& path) { whole = whole || path.extension() == ".stored"; });
  std::optional<Pushed> pushed;
  started->push->finish(deadline, world.io.get_executor(), [&](Pushed got) { pushed = std::move(got); });
  ASSERT_TRUE(dagda::test::run_paced(world, [&] {
    if (!whole) held.run_one();
    return whole && held.size() >= 2;
  })) << (pushed ? pushed->why + pushed->pack_refused : "the new tips were never asked for");

  files.fail_reads(".stored", 0);
  ASSERT_TRUE(held.run_one());
  ASSERT_EQ(files.failed_reads(), 1u) << "what was queued was not a read of the new pack";
  dagda::test::run_paced(world, [&] { return pushed.has_value(); }, std::chrono::milliseconds(200));
  ASSERT_FALSE(pushed) << "answered with a read of its pack still queued";

  ASSERT_TRUE(dagda::test::run_paced(world, [&] {
    held.run_one();
    return pushed.has_value();
  })) << "never answered";
  EXPECT_FALSE(pushed->finished);
  EXPECT_NE(pushed->why.find(".stored could not be read"), std::string::npos) << pushed->why;
  EXPECT_FALSE(pushed->committed);
  EXPECT_TRUE(files.files().empty()) << "a spool file was left";
}

// Who may force needs no fast-forward check, so nothing of the new pack is
// read back: once its file is whole the push gives its pool nothing more.
TEST_F(PushTest, APushByOneWhoMayForceReadsNothingOfItsPackBack) {
  const auto first = push(0, body({{null, r.c3, "refs/heads/main"}, {null, r.c3, "refs/heads/next"}}, r.pack));
  ASSERT_TRUE(first && first->committed && first->committed->done()) << (first ? first->why : "never answered");
  const auto one = testing::StoredRepository::commit(r.t3, r.c3, 1700000600);
  const auto two = testing::StoredRepository::commit(r.t3, r.c3, 1700000700);
  const auto one_id = git::object_id(sha1, git::ObjectType::commit, bytes_of(one));
  const auto two_id = git::object_id(sha1, git::ObjectType::commit, bytes_of(two));

  const ilmarinen::testing::HeldExecutor held(world.io);
  const auto started = call<PushStarted>(world, [&](auto executor, auto done) {
    Push::start(repositories.at(0), packs.at(0), held, a_repo(), spool, files, entropy, true, {}, deadline, executor, done);
  });
  ASSERT_TRUE(started && started->push) << (started ? started->why : "never started");
  std::optional<std::optional<std::string>> fed;
  started->push->feed(
      body({{r.c3, one_id, "refs/heads/main"}, {r.c3, two_id, "refs/heads/next"}}, pack_of({{git::ObjectType::commit, one}, {git::ObjectType::commit, two}})),
      world.io.get_executor(), [&](std::optional<std::string> refused) { fed = std::move(refused); });
  ASSERT_TRUE(dagda::test::run_paced(world, [&] {
    held.run_one();
    return fed.has_value();
  }));
  ASSERT_FALSE(*fed) << **fed;

  bool whole = false;
  files.on_close([&](const std::filesystem::path& path) { whole = whole || path.extension() == ".stored"; });
  std::optional<Pushed> pushed;
  started->push->finish(deadline, world.io.get_executor(), [&](Pushed got) { pushed = std::move(got); });
  EXPECT_TRUE(dagda::test::run_paced(world,
                                     [&] {
                                       if (!whole) held.run_one();
                                       return pushed.has_value();
                                     }))
      << "never answered, with " << held.size() << " still asked of the pool";
  EXPECT_EQ(held.size(), 0u);
  while (held.run_one()) {
  }
  ASSERT_TRUE(pushed);
  EXPECT_TRUE(pushed->finished) << pushed->why;
  EXPECT_TRUE(pushed->committed && pushed->committed->done()) << pushed->report;
}

TEST_F(PushTest, ASecondFinishIsRefusedAsTheCallersMistake) {
  const auto pushing = started(0);
  ASSERT_TRUE(pushing);
  const auto fed = call<std::optional<std::string>>(
      world, [&](auto executor, auto done) { pushing->feed(body({{null, r.c3, "refs/heads/main"}}, r.pack), executor, done); });
  ASSERT_TRUE(fed && !*fed);
  std::optional<Pushed> pushed;
  pushing->finish(deadline, world.io.get_executor(), [&](Pushed got) { pushed = std::move(got); });
  bool again = false;
  EXPECT_THROW(pushing->finish(deadline, world.io.get_executor(), [&](Pushed) { again = true; }), std::logic_error);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return pushed.has_value(); })) << "the first finish was lost";
  EXPECT_TRUE(pushed->finished) << pushed->why;
  EXPECT_TRUE(pushed->committed && pushed->committed->done());
  EXPECT_FALSE(again);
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

// A limit that is not positive is the caller's mistake, not a push out of
// time: it is refused at once, before anything of the push's end is begun, so
// nothing is committed and the same push still ends under a good limit.
TEST_F(PushTest, ALimitThatIsNotPositiveIsRefusedAsTheCallersMistake) {
  auto pushing = started(0);
  ASSERT_TRUE(pushing);
  const auto fed = call<std::optional<std::string>>(
      world, [&](auto executor, auto done) { pushing->feed(body({{null, r.c3, "refs/heads/main"}}, r.pack), executor, done); });
  ASSERT_TRUE(fed && !*fed) << (fed ? **fed : "never answered");
  for (const auto limit : {std::chrono::milliseconds(0), std::chrono::milliseconds(-1)}) {
    ASSERT_THROW(pushing->finish(limit, world.io.get_executor(), [](Pushed) { ADD_FAILURE() << "a refused limit was answered as a push"; }),
                 std::invalid_argument);
  }
  EXPECT_TRUE(served(0, [](const Snapshot& s) { return !s.resolve("refs/heads/main"); })) << "a refused limit moved the ref";
  const auto finished = call<Pushed>(world, [&](auto executor, auto done) { pushing->finish(deadline, executor, done); });
  ASSERT_TRUE(finished && finished->finished) << (finished ? finished->why : "never answered");
  EXPECT_EQ(lines_of(finished->report), (std::vector<std::string>{"unpack ok", "ok refs/heads/main", "<flush>"}));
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
