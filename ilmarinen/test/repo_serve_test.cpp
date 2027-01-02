//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A repository served from Dagda (design, sections 4.1 and 4.5) on three
// simulated nodes: its pack stored and named on one node, then on another a
// snapshot loaded at one head, asking first whether the node is caught up;
// ls-refs listed and a clone's fetch answered from that snapshot, the pack
// read piece by piece from the store, holding every object the wanted commit
// reaches. A repository that is not there loads as nothing. A command that
// throws ends the serving with its message. No node is special (Tom,
// 2026-12-02; design 4.4, 4.5): a node cut off from its peers serves what it
// has, and a push to a node alone is acknowledged there and reaches the
// others once they hear it. git bounds no count of packs: a repository of
// more than 4096 loads and is cloned (capability principle). Serving's
// deadline is measured by the time it is handed, never the machine's
// clock: a read that returns after that time has passed the deadline ends
// it. However a serving ends, it is answered only once every read it asked
// for is back, the first end being the one told: whoever asked then lets go
// of what the reads use. A read waits for room in the answer before it is
// issued, and that wait, a slow client's and not the store's, counts against
// no budget.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/repo/fetch_command.h"
#include "ilmarinen/repo/ls_refs.h"
#include "ilmarinen/repo/serve.h"
#include "ilmarinen/repo/snapshot.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::repo {
namespace {

using testing::call;

const auto sha1 = git::ObjectFormat::sha1;
const git::ObjectId null = git::ObjectId::null(sha1);

RepoId a_repo(uint8_t n = 1) {
  RepoId repo;
  repo.bytes.fill(n);
  return repo;
}

std::vector<std::string> lines_of(const std::string& bytes, std::vector<uint8_t>* pack = nullptr) {
  std::vector<std::string> out;
  protocol::PktLineReader reader;
  reader.feed(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
  bool in_pack = false;
  while (auto packet = reader.next()) {
    if (packet->kind == protocol::PacketKind::flush) {
      out.push_back("<flush>");
    } else if (packet->kind == protocol::PacketKind::delim) {
      out.push_back("<delim>");
    } else if (in_pack) {
      if (pack && packet->payload[0] == 1) pack->insert(pack->end(), packet->payload.begin() + 1, packet->payload.end());
    } else {
      out.emplace_back(packet->text());
      in_pack = packet->text() == "packfile";
    }
  }
  return out;
}

std::set<git::ObjectId> ids_in(const std::vector<uint8_t>& pack) {
  git::PackScanner scanner(sha1, {});
  std::vector<git::PackEntry> entries;
  scanner.feed(pack, entries);
  scanner.finish();
  std::set<git::ObjectId> out;
  for (const auto& object : git::resolve_deltas(sha1, entries, git::memory_reader(pack, sha1, 1 << 20), {}, {}).objects) out.insert(object.id);
  return out;
}

class ServeTest : public testing::SimRepositories {
 protected:
  // The stored repository's pack on node 0, main at c3 and the tag v3, every
  // node caught up with it.
  void make() {
    ASSERT_TRUE(commit(0, {CreateRepo{a_repo(), {sha1, "refs/heads/main"}}}).done());
    const auto pack = store_pack(0, a_repo(), r.pack);
    ASSERT_TRUE(pack);
    added = *pack;
    const auto pushed = commit(0, {*pack, UpdateRef{a_repo(), "refs/heads/main", null, r.c3}, UpdateRef{a_repo(), "refs/tags/v3", null, r.tag}}, true);
    ASSERT_TRUE(pushed.done()) << pushed.why;
  }

  std::optional<SnapshotLoaded> load(size_t i, const RepoId& repo = a_repo()) {
    return call<SnapshotLoaded>(world, [&](auto executor, auto done) { load_snapshot(repositories.at(i), packs.at(i), repo, true, deadline, executor, done); });
  }

  // A snapshot of the repository on node `i`, converging until it is there.
  std::shared_ptr<const Snapshot> loaded(size_t i) {
    for (int attempt = 0; attempt < 100; ++attempt) {
      converge(i, a_repo());
      const auto got = load(i);
      if (got && got->finished && got->snapshot && !got->snapshot->refs.empty()) return got->snapshot;
      dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
    }
    return nullptr;
  }

  std::optional<Served> run(size_t i, std::shared_ptr<const Snapshot> snapshot, Commanded command) {
    return call<Served>(world,
                        [&](auto executor, auto done) { serve(stored_ranges(packs.at(i), snapshot), room_always, command, time, deadline, executor, done); });
  }

  testing::StoredRepository r;
  AddPack added;
};

TEST_F(ServeTest, ARepositoryStoredOnOneNodeIsListedAndClonedFromAnother) {
  make();
  const auto snapshot = loaded(2);
  ASSERT_TRUE(snapshot) << "node 2 never loaded the repository";
  EXPECT_EQ(snapshot->meta.head, "refs/heads/main");
  ASSERT_EQ(snapshot->packs.size(), 1u);
  EXPECT_EQ(snapshot->packs[0].name, name_of(added.pack));
  EXPECT_EQ(snapshot->resolve("refs/heads/main"), r.c3);
  EXPECT_EQ(snapshot->tags(), std::vector<git::ObjectId>{r.tag});

  std::string listed;
  auto ls = std::make_shared<LsRefsCommand>(sha1, protocol::parse_ls_refs({"symrefs", "peel"}), snapshot->meta, snapshot->refs, snapshot->locator(),
                                            snapshot->packs, [&](std::string_view bytes) { listed.append(bytes); });
  const auto ls_served = run(2, snapshot, commanded(ls));
  ASSERT_TRUE(ls_served && ls_served->finished) << (ls_served ? ls_served->why : "never answered");
  EXPECT_EQ(lines_of(listed), (std::vector<std::string>{r.c3.hex() + " HEAD symref-target:refs/heads/main", r.c3.hex() + " refs/heads/main",
                                                        r.tag.hex() + " refs/tags/v3 peeled:" + r.c3.hex(), "<flush>"}));

  std::string response;
  const RefResolver resolve = [snapshot](const std::string& name) { return snapshot->resolve(name); };
  auto fetch = std::make_shared<FetchCommand>(sha1, protocol::parse_fetch(sha1, {"want " + r.c3.hex(), "done", "ofs-delta"}), resolve, snapshot->tags(),
                                              snapshot->locator(), snapshot->packs, [&](std::string_view bytes) { response.append(bytes); });
  const auto fetched = run(2, snapshot, commanded(fetch));
  ASSERT_TRUE(fetched && fetched->finished) << (fetched ? fetched->why : "never answered");
  std::vector<uint8_t> pack;
  const auto lines = lines_of(response, &pack);
  ASSERT_FALSE(lines.empty());
  EXPECT_EQ(lines[0], "packfile");
  EXPECT_EQ(ids_in(pack), (std::set<git::ObjectId>{r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3}));
}

TEST_F(ServeTest, ARepositoryNotThereLoadsAsNothing) {
  make();
  // One in the shard that holds the repository, so the shard has a head here
  // (on a cluster, `ilmarinend init` makes each shard's first commit).
  uint8_t other = 2;
  while (shard_of(a_repo(other), shards) != shard_of(a_repo(), shards)) ++other;
  ASSERT_TRUE(loaded(1));
  const auto got = load(1, a_repo(other));
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  EXPECT_TRUE(got->caught_up);
  EXPECT_FALSE(got->snapshot);
}

TEST_F(ServeTest, ANodeCutOffFromItsPeersServesWhatItHas) {
  // Design 4.5: the caught-up question is asked, bounded, and a node that
  // cannot hear its peers reads its own view rather than refusing.
  make();
  ASSERT_TRUE(loaded(2));
  nodes.network().partition({{2}, {0, 1}});
  const auto cut_off = call<SnapshotLoaded>(world, [&](auto executor, auto done) {
    load_snapshot(repositories.at(2), packs.at(2), a_repo(), true, std::chrono::milliseconds(10000), executor, done);
  });
  ASSERT_TRUE(cut_off && cut_off->finished) << (cut_off ? cut_off->why : "never answered");
  EXPECT_FALSE(cut_off->caught_up);
  ASSERT_TRUE(cut_off->snapshot);
  EXPECT_EQ(cut_off->snapshot->resolve("refs/heads/main"), r.c3);
  nodes.network().heal();
}

TEST_F(ServeTest, ACaughtUpQuestionItsPeersLeaveUnansweredEndsAtItsBound) {
  // Design 4.5: the caught-up question is bounded by catch_up, not by the
  // whole load. The peers fall silent as it is asked, still heard: it ends at
  // catch_up, and the steps after it have the rest of the load's time.
  make();
  ASSERT_TRUE(loaded(2));
  SnapshotLimits limits;
  limits.catch_up = std::chrono::milliseconds(200);
  constexpr std::chrono::milliseconds whole{60000};
  nodes.network().partition({{2}, {0, 1}});
  const auto asked = time.now();
  const auto got = call<SnapshotLoaded>(
      world, [&](auto executor, auto done) { load_snapshot(repositories.at(2), packs.at(2), a_repo(), true, whole, executor, done, limits); });
  const auto took = time.now() - asked;
  nodes.network().heal();
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  EXPECT_FALSE(got->caught_up);
  ASSERT_TRUE(got->snapshot);
  EXPECT_EQ(got->snapshot->resolve("refs/heads/main"), r.c3);
  EXPECT_LT(took, limits.catch_up * 2) << "the question took " << std::chrono::duration_cast<std::chrono::milliseconds>(took).count() << " ms";
}

TEST_F(ServeTest, ANodeBackFromAwayLoadsWhatItsPeersPushedMeanwhileAtTheFirstLoad) {
  // Design 4.5: the fresh caught-up question waits for this node to take the
  // heads it lacks, and may answer at a head committed here but not yet
  // decoded; the load then takes the peers' heads rather than failing (the
  // restart 503, 2026-12-06). One load, no retry.
  nodes.network().partition({{2}, {0, 1}});
  make();
  nodes.network().heal();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return testing::everyone_knows_everyone(nodes); })) << "the nodes never met again";
  const auto got = load(2);
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  ASSERT_TRUE(got->snapshot) << "the repository its peers made was not found";
  EXPECT_EQ(got->snapshot->resolve("refs/heads/main"), r.c3);
}

