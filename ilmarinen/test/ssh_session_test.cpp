//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A git session over SSH (design, section 6.3; gitprotocol-pack, "SSH
// Transport"; gitprotocol-v2; TODO/2026-12-07-ssh.md), served on one of
// three simulated Dagda nodes over a fake pipe, the client's stdin written by
// hand as git writes it. The session is given a target already admitted.
//
// - protocol v2: the capability advertisement, then each request answered in
//   turn on the one stream (ls-refs, then fetch), until a lone flush or the
//   end of stdin, which exit 0;
// - protocol v0 and v1, stateful: the refs advertised without no-done
//   ("version 1" first for v1), the needs answered, the haves read in rounds
//   and acknowledged, then the pack on side-band 1; a client wanting nothing
//   sends a flush and the session exits 0;
// - receive-pack: the refs the push checks against advertised, the commands
//   and the pack taken, and the report written once the body is whole, with
//   stdin still open, as git's send-pack leaves it; a delete-only push; a
//   lone flush pushes nothing and exits 0;
// - a request the protocol refuses is an ERR packet on stdout and exit 128.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/post.hpp>
#include <deque>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "dannan/status/log.h"
#include "ilmarinen/directory/records.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/receive_pack.h"
#include "ilmarinen/repo/snapshot.h"
#include "ilmarinen/ssh/pipe.h"
#include "ilmarinen/ssh/session.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::ssh {
namespace {

using repo::testing::call;
using repo::testing::StoredRepository;

const auto sha1 = git::ObjectFormat::sha1;
const git::ObjectId null = git::ObjectId::null(sha1);

std::vector<uint8_t> bytes_of(const std::string& text) { return {text.begin(), text.end()}; }

std::string pkt(const std::string& line) { return protocol::encode_data(line); }

// The packets of `bytes`: data as text, "<flush>" and "<delim>"; a side-band
// packet (its first byte 1, 2 or 3, which no line of the protocol begins
// with) is kept out: band 1's bytes go to `pack`, band 3's message is
// "<error> ...", band 2 (progress) is passed over.
std::vector<std::string> lines_of(const std::string& bytes, std::vector<uint8_t>* pack = nullptr) {
  std::vector<std::string> out;
  protocol::PktLineReader reader;
  reader.feed(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
  while (auto packet = reader.next()) {
    if (packet->kind == protocol::PacketKind::flush) {
      out.push_back("<flush>");
    } else if (packet->kind == protocol::PacketKind::delim) {
      out.push_back("<delim>");
    } else if (!packet->payload.empty() && packet->payload[0] >= 1 && packet->payload[0] <= 3) {
      if (packet->payload[0] == 1 && pack) pack->insert(pack->end(), packet->payload.begin() + 1, packet->payload.end());
      if (packet->payload[0] == 3) out.push_back("<error> " + std::string(packet->text().substr(1)));
    } else {
      out.emplace_back(packet->text());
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

// One pack of whole objects.
std::vector<uint8_t> pack_of(const std::vector<std::pair<git::ObjectType, std::string>>& objects) {
  std::vector<uint8_t> out;
  git::PackWriter writer(sha1, static_cast<uint32_t>(objects.size()), [&](std::span<const uint8_t> b) { out.insert(out.end(), b.begin(), b.end()); });
  for (const auto& [type, content] : objects) writer.add_object(type, bytes_of(content));
  writer.finish();
  return out;
}

// The client's end of the stream: stdin queued by give() and ended by
// close(), a read held until there is something to answer it with; stdout,
// stderr and the exit status recorded. Every completion is posted.
class FakePipe final : public Pipe {
 public:
  void give(std::string bytes) {
    _stdin.push_back(std::move(bytes));
    answer_read();
  }
  void close() {
    _closed = true;
    answer_read();
  }

  void read(size_t max, boost::asio::any_io_executor executor, std::function<void(PipeRead)> done) override {
    EXPECT_FALSE(_reading) << "one read at a time";
    EXPECT_FALSE(status) << "a read after exit";
    EXPECT_GT(max, 0u);
    _reading = Reading{max, std::move(executor), std::move(done)};
    answer_read();
  }
  void write(std::string bytes, boost::asio::any_io_executor executor, std::function<void(bool)> done) override {
    EXPECT_FALSE(status) << "a write after exit";
    out += bytes;
    boost::asio::post(executor, [done = std::move(done)] { done(true); });
  }
  void error(std::string bytes, boost::asio::any_io_executor executor, std::function<void(bool)> done) override {
    EXPECT_FALSE(status) << "an error after exit";
    err += bytes;
    boost::asio::post(executor, [done = std::move(done)] { done(true); });
  }
  void exit(uint8_t code, boost::asio::any_io_executor executor, std::function<void(bool)> done) override {
    EXPECT_FALSE(status) << "exit twice";
    status = code;
    boost::asio::post(executor, [done = std::move(done)] { done(true); });
  }

  std::string out, err;
  std::optional<uint8_t> status;

 private:
  struct Reading {
    size_t max;
    boost::asio::any_io_executor executor;
    std::function<void(PipeRead)> done;
  };

  void answer_read() {
    if (!_reading || (_stdin.empty() && !_closed)) return;
    PipeRead got;
    got.finished = true;
    if (!_stdin.empty()) {
      auto& front = _stdin.front();
      got.bytes = front.substr(0, _reading->max);
      front.erase(0, got.bytes.size());
      if (front.empty()) _stdin.pop_front();
    }
    auto reading = std::move(*_reading);
    _reading.reset();
    boost::asio::post(reading.executor, [done = std::move(reading.done), got = std::move(got)]() mutable { done(std::move(got)); });
  }

  std::deque<std::string> _stdin;
  bool _closed = false;
  std::optional<Reading> _reading;
};

class SshSessionTest : public repo::testing::SimRepositories {
 protected:
  void SetUp() override {
    target.id = directory::RepoId::random();
    target.name = "forge";
    target.format = sha1;
    ASSERT_TRUE(commit(0, {repo::CreateRepo{target.id, {sha1, "refs/heads/main"}}}).done());
    const auto pack = store_pack(0, target.id, r.pack);
    ASSERT_TRUE(pack);
    const auto landed =
        commit(0, {*pack, repo::UpdateRef{target.id, "refs/heads/main", null, r.c3}, repo::UpdateRef{target.id, "refs/tags/v3", null, r.tag}}, true);
    ASSERT_TRUE(landed.done()) << landed.why;

    SessionOptions options;
    options.agent = "ilmarinen/test";
    options.spool = spool;
    options.lookup = deadline;
    options.fetch = std::chrono::milliseconds(60000);
    options.push = std::chrono::milliseconds(60000);
    options.read_bytes = 7;  // small, so requests arrive in pieces
    sessions = std::make_unique<Sessions>(packs.at(0), world.io.get_executor(), blocking.get_executor(), options,
                                          dannan::status::ScopedLogger(dannan::status::null_sink(), "ssh"), time, nullptr);
  }

  struct Run {
    std::shared_ptr<FakePipe> pipe;
    std::shared_ptr<std::optional<Ended>> ended;
  };

  Run start(Service service, int version, bool may_force = false) {
    Run run{std::make_shared<FakePipe>(), std::make_shared<std::optional<Ended>>()};
    Admitted admitted;
    admitted.service = service;
    admitted.target = target;
    admitted.may_force = may_force;
    admitted.version = version;
    sessions->start(repositories.at(0), admitted, run.pipe, [ended = run.ended](Ended got) {
      EXPECT_FALSE(ended->has_value()) << "ended twice";
      *ended = std::move(got);
    });
    return run;
  }

  // Runs the world until `run` ends: its status, or none.
  std::optional<uint8_t> ends(const Run& run) {
    if (!dagda::test::run_paced(world, [&] { return run.ended->has_value(); })) return std::nullopt;
    EXPECT_EQ(run.pipe->status, (*run.ended)->status) << "the status the pipe was told";
    return (*run.ended)->status;
  }

  // Runs the world until `run`'s stdout holds a flush.
  bool advertised(const Run& run) {
    return dagda::test::run_paced(world, [&] { return lines_of(run.pipe->out).size() > 0 && lines_of(run.pipe->out).back() == "<flush>"; });
  }

  std::shared_ptr<const repo::Snapshot> loaded() {
    const auto got = call<repo::SnapshotLoaded>(
        world, [&](auto executor, auto done) { repo::load_snapshot(repositories.at(0), packs.at(0), target.id, true, deadline, executor, done); });
    return got ? got->snapshot : nullptr;
  }

  static std::string ls_refs_request() {
    return pkt("command=ls-refs\n") + pkt("object-format=sha1\n") + protocol::encode_delim() + pkt("peel\n") + pkt("symrefs\n") + protocol::encode_flush();
  }

  // The commands of a push and its pack, report-status and delete-refs asked for.
  static std::string push_body(const std::vector<protocol::RefCommand>& commands, const std::vector<uint8_t>& pack) {
    std::string out;
    for (size_t i = 0; i < commands.size(); ++i) {
      std::string line = commands[i].old_id.hex() + " " + commands[i].new_id.hex() + " " + commands[i].ref;
      if (i == 0) line += std::string(1, '\0') + "report-status delete-refs";
      out += pkt(line + "\n");
    }
    out += protocol::encode_flush();
    out.append(pack.begin(), pack.end());
    return out;
  }

  StoredRepository r;
  directory::Repo target;
  std::unique_ptr<Sessions> sessions;
};

std::set<git::ObjectId> everything(const StoredRepository& r) { return {r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3}; }

TEST_F(SshSessionTest, V2AdvertisesThenAnswersLsRefsAndFetchInTurnOnOneStream) {
  auto run = start(Service::upload_pack, 2);
  run.pipe->give(ls_refs_request());
  run.pipe->give(pkt("command=fetch\n") + protocol::encode_delim() + pkt("want " + r.c3.hex() + "\n") + pkt("ofs-delta\n") + pkt("done\n") +
                 protocol::encode_flush());
  run.pipe->close();
  ASSERT_EQ(ends(run), 0) << run.pipe->err;
  EXPECT_TRUE(run.pipe->err.empty()) << run.pipe->err;

  std::vector<uint8_t> pack;
  const auto lines = lines_of(run.pipe->out, &pack);
  ASSERT_FALSE(lines.empty());
  EXPECT_EQ(lines[0], "version 2");
  const auto advertisement_end = std::find(lines.begin(), lines.end(), "<flush>");
  ASSERT_NE(advertisement_end, lines.end());
  EXPECT_NE(std::find(lines.begin(), advertisement_end, "object-format=sha1"), advertisement_end);
  const std::vector<std::string> rest(advertisement_end + 1, lines.end());
  EXPECT_EQ(rest, (std::vector<std::string>{r.c3.hex() + " HEAD symref-target:refs/heads/main", r.c3.hex() + " refs/heads/main",
                                            r.tag.hex() + " refs/tags/v3 peeled:" + r.c3.hex(), "<flush>", "packfile", "<flush>"}));
  EXPECT_EQ(ids_in(pack), everything(r));
}

TEST_F(SshSessionTest, V2EndsAtALoneFlushWithStdinStillOpen) {
  auto run = start(Service::upload_pack, 2);
  run.pipe->give(ls_refs_request() + protocol::encode_flush());
  ASSERT_EQ(ends(run), 0);
  const auto lines = lines_of(run.pipe->out);
  EXPECT_EQ(std::count(lines.begin(), lines.end(), "<flush>"), 2) << "the advertisement and ls-refs, nothing after";
}

TEST_F(SshSessionTest, V2EndsWhenStdinEndsBeforeARequest) {
  auto run = start(Service::upload_pack, 2);
  ASSERT_TRUE(advertised(run));
  run.pipe->close();
  ASSERT_EQ(ends(run), 0);
  EXPECT_TRUE(run.pipe->err.empty());
}

TEST_F(SshSessionTest, AnUnknownV2CommandIsAnErrPacketAndExit128) {
  auto run = start(Service::upload_pack, 2);
  run.pipe->give(pkt("command=frobnicate\n") + protocol::encode_flush());
  ASSERT_EQ(ends(run), 128);
  const auto lines = lines_of(run.pipe->out);
  ASSERT_FALSE(lines.empty());
  EXPECT_EQ(lines.back(), "ERR unknown command 'frobnicate'");
}

TEST_F(SshSessionTest, V0NegotiatesInRoundsAndSendsThePackOnSideBandOne) {
  auto run = start(Service::upload_pack, 0);
  ASSERT_TRUE(advertised(run));
  const auto advertisement = lines_of(run.pipe->out);
  ASSERT_GE(advertisement.size(), 3u);
  EXPECT_TRUE(advertisement[0].starts_with(r.c3.hex() + " HEAD")) << advertisement[0];
  EXPECT_NE(advertisement[0].find("symref=HEAD:refs/heads/main"), std::string::npos);
  EXPECT_NE(advertisement[0].find("multi_ack_detailed"), std::string::npos);
  EXPECT_EQ(advertisement[0].find("no-done"), std::string::npos) << "no-done is for a stateless exchange only";
  const auto told = run.pipe->out.size();

  run.pipe->give(pkt("want " + r.c3.hex() + " multi_ack_detailed side-band-64k ofs-delta\n") + protocol::encode_flush());
  run.pipe->give(pkt("have " + r.c2.hex() + "\n") + protocol::encode_flush());
  // The first round is acknowledged before the last is sent, as a stateful
  // client waits for it.
  ASSERT_TRUE(dagda::test::run_paced(world, [&] {
    const auto now = lines_of(run.pipe->out.substr(told));
    return std::find(now.begin(), now.end(), "ACK " + r.c2.hex() + " common") != now.end();
  }));
  EXPECT_FALSE(run.ended->has_value());
  run.pipe->give(pkt("done\n"));
  ASSERT_EQ(ends(run), 0) << run.pipe->err;

  std::vector<uint8_t> pack;
  const auto answer = lines_of(run.pipe->out.substr(told), &pack);
  ASSERT_FALSE(answer.empty());
  EXPECT_EQ(answer.back(), "<flush>");
  EXPECT_NE(std::find(answer.begin(), answer.end(), "ACK " + r.c2.hex()), answer.end());
  EXPECT_EQ(ids_in(pack), (std::set<git::ObjectId>{r.blob3, r.t3, r.c3}));
}

TEST_F(SshSessionTest, V1PutsItsVersionFirstAndAnswersADoneAtOnce) {
  auto run = start(Service::upload_pack, 1);
  ASSERT_TRUE(advertised(run));
  const auto advertisement = lines_of(run.pipe->out);
  ASSERT_GE(advertisement.size(), 2u);
  EXPECT_EQ(advertisement[0], "version 1");
  EXPECT_TRUE(advertisement[1].starts_with(r.c3.hex() + " HEAD")) << advertisement[1];
  const auto told = run.pipe->out.size();

  run.pipe->give(pkt("want " + r.c3.hex() + " side-band-64k ofs-delta\n") + protocol::encode_flush() + pkt("done\n"));
  ASSERT_EQ(ends(run), 0) << run.pipe->err;
  std::vector<uint8_t> pack;
  const auto answer = lines_of(run.pipe->out.substr(told), &pack);
  ASSERT_FALSE(answer.empty());
  EXPECT_EQ(answer[0], "NAK");
  EXPECT_EQ(ids_in(pack), everything(r));
}

TEST_F(SshSessionTest, AV0ClientWantingNothingSendsAFlushAndTheSessionEnds) {
  auto run = start(Service::upload_pack, 0);
  ASSERT_TRUE(advertised(run));
  const auto told = run.pipe->out.size();
  run.pipe->give(protocol::encode_flush());
  ASSERT_EQ(ends(run), 0);
  EXPECT_EQ(run.pipe->out.size(), told) << "nothing after the advertisement";
}

TEST_F(SshSessionTest, APushIsReportedOnceItsBodyIsWholeWithStdinStillOpen) {
  auto run = start(Service::receive_pack, 0);
  ASSERT_TRUE(advertised(run));
  const auto advertisement = lines_of(run.pipe->out);
  ASSERT_FALSE(advertisement.empty());
  EXPECT_NE(
      std::find_if(advertisement.begin(), advertisement.end(), [&](const std::string& line) { return line.starts_with(r.c3.hex() + " refs/heads/main"); }),
      advertisement.end());
  EXPECT_NE(advertisement[0].find("report-status"), std::string::npos);
  EXPECT_NE(advertisement[0].find("agent=ilmarinen/test"), std::string::npos);
  const auto told = run.pipe->out.size();

  const auto content = StoredRepository::commit(r.t3, r.c3, 1700000600);
  const auto c4 = git::object_id(sha1, git::ObjectType::commit, bytes_of(content));
  run.pipe->give(push_body({{r.c3, c4, "refs/heads/main"}}, pack_of({{git::ObjectType::commit, content}})));
  ASSERT_EQ(ends(run), 0) << run.pipe->err;
  EXPECT_EQ(lines_of(run.pipe->out.substr(told)), (std::vector<std::string>{"unpack ok", "ok refs/heads/main", "<flush>"}));
  const auto now = loaded();
  ASSERT_TRUE(now);
  EXPECT_EQ(now->resolve("refs/heads/main"), c4);
}

TEST_F(SshSessionTest, ADeleteOnlyPushHasNoPackAndIsReportedAtItsFlush) {
  auto run = start(Service::receive_pack, 0);
  ASSERT_TRUE(advertised(run));
  const auto told = run.pipe->out.size();
  run.pipe->give(push_body({{r.tag, null, "refs/tags/v3"}}, {}));
  ASSERT_EQ(ends(run), 0) << run.pipe->err;
  EXPECT_EQ(lines_of(run.pipe->out.substr(told)), (std::vector<std::string>{"unpack ok", "ok refs/tags/v3", "<flush>"}));
  const auto now = loaded();
  ASSERT_TRUE(now);
  EXPECT_FALSE(now->resolve("refs/tags/v3"));
}

TEST_F(SshSessionTest, APushOfNothingIsALoneFlushAndEndsTheSession) {
  auto run = start(Service::receive_pack, 1);
  ASSERT_TRUE(advertised(run));
  EXPECT_EQ(lines_of(run.pipe->out)[0], "version 1");
  const auto told = run.pipe->out.size();
  run.pipe->give(protocol::encode_flush());
  ASSERT_EQ(ends(run), 0) << run.pipe->err;
  EXPECT_EQ(run.pipe->out.size(), told) << "no report for no commands";
}

}  // namespace
}  // namespace ilmarinen::ssh
