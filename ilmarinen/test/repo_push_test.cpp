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
// fails its feed. Checked against every pack the repository holds, those its
// indexes do not name among them: over indexes built before the last push, a
// push standing on what that one brought is taken, one naming a tree nobody
// holds is refused, and a branch is moved forward only.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/repo/maintenance.h"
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
        Push::start(repositories.at(i), packs.at(i), blocking.get_executor(), a_repo(), spool, may_force, {}, deadline, executor, done);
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

  testing::StoredRepository r;
};

TEST_F(PushTest, APushIsStoredCommittedReportedAndServedFromAnotherNode) {
  const auto pushed = push(1, body({{null, r.c3, "refs/heads/main"}}, r.pack));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  EXPECT_EQ(lines_of(pushed->report), (std::vector<std::string>{"unpack ok", "ok refs/heads/main", "<flush>"}));
  ASSERT_TRUE(pushed->committed && pushed->committed->done());
  const auto snapshot = served(2, [&](const Snapshot& s) { return s.resolve("refs/heads/main") == r.c3; });
  ASSERT_TRUE(snapshot) << "node 2 never served the push";
  ASSERT_EQ(snapshot->packs.size(), 1u);
  EXPECT_TRUE(snapshot->locator().find(r.blob3));
  // The spool files are gone.
  EXPECT_TRUE(std::filesystem::is_empty(spool));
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

TEST_F(PushTest, ANonFastForwardIsRefusedWithNothingCommitted) {
  ASSERT_TRUE(push(0, body({{null, r.c3, "refs/heads/main"}}, r.pack)));
  // orphan is no descendant of c3; its objects are all held already.
  const auto pushed = push(0, body({{r.c3, r.orphan, "refs/heads/main"}}, pack_of({})));
  ASSERT_TRUE(pushed && pushed->finished) << (pushed ? pushed->why : "never answered");
  EXPECT_EQ(lines_of(pushed->report), (std::vector<std::string>{"unpack ok", "ng refs/heads/main non-fast-forward", "<flush>"}));
  EXPECT_FALSE(pushed->committed);
  EXPECT_TRUE(pushed->pack_refused.empty());
}

TEST_F(PushTest, OverIndexesBuiltBeforeTheLastPushEveryPackIsStillSearched) {
  using testing::StoredRepository;
  const auto id_of = [](git::ObjectType type, const std::string& content) { return git::object_id(sha1, type, bytes_of(content)); };
  const auto main_to = [&](const git::ObjectId& old, const git::ObjectId& now, const std::vector<std::pair<git::ObjectType, std::string>>& objects) {
    return push(0, body({{old, now, "refs/heads/main"}}, pack_of(objects)));
  };
  const std::vector<std::string> taken{"unpack ok", "ok refs/heads/main", "<flush>"};

  const auto first = push(0, body({{null, r.c3, "refs/heads/main"}}, r.pack));
  ASSERT_TRUE(first && first->committed && first->committed->done()) << (first ? first->why : "never answered");
  const auto maintenance =
      Maintenance::make(stores.api(0), packs.at(0), world.io.get_executor(), dannan::status::ScopedLogger(dannan::status::null_sink(), "maint"));
  const auto built = call<Maintained>(world, [&](auto executor, auto done) { maintenance->maintain(repositories.at(0), a_repo(), executor, done); });
  ASSERT_TRUE(built && built->finished) << (built ? built->why : "never answered");
  ASSERT_EQ(built->built, 1u);

  // c4 brings a tree and a blob of its own, all outside the indexes.
  const std::string four = "four\n";
  const auto t4 = StoredRepository::entry("100644", "d", id_of(git::ObjectType::blob, four));
  const auto c4 = StoredRepository::commit(id_of(git::ObjectType::tree, t4), r.c3, 1700000600);
  const auto c4_id = id_of(git::ObjectType::commit, c4);
  const auto second = main_to(r.c3, c4_id, {{git::ObjectType::blob, four}, {git::ObjectType::tree, t4}, {git::ObjectType::commit, c4}});
  ASSERT_TRUE(second && second->committed && second->committed->done()) << (second ? second->why : "never answered");
  const auto stale = served(0, [&](const Snapshot& s) { return s.resolve("refs/heads/main") == c4_id; });
  ASSERT_TRUE(stale && stale->reach) << (stale ? stale->reach_why : "not served");
  ASSERT_FALSE(stale->reach->position(c4_id));

  // c5 is a commit alone: its parent and its tree are c4's.
  const auto c5 = StoredRepository::commit(id_of(git::ObjectType::tree, t4), c4_id, 1700000700);
  const auto c5_id = id_of(git::ObjectType::commit, c5);
  const auto stands = main_to(c4_id, c5_id, {{git::ObjectType::commit, c5}});
  ASSERT_TRUE(stands && stands->finished) << (stands ? stands->why : "never answered");
  EXPECT_EQ(lines_of(stands->report), taken);

  // A tree nobody holds.
  const auto absent = id_of(git::ObjectType::tree, StoredRepository::entry("100644", "nowhere", r.blob1));
  const auto c6 = StoredRepository::commit(absent, c5_id, 1700000800);
  const auto missing = main_to(c5_id, id_of(git::ObjectType::commit, c6), {{git::ObjectType::commit, c6}});
  ASSERT_TRUE(missing && missing->finished) << (missing ? missing->why : "never answered");
  EXPECT_FALSE(missing->committed);
  EXPECT_FALSE(missing->pack_refused.empty());

  // Beside c4, on c3: no descendant of main's c5.
  const auto beside = StoredRepository::commit(r.t3, r.c3, 1700000900);
  const auto forced = main_to(c5_id, id_of(git::ObjectType::commit, beside), {{git::ObjectType::commit, beside}});
  ASSERT_TRUE(forced && forced->finished) << (forced ? forced->why : "never answered");
  EXPECT_EQ(lines_of(forced->report), (std::vector<std::string>{"unpack ok", "ng refs/heads/main non-fast-forward", "<flush>"}));
  EXPECT_FALSE(forced->committed);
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

}  // namespace
}  // namespace ilmarinen::repo