TEST_F(ServeTest, APushToANodeAloneIsAcknowledgedAndReachesItsPeersWhenTheyReturn) {
  // Design 4.4: no node is special, and the only node working accepts every
  // write, well past every bound on hearing its peers. Healed, the others
  // take it.
  make();
  ASSERT_TRUE(loaded(2));
  nodes.network().partition({{2}, {0, 1}});
  // Waits 30 s for the store's work to spread: Dagda 0.8.6 gives no report that its threads' work is done.
  dagda::test::run_paced(world, [] { return false; }, std::chrono::seconds(30));
  const auto other = a_repo(9);
  ASSERT_TRUE(commit(2, {CreateRepo{other, {sha1, "refs/heads/main"}}}).done()) << "the repository was not made on the node alone";
  const auto pack = store_pack(2, other, r.pack);
  ASSERT_TRUE(pack) << "the pack was not stored on the node alone";
  const auto pushed = commit(2, {*pack, UpdateRef{other, "refs/heads/main", null, r.c3}}, true);
  ASSERT_TRUE(pushed.done()) << pushed.why;
  nodes.network().heal();
  std::optional<git::ObjectId> seen;
  for (int attempt = 0; attempt < 100 && !seen; ++attempt) {
    converge(0, other);
    const auto got = load(0, other);
    if (got && got->finished && got->snapshot) seen = got->snapshot->resolve("refs/heads/main");
    if (!seen) dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
  }
  EXPECT_EQ(seen, r.c3) << "node 0 never took the push made alone on node 2";
}

TEST_F(ServeTest, APushIsAcknowledgedWithAnyOneNodeCutOff) {
  // Design 4.5: the push's majority is any two of three, whichever node is cut.
  make();
  for (size_t i = 1; i < nodes.size(); ++i) ASSERT_TRUE(loaded(i));
  for (size_t cut = 0; cut < nodes.size(); ++cut) {
    const size_t a = (cut + 1) % 3;
    const size_t b = (cut + 2) % 3;
    nodes.network().partition({{cut}, {a, b}});
    const auto pushed = commit(a, {UpdateRef{a_repo(), "refs/heads/cut-" + std::to_string(cut), null, r.c2}});
    EXPECT_TRUE(pushed.done()) << "node " << cut << " cut off: " << pushed.why;
    nodes.network().heal();
    for (size_t i = 0; i < nodes.size(); ++i) converge(i, a_repo());
  }
}

TEST_F(ServeTest, ACommandThatThrowsEndsTheServingWithItsMessage) {
  make();
  const auto snapshot = loaded(1);
  ASSERT_TRUE(snapshot);
  Commanded failing{[]() -> std::vector<Range> { throw std::runtime_error("the command's own refusal"); }, [](const Range&, std::span<const uint8_t>) {},
                    [] { return false; }};
  const auto served = run(1, snapshot, failing);
  ASSERT_TRUE(served);
  EXPECT_FALSE(served->finished);
  EXPECT_EQ(served->why, "the command's own refusal");
}

TEST_F(ServeTest, ARepositoryOfMoreThan4096PacksIsListedAndCloned) {
  // git bounds no count of packs, so neither does a load: a repository
  // holding more packs than any earlier bound (4096) loads and is cloned.
  make();
  constexpr size_t more = 4096;
  std::vector<Operation> batch;
  for (size_t n = 0; n < more; ++n) {
    std::vector<uint8_t> bytes;
    git::PackWriter writer(sha1, 1, [&](std::span<const uint8_t> b) { bytes.insert(bytes.end(), b.begin(), b.end()); });
    const std::string content = "blob " + std::to_string(n) + "\n";
    writer.add_object(git::ObjectType::blob, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(content.data()), content.size()));
    writer.finish();
    const auto pack = store_pack(0, a_repo(), bytes);
    ASSERT_TRUE(pack);
    batch.push_back(*pack);
    if (batch.size() == 1024 || n + 1 == more) {
      const auto committed = commit(0, std::move(batch));
      ASSERT_TRUE(committed.done()) << committed.why;
      batch.clear();
    }
  }
  std::shared_ptr<const Snapshot> snapshot;
  for (int attempt = 0; attempt < 100 && !snapshot; ++attempt) {
    converge(2, a_repo());
    const auto got = load(2);
    ASSERT_TRUE(got);
    if (got->finished && got->snapshot && got->snapshot->packs.size() == more + 1) {
      snapshot = got->snapshot;
    } else if (!got->finished) {
      ASSERT_EQ(got->why, "") << "a load past 4096 packs is refused";
    }
    if (!snapshot) dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
  }
  ASSERT_TRUE(snapshot) << "node 2 never loaded every pack";

  std::string response;
  const RefResolver resolve = [snapshot](const std::string& name) { return snapshot->resolve(name); };
  auto fetch = std::make_shared<FetchCommand>(sha1, protocol::parse_fetch(sha1, {"want " + r.c3.hex(), "done", "ofs-delta"}), resolve, snapshot->tags(),
                                              snapshot->locator(), snapshot->packs, [&](std::string_view bytes) { response.append(bytes); });
  const auto fetched = run(2, snapshot, commanded(fetch));
  ASSERT_TRUE(fetched && fetched->finished) << (fetched ? fetched->why : "never answered");
  std::vector<uint8_t> pack;
  ASSERT_FALSE(lines_of(response, &pack).empty());
  EXPECT_EQ(ids_in(pack), (std::set<git::ObjectId>{r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3}));
}

// No cluster: a source that holds each read until the test answers it, and
// time that moves only when the test moves it.
TEST(ServeDeadlineTest, AReadAnsweredAfterTheGivenTimePassesTheDeadlineEndsTheServing) {
  dannan::test::SteppedTime time;
  boost::asio::io_context io;
  size_t asked = 0;
  std::function<void(RangeRead)> held;
  const RangeSource source = [&](const Range&, std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(RangeRead)> done) {
    ++asked;
    held = std::move(done);
  };
  size_t requested = 0;
  Commanded command{[&]() -> std::vector<Range> {
                      if (requested == 2) return {};
                      ++requested;
                      Range range{};
                      range.length = 10;
                      return {range};
                    },
                    [](const Range&, std::span<const uint8_t>) {}, [&] { return requested == 2; }};
  std::optional<Served> served;
  serve(source, room_always, command, time, std::chrono::milliseconds(1000), io.get_executor(), [&](Served got) { served = std::move(got); });
  io.run();
  ASSERT_EQ(asked, 1u);
  ASSERT_TRUE(held);

  time.advance(std::chrono::milliseconds(2000));
  RangeRead first;
  first.finished = true;
  first.bytes.assign(10, 0);
  auto answer = std::move(held);
  answer(std::move(first));
  io.restart();
  io.run();
  ASSERT_TRUE(served) << "the serving went on past its deadline (asked " << asked << " reads)";
  EXPECT_FALSE(served->finished);
  EXPECT_EQ(served->why, "serving the repository: past its deadline");
  EXPECT_EQ(asked, 1u);
}

// The deadline bounds progress, not the whole serving: a fetch that keeps
// moving is never cut off, however long it takes in all (git has no total).
// Each read is answered at nine tenths of the deadline, three in turn, so
// the serving runs past the deadline in all and still finishes.
TEST(ServeDeadlineTest, AServingWhoseReadsEachArriveWithinTheDeadlineFinishesPastItInAll) {
  dannan::test::SteppedTime time;
  boost::asio::io_context io;
  size_t asked = 0;
  std::function<void(RangeRead)> held;
  const RangeSource source = [&](const Range&, std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(RangeRead)> done) {
    ++asked;
    held = std::move(done);
  };
  size_t requested = 0;
  size_t supplied = 0;
  Commanded command{[&]() -> std::vector<Range> {
                      if (requested == 3 || requested != supplied) return {};
                      ++requested;
                      Range range{};
                      range.offset = requested;
                      range.length = 10;
                      return {range};
                    },
                    [&](const Range&, std::span<const uint8_t>) { ++supplied; }, [&] { return supplied == 3; }};
  std::optional<Served> served;
  serve(source, room_always, command, time, std::chrono::milliseconds(1000), io.get_executor(), [&](Served got) { served = std::move(got); });
  io.run();
  for (size_t i = 0; i < 3; ++i) {
    ASSERT_FALSE(served) << "ended after " << i << " reads: " << served->why;
    ASSERT_EQ(asked, i + 1);
    ASSERT_TRUE(held);
    time.advance(std::chrono::milliseconds(900));
    RangeRead read;
    read.finished = true;
    read.bytes.assign(10, 0);
    auto answer = std::move(held);
    answer(std::move(read));
    io.restart();
    io.run();
  }
  ASSERT_TRUE(served) << "never answered";
  EXPECT_TRUE(served->finished) << served->why;
  EXPECT_EQ(supplied, 3u);
}

// Progress is bytes that arrived: answers that carry none do not restart
// the deadline, so a serving answered only with nothing still ends within it.
TEST(ServeDeadlineTest, AServingAnsweredOnlyWithNoBytesEndsAtTheDeadline) {
  dannan::test::SteppedTime time;
  boost::asio::io_context io;
  size_t asked = 0;
  std::function<void(RangeRead)> held;
  const RangeSource source = [&](const Range&, std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(RangeRead)> done) {
    ++asked;
    held = std::move(done);
  };
  Commanded command{[&]() -> std::vector<Range> {
                      if (held) return {};
                      Range range{};
                      range.offset = asked;
                      range.length = 10;
                      return {range};
                    },
                    [&](const Range&, std::span<const uint8_t>) {}, [] { return false; }};
  std::optional<Served> served;
  serve(source, room_always, command, time, std::chrono::milliseconds(1000), io.get_executor(), [&](Served got) { served = std::move(got); });
  io.run();
  for (size_t i = 0; i < 5 && !served; ++i) {
    ASSERT_TRUE(held) << "no read outstanding after " << i << " answers";
    time.advance(std::chrono::milliseconds(900));
    RangeRead read;
    read.finished = true;
    auto answer = std::move(held);
    held = nullptr;
    answer(std::move(read));
    io.restart();
    io.run();
  }
  ASSERT_TRUE(served) << "still serving after five empty answers";
  EXPECT_FALSE(served->finished);
  EXPECT_LE(asked, 2u) << "empty answers restarted the deadline";
}

// Time is kept whole, never cut to the millisecond: answers with no bytes
// that each come back in under a millisecond still add up to the deadline.
// Each is answered 900 us after its issue, so 1112 of them pass 1000 ms; the
// source gives up at 2000, well past the deadline's worth, so that a serving
// which never ends fails here rather than hanging.
TEST(ServeDeadlineTest, EmptyAnswersEachUnderAMillisecondStillEndAtTheDeadline) {
  dannan::test::SteppedTime time;
  boost::asio::io_context io;
  size_t asked = 0;
  std::function<void(RangeRead)> held;
  const RangeSource source = [&](const Range&, std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(RangeRead)> done) {
    ++asked;
    held = std::move(done);
  };
  Commanded command{[&]() -> std::vector<Range> {
                      if (held) return {};
                      Range range{};
                      range.offset = asked;
                      range.length = 10;
                      return {range};
                    },
                    [&](const Range&, std::span<const uint8_t>) {}, [] { return false; }};
  std::optional<Served> served;
  serve(source, room_always, command, time, std::chrono::milliseconds(1000), io.get_executor(), [&](Served got) { served = std::move(got); });
  io.run();
  constexpr size_t kGivesUpAt = 2000;
  for (size_t i = 0; i < kGivesUpAt && !served; ++i) {
    ASSERT_TRUE(held) << "no read outstanding after " << i << " answers";
    time.advance(std::chrono::microseconds(900));
    RangeRead read;
    read.finished = true;
    auto answer = std::move(held);
    held = nullptr;
    answer(std::move(read));
    io.restart();
    io.run();
  }
  ASSERT_TRUE(served) << "still serving after " << kGivesUpAt << " empty answers of 900 us each";
  EXPECT_FALSE(served->finished);
  EXPECT_EQ(served->why, "serving the repository: past its deadline");
  EXPECT_EQ(asked, 1112u);
}

// A client that reads slowly is not the store being slow: time a read waits
// for room in the answer is not time with a read out, so it counts against
// no budget. The first read has room at once
// and is answered at nine tenths of the deadline; the second waits five
// deadlines for room. Once issued it is given the whole deadline from its
// issue, is answered at once, and the serving finishes.
TEST(ServeDeadlineTest, AReadWaitingForRoomCountsAgainstNoBudget) {
  dannan::test::SteppedTime time;
  boost::asio::io_context io;
  std::vector<std::chrono::milliseconds> given;
  std::function<void(RangeRead)> held;
  const RangeSource source = [&](const Range&, std::chrono::milliseconds deadline, boost::asio::any_io_executor, std::function<void(RangeRead)> done) {
    given.push_back(deadline);
    held = std::move(done);
  };
  size_t rooms = 0;
  std::function<void(bool)> waiting;
  const WhenRoom when_room = [&](std::function<void(bool ok)> go) {
    if (++rooms == 1) return go(true);
    waiting = std::move(go);
  };
  size_t requested = 0;
  size_t supplied = 0;
  Commanded command{[&]() -> std::vector<Range> {
                      if (requested == 2 || requested != supplied) return {};
                      ++requested;
                      Range range{};
                      range.offset = requested;
                      range.length = 10;
                      return {range};
                    },
                    [&](const Range&, std::span<const uint8_t>) { ++supplied; }, [&] { return supplied == 2; }};
  const auto answer = [&] {
    RangeRead read;
    read.finished = true;
    read.bytes.assign(10, 0);
    auto done = std::move(held);
    held = nullptr;
    done(std::move(read));
    io.restart();
    io.run();
  };
  std::optional<Served> served;
  serve(source, when_room, command, time, std::chrono::milliseconds(1000), io.get_executor(), [&](Served got) { served = std::move(got); });
  io.run();
  ASSERT_TRUE(held) << "the first read, with room, was not issued";
  time.advance(std::chrono::milliseconds(900));
  answer();
  ASSERT_FALSE(served) << "ended after the first read: " << served->why;
  ASSERT_TRUE(waiting) << "the second read did not wait for room";
  ASSERT_FALSE(held) << "the second read was issued before there was room";

  time.advance(std::chrono::milliseconds(5000));
  auto go = std::move(waiting);
  go(true);
  io.restart();
  io.run();
  ASSERT_FALSE(served) << "ended while the read waited for room: " << served->why;
  ASSERT_TRUE(held) << "room came and the read was not issued";
  ASSERT_EQ(given.size(), 2u);
  EXPECT_EQ(given[1], std::chrono::milliseconds(1000)) << "the read was not given the whole deadline from its issue";
  answer();
  ASSERT_TRUE(served) << "never answered";
  EXPECT_TRUE(served->finished) << served->why;
  EXPECT_EQ(supplied, 2u);
}

// No cluster: a command that asks for `count` ranges at once, over a source
// that holds each read until the test answers it.
struct HeldReads {
  explicit HeldReads(size_t count, std::optional<uint64_t> refused = std::nullopt) : wanted(count), refused_offset(refused) {}

  void start() {
    const RangeSource source = [this](const Range& range, std::chrono::milliseconds, boost::asio::any_io_executor, std::function<void(RangeRead)> done) {
      asked.push_back(range.offset);
      if (range.offset == refused_offset) throw std::invalid_argument("a range past the pack");
      held.push_back(std::move(done));
    };
    Commanded command{[this]() -> std::vector<Range> {
                        std::vector<Range> out;
                        for (; next < wanted; ++next) {
                          Range range{};
                          range.offset = next;
                          range.length = 10;
                          out.push_back(range);
                        }
                        return out;
                      },
                      [this](const Range&, std::span<const uint8_t>) { ++supplied; }, [this] { return supplied == wanted; }};
    serve(source, room_always, std::move(command), time, std::chrono::milliseconds(1000), io.get_executor(), [this](Served got) {
      ++answers;
      served = std::move(got);
    });
    run();
  }
  void run() {
    io.restart();
    io.run();
  }
  void answer(size_t i, bool finished, std::string why = {}) {
    RangeRead read;
    read.finished = finished;
    read.why = std::move(why);
    if (finished) read.bytes.assign(10, 0);
    auto done = std::move(held.at(i));
    done(std::move(read));
    run();
  }

  dannan::test::SteppedTime time;
  boost::asio::io_context io;
  const size_t wanted;
  const std::optional<uint64_t> refused_offset;
  size_t next = 0;
  size_t supplied = 0;
  std::vector<uint64_t> asked;
  std::vector<std::function<void(RangeRead)>> held;
  size_t answers = 0;
  std::optional<Served> served;
};

// Whoever asked for the serving lets go of what its reads use once it is
// answered (a push, its spool file), so no read may be out then.
TEST(ServeReadsTest, AServingThatFailsIsAnsweredOnlyOnceEveryReadIsBack) {
  HeldReads reads(3);
  reads.start();
  ASSERT_EQ(reads.held.size(), 3u);
  reads.answer(1, false, "the disk is gone");
  EXPECT_FALSE(reads.served) << "answered with two reads out";
  reads.answer(0, true);
  EXPECT_FALSE(reads.served) << "answered with one read out";
  reads.answer(2, false, "another reason");
  ASSERT_TRUE(reads.served) << "never answered";
  EXPECT_EQ(reads.answers, 1u);
  EXPECT_FALSE(reads.served->finished);
  EXPECT_EQ(reads.served->why, "the disk is gone") << "the first failure is the one told";
  EXPECT_EQ(reads.supplied, 0u) << "a serving that ended was still supplied";
}

TEST(ServeReadsTest, AServingPastItsDeadlineIsAnsweredOnlyOnceEveryReadIsBack) {
  HeldReads reads(2);
  reads.start();
  ASSERT_EQ(reads.held.size(), 2u);
  reads.time.advance(std::chrono::milliseconds(2000));
  reads.answer(0, true);
  EXPECT_FALSE(reads.served) << "answered with one read out";
  reads.answer(1, true);
  ASSERT_TRUE(reads.served) << "never answered";
  EXPECT_EQ(reads.answers, 1u);
  EXPECT_EQ(reads.served->why, "serving the repository: past its deadline");
}

TEST(ServeReadsTest, ARangeTheSourceRefusesStopsTheAskingAndWaitsForTheReadsOut) {
  HeldReads reads(4, 1);
  reads.start();
  EXPECT_EQ(reads.asked, (std::vector<uint64_t>{0, 1})) << "ranges were asked for after the serving had ended";
  EXPECT_FALSE(reads.served) << "answered with a read out";
  for (size_t i = 0; i < reads.held.size(); ++i) reads.answer(i, true);
  ASSERT_TRUE(reads.served) << "never answered";
  EXPECT_EQ(reads.answers, 1u);
  EXPECT_FALSE(reads.served->finished);
  EXPECT_EQ(reads.served->why, "a range past the pack");
}

}  // namespace
}  // namespace ilmarinen::repo
