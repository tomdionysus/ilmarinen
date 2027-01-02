//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Smart HTTP (design, sections 6.1, 6.2 and 6.4; gitprotocol-http,
// gitprotocol-v2, gitprotocol-pack) served by Dannan's HTTP server on one of
// three simulated Dagda nodes, the client's requests written by hand over an
// in-memory connection, as git writes them:
//
// - protocol v2: info/refs is the capability advertisement alone, without
//   the "# service" header; ls-refs and fetch are POSTs, fetch's answer a
//   packfile holding everything the wanted commit reaches;
// - protocol v0: info/refs is "# service=git-upload-pack", a flush, and the
//   refs with the capabilities; one stateless round with "done" is a NAK and
//   the pack on side-band 1;
// - a gzipped request body is inflated;
// - a push: receive-pack's advertisement, then the commands and the pack,
//   answered with report-status once the node has committed it, and seen by the
//   next ls-refs;
// - who may: anonymous reads a public repository and is asked for
//   credentials (401, a Basic challenge) for a private one or one that is not
//   there; a signed-in user without access is told 404, one who may read but
//   not push 403, a token of read scope too; a token that does not check is
//   401;
// - smart HTTP only (no service is 403); the wrong content type is 415;
// - until the shard spaces are open, 503 with Retry-After;
// - a fetch asks for the repository's indexes to be built when a build is due,
//   and otherwise asks for nothing;
// - Git LFS (design 6.5; git-lfs's docs/api): a batch names, per object, its
//   upload or download action at the repository's info/lfs/objects, with the
//   batch's Authorization; an upload PUT is stored once its SHA-256 and
//   length are what it was named with (422 otherwise, and nothing held), is
//   then held to a second batch and to verify, and is downloaded whole; LFS
//   is admitted as git is (download read, upload and verify write); an
//   object past the bound is 413, in the batch and at the PUT; the wrong
//   content type is 415, a body that is no batch 422; the locks API is not
//   served;
// - a request's limits are over all of its waits (law 2, discipline 2): sign-in
//   and access together, a batch's look-ups together, a download's reads
//   together;
// - a push whose finish is slower than the server's no-progress limit still
//   gets its answer, kept alive as git's receive-pack keeps it
//   (receive.keepAlive: an empty side-band-1 packet each 5 s), and one that
//   fails after the first of them is told in report-status, nothing written;
// - an LFS object slower to store than that limit is answered; a body that
//   stops is 408;
// - law 1: a request whose work throws (damaged stored state: a multi-pack
//   index whose entry for a thin push's base is not an entry, or names
//   another object; an LFS commit refused) ends alone, answered 500, logged
//   as an error and counted, and the node serves on; a push a client retries,
//   resending a pack the repository holds, is taken as git takes it;
// - a request cut with its work still queued holds the service until that work
//   has run, and a stop can tell (node/last_holder.h).

#include <gtest/gtest.h>

#include <atomic>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http.hpp>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "dannan/encoding/base.h"
#include "dannan/encoding/zlib.h"
#include "dannan/http/server.h"
#include "dannan/identity/crypto.h"
#include "dannan/json/json.h"
#include "dannan/listen/listener.h"
#include "dannan/status/log.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/sim/world.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/auth/token.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/git/delta.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/http/git_service.h"
#include "ilmarinen/node/last_holder.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/repo/maintenance.h"
#include "ilmarinen/repo/maintenance_schedule.h"
#include "ilmarinen/repo/push_command.h"
#include "ilmarinen/repo/shard.h"
#include "ilmarinen/test/fixtures/passing_time.h"
#include "ilmarinen/test/fixtures/recorded_registers.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::http {
namespace {

namespace bhttp = boost::beast::http;
using repo::testing::call;
using repo::testing::StoredRepository;

const auto sha1 = git::ObjectFormat::sha1;
const git::ObjectId null = git::ObjectId::null(sha1);

class FixedWall final : public dannan::contract::WallClock {
 public:
  uint64_t unix_ms() const noexcept override { return 1'800'000'000'000; }
};

// Counts the builds a MaintenanceSchedule logs.
class BuildsLogged final : public dannan::status::LogSink {
 public:
  bool enabled(dannan::status::LogLevel) const noexcept override { return true; }
  void write(dannan::status::LogLevel, std::string_view, std::string_view message) override {
    if (message.find("builds of its indexes") != std::string_view::npos) ++builds;
  }
  std::atomic<int> builds{0};
};

struct Answer {
  unsigned status = 0;
  std::map<std::string, std::string> headers;
  std::string body;
  std::string header(const std::string& name) const {
    const auto it = headers.find(name);
    return it == headers.end() ? std::string() : it->second;
  }
};

// The packets of `bytes`: data as text, "<flush>" and "<delim>"; after a
// "packfile" line (v2) or from `pack_from` on (v0), side-band 1's bytes go to
// `pack` instead.
std::vector<std::string> lines_of(const std::string& bytes, std::vector<uint8_t>* pack = nullptr, size_t pack_from = SIZE_MAX) {
  std::vector<std::string> out;
  protocol::PktLineReader reader;
  reader.feed(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
  bool in_pack = false;
  while (auto packet = reader.next()) {
    if (packet->kind == protocol::PacketKind::flush) {
      out.push_back("<flush>");
    } else if (packet->kind == protocol::PacketKind::delim) {
      out.push_back("<delim>");
    } else if (in_pack || out.size() >= pack_from) {
      if (packet->payload[0] == 1 && pack) pack->insert(pack->end(), packet->payload.begin() + 1, packet->payload.end());
      if (packet->payload[0] == 3) out.push_back("<error> " + std::string(packet->text().substr(1)));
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

std::string pkt(const std::string& line) { return protocol::encode_data(line); }

// The times a test moves itself, and the contexts it turns. The fixture's first
// base, so they outlive the stores' drain, where a timer a connection armed by
// one may still fire, and a strand on the other still end.
struct OwnTimes {
  std::optional<ilmarinen::testing::PassingTime> passing;
  std::optional<ilmarinen::testing::RecordedRegisters> recorder;
  dannan::test::SteppedTime stepped;
  boost::asio::io_context by_hand;
  // What a schedule's work runs on when only its test turns it.
  boost::asio::io_context asked;
  // Told when a service's last holder has let it go.
  node::LastHolder services{stepped};
};

class HttpGitServiceTest : protected OwnTimes, public repo::testing::SimRepositories {
 protected:
  HttpGitServiceTest() { names = directory_on(time); }

  // The directory of node 0, its calls' limits by `clock`. A node opens the
  // directory's space once, so each after the first reads through that one.
  std::shared_ptr<const directory::Directory> directory_on(const dannan::contract::TimeSource& clock) {
    if (names) return std::make_shared<const directory::Directory>(registers(0), clock, names->space());
    auto opened = call<std::pair<std::shared_ptr<const directory::Directory>, std::string>>(world, [&](auto executor, auto done) {
      directory::Directory::open(registers(0), clock, deadline, executor,
                                 [done](std::shared_ptr<const directory::Directory> got, std::string why) { done({std::move(got), std::move(why)}); });
    });
    if (!opened || !opened->first) {
      ADD_FAILURE() << "the directory did not open: " << (opened ? opened->second : "never answered");
      return nullptr;
    }
    return opened->first;
  }

  void SetUp() override {
    ASSERT_TRUE(names);
    alice = make_user("alice");
    bob = make_user("bob");
    carol = make_user("carol");
    alice_token = token_for(alice, {"repo:write"});
    alice_read_token = token_for(alice, {"repo:read"});
    bob_token = token_for(bob, {"repo:write"});
    carol_token = token_for(carol, {"repo:write"});
    open_repo = make_repo("public", directory::Visibility::public_);
    closed_repo = make_repo("secret", directory::Visibility::private_);
    ASSERT_TRUE(write(
        [&](auto executor, auto done) { names->set_access(closed_repo, bob.id, directory::Access{directory::AccessLevel::read}, deadline, executor, done); }));
  }

  void TearDown() override {
    if (server) {
      bool stopped = false;
      server->stop([&] { stopped = true; });
      const auto ended = [&] {
        turn();
        return stopped;
      };
      dagda::test::run_paced(world, ended, std::chrono::seconds(10));
    }
    if (listener) listener->stop();
    server.reset();
    listener.reset();
    // As the daemon stops: what serves is gone before what it stands on.
    git.reset();
    maintenance.reset();
    EXPECT_TRUE(services_gone()) << "a request still holds the service";
  }

  // Whether the service has gone, all that was asked of either context run.
  bool services_gone() {
    return dagda::test::run_paced(world, [&] {
      turn();
      asked.restart();
      asked.poll();
      return services.wait(std::chrono::milliseconds(0), asked.get_executor()).empty();
    });
  }

  template <class Start>
  bool write(Start&& start) {
    const auto written = call<directory::Written>(world, start);
    if (!written || !written->done()) ADD_FAILURE() << "a directory write: " << (written ? written->why + written->conflict : "never answered");
    return written && written->done();
  }

  directory::User make_user(const std::string& name) {
    directory::User user;
    user.id = directory::UserId::random();
    user.name = name;
    user.full_name = name;
    user.email = name + "@example.org";
    write([&](auto executor, auto done) { names->create_user(user, deadline, executor, done); });
    return user;
  }

  // The token's Authorization field.
  std::string token_for(const directory::User& user, std::vector<std::string> scopes) {
    auto made = auth::make_token(user.id, "test", std::move(scopes), std::nullopt, 0);
    write([&](auto executor, auto done) { names->add_token(made.record, deadline, executor, done); });
    const auto text = made.text.reveal();
    std::string credentials = user.name + ":" + std::string(reinterpret_cast<const char*>(text.data()), text.size());
    return "Basic " + dannan::encoding::base64(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(credentials.data()), credentials.size()));
  }

  // alice's repository `name`, in the directory and in its shard: the stored
  // repository's pack, main at c3 and the tag v3. With `damage`, also a
  // multi-pack index over the pack, its entries as `damage` leaves them.
  repo::RepoId make_repo(const std::string& name, directory::Visibility visibility, std::function<void(std::vector<git::IndexEntry>&)> damage = {}) {
    directory::Repo record;
    record.id = directory::RepoId::random();
    record.owner = directory::Owner::of(alice.id);
    record.name = name;
    record.visibility = visibility;
    write([&](auto executor, auto done) { names->create_repo(record, deadline, executor, done); });
    EXPECT_TRUE(commit(0, {repo::CreateRepo{record.id, {sha1, "refs/heads/main"}}}).done());
    const auto pack = store_pack(0, record.id, r.pack);
    EXPECT_TRUE(pack);
    if (!pack) return record.id;
    std::vector<repo::Operation> operations{*pack, repo::UpdateRef{record.id, "refs/heads/main", null, r.c3},
                                            repo::UpdateRef{record.id, "refs/tags/v3", null, r.tag}};
    if (damage) {
      git::PackScanner scanner(sha1, {});
      std::vector<git::PackEntry> scanned;
      scanner.feed(r.pack, scanned);
      scanner.finish();
      std::vector<git::IndexEntry> entries;
      for (const auto& object : git::resolve_deltas(sha1, scanned, git::memory_reader(r.pack, sha1, 1 << 20), {}, {}).objects)
        entries.push_back({object.id, object.type, object.size, 0, object.offset});
      damage(entries);
      const std::vector<git::PackName> named{repo::name_of(pack->pack)};
      const auto bytes = git::encode_multi_pack_index(sha1, named, std::move(entries));
      const auto written = call<repo::IndexWritten>(world, [&](auto executor, auto done) { packs.at(0)->write_index(bytes, deadline, executor, done); });
      EXPECT_TRUE(written && written->finished);
      if (written) operations.push_back(repo::SetMultiPackIndex{record.id, written->id});
    }
    const auto pushed = commit(0, std::move(operations), true);
    EXPECT_TRUE(pushed.done()) << pushed.why;
    return record.id;
  }

  // What the service is made of, where a test says otherwise.
  struct Parts {
    std::shared_ptr<const directory::Directory> directory;
    const dannan::contract::TimeSource* time = nullptr;
    boost::asio::any_io_executor blocking;
    std::function<void(GitServiceOptions&)> change;
  };

  // The service on node 0, its shard spaces open unless told, beside any
  // routes `more` adds.
  void serve(bool open = true, std::function<void(dannan::http::Router&)> more = {}) {
    serve_of({names, &time, blocking.get_executor(), {}}, open, std::move(more));
  }

  void serve_of(Parts parts, bool open = true, std::function<void(dannan::http::Router&)> more = {}) {
    GitServiceOptions options;
    options.agent = "ilmarinen/test";
    options.spool = spool;
    options.lookup = deadline;
    options.fetch = std::chrono::milliseconds(60000);
    options.push = std::chrono::milliseconds(60000);
    options.settings = [this] { return cluster; };
    options.held = services.hold("git");
    if (parts.change) parts.change(options);
    git = GitService::make(parts.directory, packs.at(0), world.io.get_executor(), parts.blocking, options, dannan::status::ScopedLogger(log_sink, "http"),
                           faults, damaged, files, entropy, &wall);
    if (open) git->serve_repositories(repositories.at(0), maintenance);
    dannan::http::Router router;
    git->route(router);
    if (more) more(router);
    dannan::http::ServerOptions server_options;
    server_options.time = parts.time;
    server = std::make_unique<dannan::http::Server>(world.io.get_executor(), std::move(server_options), std::move(router));
    dannan::listen::ListenerConfig config;
    config.name = "https";
    config.host = "127.0.0.1";
    listener = std::make_unique<dannan::listen::StreamListener>(world.io, config, parts.time);
    server->serve(*listener);
  }

  // A thin push of c4 onto `repo`'s main: c4's tree t4 is t3 and one entry
  // more, sent as a ref-delta on t3, which the repository's stored packs give.
  Answer thin_push(const std::string& repo) {
    const auto t3_content =
        StoredRepository::entry("100644", "a", r.blob1) + StoredRepository::entry("100644", "b", r.blob2) + StoredRepository::entry("100644", "c", r.blob3);
    const auto t4_content = t3_content + StoredRepository::entry("100644", "d", r.blob1);
    const auto as_bytes = [](const std::string& text) { return std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()); };
    const auto t4 = git::object_id(sha1, git::ObjectType::tree, as_bytes(t4_content));
    const auto c4_content = StoredRepository::commit(t4, r.c3, 1700000600);
    const auto c4 = git::object_id(sha1, git::ObjectType::commit, as_bytes(c4_content));
    const auto delta = git::create_delta(as_bytes(t3_content), as_bytes(t4_content), 1 << 20);
    if (!delta) {
      ADD_FAILURE() << "no delta from t3 to t4";
      return {};
    }
    std::string pack;
    git::PackWriter writer(sha1, 2, [&](std::span<const uint8_t> bytes) { pack.append(reinterpret_cast<const char*>(bytes.data()), bytes.size()); });
    writer.add_object(git::ObjectType::commit, as_bytes(c4_content));
    writer.add_ref_delta(r.t3, *delta);
    writer.finish();
    return post(repo + ".git", "git-receive-pack",
                pkt(r.c3.hex() + " " + c4.hex() + " refs/heads/main" + std::string(1, '\0') + "report-status") + protocol::encode_flush() + pack,
                {{"Authorization", alice_token}});
  }

  // What damage leaves: the one request answered 500, one error logged and
  // counted as damage, not as a fault, naming the repository (and the pack
  // and offset, when `located`), the repository's refs as they were, and the
  // node serving on.
  void expect_one_damage(const Answer& answered, const std::string& repo, const repo::RepoId& id, bool located) {
    EXPECT_EQ(answered.status, 500u) << answered.body;
    EXPECT_EQ(damaged.load(), 1u);
    EXPECT_EQ(faults.load(), 0u);
    EXPECT_EQ(log_sink->count(dannan::status::LogLevel::error, "found damaged stored state"), 1u) << log_sink->text();
    EXPECT_EQ(log_sink->count(dannan::status::LogLevel::error, "ended on a fault"), 0u) << log_sink->text();
    const auto text = log_sink->text();
    EXPECT_NE(text.find("(repository " + dannan::encoding::hex(id.bytes) + ")"), std::string::npos) << text;
    if (located) {
      EXPECT_NE(text.find("(pack "), std::string::npos) << text;
      EXPECT_NE(text.find(", offset "), std::string::npos) << text;
    }
    const auto after = ls_refs(repo);
    ASSERT_GE(after.size(), 2u);
    EXPECT_EQ(after[1], r.c3.hex() + " refs/heads/main");
    EXPECT_EQ(ls_refs("public").size(), 4u);
  }

  // The service with every step of a directory's call, and of a request,
  // taking `each`.
  void serve_passing(std::chrono::milliseconds each, std::function<void(GitServiceOptions&)> change) {
    passing.emplace(each);
    const auto passing_names = directory_on(*passing);
    ASSERT_TRUE(passing_names);
    serve_of({passing_names, &time, blocking.get_executor(), std::move(change)});
  }

  // The service, each round of whose directory's calls is recorded and takes `each`.
  void serve_recorded(std::chrono::milliseconds each, std::function<void(GitServiceOptions&)> change) {
    recorder.emplace(registers(0), each);
    serve_of({std::make_shared<const directory::Directory>(*recorder, recorder->time(), names->space()), &time, blocking.get_executor(), std::move(change)});
  }

  // alice's sign-in and her access to secret, asked for within `lookup`, each
  // round taking `each`: `rounds` are made, each call in them ending where the request does.
  Answer signed_in_to_secret(std::chrono::milliseconds lookup, std::chrono::milliseconds each, const std::vector<std::set<std::string>>& rounds) {
    serve_recorded(each, [lookup](GitServiceOptions& options) { options.lookup = lookup; });
    const auto ends = recorder->time().now() + lookup;
    auto answer = info_refs("secret", "git-receive-pack", {{"Authorization", alice_token}});
    EXPECT_EQ(recorder->rounds(), rounds);
    for (const auto& step : recorder->steps()) EXPECT_EQ(step.ends(), ends) << step.what << " was given " << step.given.count() << " ms";
    return answer;
  }

  // The service and its server on a time that stands until the test moves it,
  // the service's blocking jobs run only when the test turns them.
  void serve_by_hand(std::function<void(GitServiceOptions&)> change = {}) {
    const auto stepped_names = directory_on(stepped);
    ASSERT_TRUE(stepped_names);
    serve_of({stepped_names, &stepped, by_hand.get_executor(), std::move(change)});
  }

  // Runs the blocking jobs that wait; how many.
  size_t turn() {
    by_hand.restart();
    return by_hand.poll();
  }

  // Runs one blocking job, once there is one.
  bool turn_one() {
    return dagda::test::run_paced(world, [&] {
      by_hand.restart();
      return by_hand.poll_one() == 1;
    });
  }

  // Everything the service and its server can do without a blocking job.
  void settle() {
    world.io.restart();
    while (world.io.poll_one() > 0) {
    }
  }

  // The stepped time moved on by `by`, a second at a time, all it lets happen
  // done after each.
  void pass(std::chrono::seconds by) {
    for (auto passed = std::chrono::seconds(0); passed < by; ++passed) {
      stepped.advance(std::chrono::seconds(1));
      settle();
    }
  }

  // A client's connection, kept alive between its requests as git's is.
  struct Connection {
    std::shared_ptr<dannan::listen::Carrier> client;
    std::shared_ptr<boost::beast::flat_buffer> buffer = std::make_shared<boost::beast::flat_buffer>();
  };
  Connection connect() { return {std::shared_ptr<dannan::listen::Carrier>(listener->inject(world.io.get_executor()).client)}; }

  // One exchange over a connection of its own.
  Answer exchange(bhttp::verb method, const std::string& target, std::vector<std::pair<std::string, std::string>> fields = {}, std::string body = {}) {
    auto connection = connect();
    return exchange_on(connection, method, target, std::move(fields), std::move(body));
  }

  // The next exchange on `connection`.
  Answer exchange_on(Connection& connection, bhttp::verb method, const std::string& target, std::vector<std::pair<std::string, std::string>> fields = {},
                     std::string body = {}) {
    const auto sent = send_on(connection, method, target, std::move(fields), std::move(body));
    if (!answered(sent)) {
      ADD_FAILURE() << method << " " << target << " never answered";
      return {};
    }
    if (!sent->done->empty()) ADD_FAILURE() << method << " " << target << ": " << *sent->done;
    return sent->answer();
  }

  // A request under way, and as much of its answer as has come.
  struct Sent {
    bhttp::request<bhttp::string_body> request;
    bhttp::response_parser<bhttp::string_body> parser;
    // Once it is over: empty, or why it was cut.
    std::optional<std::string> done;

    Answer answer() const {
      Answer out;
      const auto& response = parser.get();
      out.status = response.result_int();
      for (const auto& field : response) out.headers[std::string(field.name_string())] = std::string(field.value());
      out.body = response.body();
      return out;
    }
  };

  std::shared_ptr<Sent> send_on(Connection& connection, bhttp::verb method, const std::string& target,
                                std::vector<std::pair<std::string, std::string>> fields = {}, std::string body = {}) {
    auto sent = std::make_shared<Sent>();
    sent->request = bhttp::request<bhttp::string_body>(method, target, 11);
    sent->request.set(bhttp::field::host, "git.example.org");
    for (const auto& [name, value] : fields) sent->request.set(name, value);
    sent->request.body() = std::move(body);
    sent->request.prepare_payload();
    bhttp::async_write(*connection.client, sent->request, [this, connection, sent](boost::system::error_code error, size_t) mutable {
      if (error) {
        sent->done = "write: " + error.message();
        return;
      }
      receive(connection, sent);
    });
    return sent;
  }

  void receive(Connection connection, std::shared_ptr<Sent> sent) {
    sent->parser.body_limit(std::uint64_t{1} << 26);
    auto& client = *connection.client;
    auto& buffer = *connection.buffer;
    bhttp::async_read(client, buffer, sent->parser,
                      [connection, sent](boost::system::error_code failed, size_t) { sent->done = failed ? "read: " + failed.message() : std::string(); });
  }

  // Whether `sent` is over, the blocking jobs of a service by hand run as they come.
  bool answered(const std::shared_ptr<Sent>& sent) {
    return dagda::test::run_paced(world, [&] {
      turn();
      return sent->done.has_value();
    });
  }

  Answer info_refs(const std::string& repo, const std::string& service, std::vector<std::pair<std::string, std::string>> fields = {}) {
    return exchange(bhttp::verb::get, "/alice/" + repo + "/info/refs?service=" + service, std::move(fields));
  }

  Answer post(const std::string& repo, const std::string& service, std::string body, std::vector<std::pair<std::string, std::string>> fields = {}) {
    fields.emplace_back("Content-Type", "application/x-" + service + "-request");
    return exchange(bhttp::verb::post, "/alice/" + repo + "/" + service, std::move(fields), std::move(body));
  }

  static std::string ls_refs_request() {
    return pkt("command=ls-refs\n") + pkt("object-format=sha1\n") + protocol::encode_delim() + pkt("peel\n") + pkt("symrefs\n") + protocol::encode_flush();
  }

  // ls-refs over v2 on `repo`: its lines.
  std::vector<std::string> ls_refs(const std::string& repo, std::vector<std::pair<std::string, std::string>> fields = {}) {
    fields.emplace_back("Git-Protocol", "version=2");
    const auto answer = post(repo, "git-upload-pack", ls_refs_request(), std::move(fields));
    EXPECT_EQ(answer.status, 200u) << answer.body;
    return lines_of(answer.body);
  }

  StoredRepository r;
  FixedWall wall;
  std::shared_ptr<const directory::Directory> names;
  directory::User alice, bob, carol;
  std::string alice_token, alice_read_token, bob_token, carol_token;
  repo::RepoId open_repo, closed_repo;
  // The cluster's settings as the service reads them, replaced whole as a change lands.
  std::shared_ptr<const directory::ClusterValues> cluster = std::make_shared<const directory::ClusterValues>();
  // Declared before the service, which writes to both.
  std::shared_ptr<dannan::test::RecordingSink> log_sink = std::make_shared<dannan::test::RecordingSink>();
  std::atomic<uint64_t> faults{0};
  std::atomic<uint64_t> damaged{0};
  // Told of pushes and fetches when a test makes one before serve().
  std::shared_ptr<repo::MaintenanceSchedule> maintenance;
  std::shared_ptr<GitService> git;
  std::unique_ptr<dannan::listen::StreamListener> listener;
  std::unique_ptr<dannan::http::Server> server;
};

const std::pair<std::string, std::string> v2{"Git-Protocol", "version=2"};

TEST(HttpGitProtocol, TheVersionIsTheGitProtocolFieldsAndTheRepositoryNameDropsDotGit) {
  EXPECT_EQ(requested_version(""), 0);
  EXPECT_EQ(requested_version("version=2"), 2);
  EXPECT_EQ(requested_version("object-format=sha1:version=1"), 1);
  EXPECT_EQ(requested_version("version=3"), 0);
  EXPECT_EQ(repo_name_of("forge.git"), "forge");
  EXPECT_EQ(repo_name_of("forge"), "forge");
}

TEST_F(HttpGitServiceTest, V2InfoRefsIsTheCapabilityAdvertisementAlone) {
  serve();
  const auto answer = info_refs("public.git", "git-upload-pack", {v2});
  ASSERT_EQ(answer.status, 200u) << answer.body;
  EXPECT_EQ(answer.header("Content-Type"), "application/x-git-upload-pack-advertisement");
  EXPECT_NE(answer.header("Cache-Control").find("no-cache"), std::string::npos);
  const auto lines = lines_of(answer.body);
  ASSERT_FALSE(lines.empty());
  EXPECT_EQ(lines[0], "version 2");
  EXPECT_NE(std::find(lines.begin(), lines.end(), "object-format=sha1"), lines.end());
  EXPECT_EQ(lines.back(), "<flush>");
}

TEST_F(HttpGitServiceTest, V2LsRefsAndFetchCloneAPublicRepositoryAnonymously) {
  serve();
  EXPECT_EQ(ls_refs("public.git"), (std::vector<std::string>{r.c3.hex() + " HEAD symref-target:refs/heads/main", r.c3.hex() + " refs/heads/main",
                                                             r.tag.hex() + " refs/tags/v3 peeled:" + r.c3.hex(), "<flush>"}));
  const auto fetched =
      post("public", "git-upload-pack",
           pkt("command=fetch\n") + protocol::encode_delim() + pkt("want " + r.c3.hex() + "\n") + pkt("ofs-delta\n") + pkt("done\n") + protocol::encode_flush(),
           {v2});
  ASSERT_EQ(fetched.status, 200u) << fetched.body;
  EXPECT_EQ(fetched.header("Content-Type"), "application/x-git-upload-pack-result");
  std::vector<uint8_t> pack;
  const auto lines = lines_of(fetched.body, &pack);
  ASSERT_FALSE(lines.empty());
  EXPECT_EQ(lines[0], "packfile");
  EXPECT_EQ(lines.back(), "<flush>");
  EXPECT_EQ(ids_in(pack), (std::set<git::ObjectId>{r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3}));
}

// The answer's backpressure (http/outbox.h): with room for one byte, a store
// read asked while bytes wait is held until the client has taken them, and
// the clone still arrives whole. A fetch's spans never cross a piece of the
// stored pack (repo/fetch_pack.h), so a pack cut into pieces of 64 bytes and
// at least three pieces long takes at least three reads. The case rests on no
// socket buffer size: the outbox holds once any byte waits.
TEST_F(HttpGitServiceTest, AFetchWhoseReadsAreHeldForTheClientArrivesWhole) {
  constexpr uint64_t piece = 64;
  ASSERT_GE(r.pack.size(), 3 * piece) << "the pack no longer takes three reads";
  recut(piece);
  make_repo("cut", directory::Visibility::public_);
  serve_of({names, &time, blocking.get_executor(), [](GitServiceOptions& options) { options.outbox_bytes = 1; }});
  const auto fetched =
      post("cut", "git-upload-pack",
           pkt("command=fetch\n") + protocol::encode_delim() + pkt("want " + r.c3.hex() + "\n") + pkt("ofs-delta\n") + pkt("done\n") + protocol::encode_flush(),
           {v2});
  ASSERT_EQ(fetched.status, 200u) << fetched.body;
  std::vector<uint8_t> pack;
  const auto lines = lines_of(fetched.body, &pack);
  ASSERT_FALSE(lines.empty());
  EXPECT_EQ(lines[0], "packfile");
  EXPECT_EQ(lines.back(), "<flush>");
  EXPECT_EQ(ids_in(pack), (std::set<git::ObjectId>{r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3}));
}

// Maintenance runs on an io context only this test turns, so what a fetch
// asked for is there to be counted when the fetch has its answer.
TEST_F(HttpGitServiceTest, AFetchAsksForABuildOfTheIndexesOnlyOnceOneIsDue) {
  const auto logged = std::make_shared<BuildsLogged>();
  directory::ClusterValues rule;
  rule.max_unnamed_packs = 2;
  rule.growth_divisor = 0;
  cluster = std::make_shared<const directory::ClusterValues>(rule);
  repo::MaintenanceOptions options;
  options.settings = [this] { return cluster; };
  const auto runs = repo::Maintenance::make(
      stores.api(0), [this] { return members(0); }, packs.at(0), files, asked.get_executor(),
      dannan::status::ScopedLogger(dannan::status::null_sink(), "maint"), options);
  const auto running = std::make_shared<int>(0);
  // Never started, so nothing is walked: only what a fetch asks for is run.
  maintenance = std::make_shared<repo::MaintenanceSchedule>(
      [this, runs, running](const repo::RepoId& repo, boost::asio::any_io_executor executor, std::function<void(repo::Maintained)> done) {
        ++*running;
        runs->maintain(repositories.at(0), repo, std::move(executor), [running, done = std::move(done)](repo::Maintained got) {
          --*running;
          done(std::move(got));
        });
      },
      [this, runs](const repo::RepoId& repo, boost::asio::any_io_executor executor, std::function<void(repo::MaintenanceOwed)> done) {
        runs->owed(repositories.at(0), repo, std::move(executor), std::move(done));
      },
      [](std::optional<repo::RepoId>, boost::asio::any_io_executor executor, std::function<void(repo::RepoPage)> done) {
        boost::asio::post(executor, [done = std::move(done)] { done(repo::RepoPage{true, {}, true, std::nullopt, {}}); });
      },
      [](std::chrono::milliseconds, std::function<void()>) {}, repo::RepoId{}, asked.get_executor(), dannan::status::ScopedLogger(logged, "maint"));
  serve();
  const auto turn = [&] {
    asked.restart();
    return asked.poll();
  };
  // However the test ends, a build under way ends before the context it runs on.
  struct AtEnd {
    std::function<void()> run;
    ~AtEnd() { run(); }
  } const drained{[&] {
    maintenance->stop();
    EXPECT_TRUE(dagda::test::run_paced(world, [&] {
      turn();
      return *running == 0;
    })) << "maintenance never ended";
  }};
  const auto fetch = [&](const git::ObjectId& want) {
    const auto got =
        post("public", "git-upload-pack",
             pkt("command=fetch\n") + protocol::encode_delim() + pkt("want " + want.hex() + "\n") + pkt("done\n") + protocol::encode_flush(), {v2});
    EXPECT_EQ(got.status, 200u) << got.body;
  };
  const auto built = [&](int builds) {
    return dagda::test::run_paced(world, [&] {
      turn();
      return logged->builds == builds;
    });
  };
  auto tip = r.c3;
  const auto push_one = [&](int64_t when) {
    const auto content = StoredRepository::commit(r.t3, tip, when);
    const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(content.data()), content.size());
    std::vector<uint8_t> pack;
    git::PackWriter writer(sha1, 1, [&](std::span<const uint8_t> b) { pack.insert(pack.end(), b.begin(), b.end()); });
    writer.add_object(git::ObjectType::commit, bytes);
    writer.finish();
    const auto now = git::object_id(sha1, git::ObjectType::commit, bytes);
    const auto added = store_pack(0, open_repo, pack);
    ASSERT_TRUE(added);
    ASSERT_TRUE(commit(0, {*added, repo::UpdateRef{open_repo, "refs/heads/main", tip, now}}, true).done());
    tip = now;
  };

  // No indexes yet: one build.
  fetch(tip);
  ASSERT_TRUE(built(1));

  // One pack and then two the indexes leave out: within the rule.
  for (const int64_t when : {1700000600, 1700000700}) {
    push_one(when);
    fetch(tip);
    EXPECT_EQ(turn(), 0u) << "a fetch asked for a build that is not due";
  }

  // The third is past it: one build, and the next fetch asks for none.
  push_one(1700000800);
  fetch(tip);
  ASSERT_TRUE(built(2));
  fetch(tip);
  EXPECT_EQ(turn(), 0u);
  EXPECT_EQ(logged->builds, 2);
}

// git keeps its connection alive through a clone: info/refs, ls-refs and
// fetch, one after another on it, each answered by its own handler.
TEST_F(HttpGitServiceTest, AClonesRequestsOnOneConnectionAreEachAnsweredInTurn) {
  serve();
  for (int round = 0; round < 10; ++round) {
    auto connection = connect();
    const auto advertised = exchange_on(connection, bhttp::verb::get, "/alice/public.git/info/refs?service=git-upload-pack", {v2});
    ASSERT_EQ(advertised.status, 200u) << "round " << round << ": " << advertised.body;
    const auto listed = exchange_on(connection, bhttp::verb::post, "/alice/public.git/git-upload-pack",
                                    {v2, {"Content-Type", "application/x-git-upload-pack-request"}}, ls_refs_request());
    ASSERT_EQ(listed.status, 200u) << "round " << round << ": " << listed.body;
    EXPECT_EQ(lines_of(listed.body).size(), 4u);
    const auto fetched =
        exchange_on(connection, bhttp::verb::post, "/alice/public.git/git-upload-pack", {v2, {"Content-Type", "application/x-git-upload-pack-request"}},
                    pkt("command=fetch\n") + protocol::encode_delim() + pkt("want " + r.c3.hex() + "\n") + pkt("done\n") + protocol::encode_flush());
    ASSERT_EQ(fetched.status, 200u) << "round " << round << ": " << fetched.body;
  }
}

// What the clone rests on, alone: an exchange answered and then held (a
// completion that captured it, released later, as a cancelled deadline's
// handler releases its call) must not answer the next request on its
// connection when it is released. The 500 a clone met through a node two
// minutes after its start (ls-refs, after info/refs on the same connection).
TEST_F(HttpGitServiceTest, AnExchangeReleasedAfterItsAnswerLeavesTheNextRequestToItsOwnHandler) {
  std::shared_ptr<dannan::http::Exchange> held;
  serve(true, [&](dannan::http::Router& router) {
    router.add(bhttp::verb::get, "/held", [&](std::shared_ptr<dannan::http::Exchange> exchange) {
      dannan::http::Response answered;
      answered.status = dannan::http::Status::ok;
      exchange->respond(std::move(answered));
      held = std::move(exchange);
    });
    router.add(bhttp::verb::get, "/next", [&](std::shared_ptr<dannan::http::Exchange> exchange) {
      held.reset();
      boost::asio::post(world.io, [exchange] {
        dannan::http::Response accepted;
        accepted.status = dannan::http::Status::accepted;
        exchange->respond(std::move(accepted));
      });
    });
  });
  auto connection = connect();
  ASSERT_EQ(exchange_on(connection, bhttp::verb::get, "/held").status, 200u);
  ASSERT_TRUE(held);
  EXPECT_EQ(exchange_on(connection, bhttp::verb::get, "/next").status, 202u);
}

TEST_F(HttpGitServiceTest, V0AdvertisesTheRefsAndAnswersOneStatelessRound) {
  serve();
  const auto advertised = info_refs("public", "git-upload-pack");
  ASSERT_EQ(advertised.status, 200u) << advertised.body;
  const auto lines = lines_of(advertised.body);
  ASSERT_GE(lines.size(), 4u);
  EXPECT_EQ(lines[0], "# service=git-upload-pack");
  EXPECT_EQ(lines[1], "<flush>");
  EXPECT_EQ(lines[2].substr(0, r.c3.hex().size() + 5), r.c3.hex() + " HEAD");
  EXPECT_NE(lines[2].find("symref=HEAD:refs/heads/main"), std::string::npos);
  EXPECT_EQ(lines.back(), "<flush>");

  const auto fetched = post("public", "git-upload-pack", pkt("want " + r.c3.hex() + " side-band-64k ofs-delta\n") + protocol::encode_flush() + pkt("done\n"));
  ASSERT_EQ(fetched.status, 200u) << fetched.body;
  std::vector<uint8_t> pack;
  const auto answer = lines_of(fetched.body, &pack, 1);
  ASSERT_FALSE(answer.empty());
  EXPECT_EQ(answer[0], "NAK");
  EXPECT_EQ(ids_in(pack), (std::set<git::ObjectId>{r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3}));
}

TEST_F(HttpGitServiceTest, AGzippedRequestIsInflated) {
  serve();
  const auto request = ls_refs_request();
  const auto zipped =
      dannan::encoding::deflate(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(request.data()), request.size()), 6, dannan::encoding::Framing::gzip);
  const auto answer = post("public", "git-upload-pack", std::string(zipped.begin(), zipped.end()), {v2, {"Content-Encoding", "gzip"}});
  ASSERT_EQ(answer.status, 200u) << answer.body;
  EXPECT_EQ(lines_of(answer.body).size(), 4u);
  // A body that is not gzip, sent as gzip, is refused.
  EXPECT_EQ(post("public", "git-upload-pack", request, {v2, {"Content-Encoding", "gzip"}}).status, 400u);
  EXPECT_EQ(post("public", "git-upload-pack", request, {v2, {"Content-Encoding", "br"}}).status, 415u);
}

TEST_F(HttpGitServiceTest, APrivateRepositoryIsReadOnlyByThoseGivenIt) {
  serve();
  const auto anonymous = info_refs("secret.git", "git-upload-pack", {v2});
  EXPECT_EQ(anonymous.status, 401u);
  EXPECT_EQ(anonymous.header("WWW-Authenticate"), "Basic realm=\"Ilmarinen\"");
  // Not there looks the same to anonymous.
  EXPECT_EQ(info_refs("nothing.git", "git-upload-pack", {v2}).status, 401u);
  EXPECT_EQ(info_refs("secret.git", "git-upload-pack", {v2, {"Authorization", carol_token}}).status, 404u);
  EXPECT_EQ(info_refs("nothing.git", "git-upload-pack", {v2, {"Authorization", carol_token}}).status, 404u);
  EXPECT_EQ(info_refs("secret.git", "git-upload-pack", {v2, {"Authorization", bob_token}}).status, 200u);
  EXPECT_EQ(ls_refs("secret.git", {{"Authorization", alice_token}}).size(), 4u);
}

TEST_F(HttpGitServiceTest, ATokenThatDoesNotCheckIsAskedForCredentials) {
  serve();
  const auto garbage = info_refs("public", "git-upload-pack", {v2, {"Authorization", "Basic Z2FyYmFnZTpnYXJiYWdl"}});
  EXPECT_EQ(garbage.status, 401u);
  EXPECT_EQ(garbage.header("WWW-Authenticate"), "Basic realm=\"Ilmarinen\"");
  // Another token's id with this secret.
  const auto forged = auth::make_token(alice.id, "never stored", {"repo:write"}, std::nullopt, 0);
  const auto text = forged.text.reveal();
  const std::string credentials = "alice:" + std::string(reinterpret_cast<const char*>(text.data()), text.size());
  const auto field = "Basic " + dannan::encoding::base64(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(credentials.data()), credentials.size()));
  EXPECT_EQ(info_refs("public", "git-upload-pack", {v2, {"Authorization", field}}).status, 401u);
}

TEST_F(HttpGitServiceTest, APushIsReportedOnceHeldAndFetchedAfter) {
  serve();
  const auto advertised = info_refs("public.git", "git-receive-pack", {{"Authorization", alice_token}});
  ASSERT_EQ(advertised.status, 200u) << advertised.body;
  EXPECT_EQ(advertised.header("Content-Type"), "application/x-git-receive-pack-advertisement");
  const auto lines = lines_of(advertised.body);
  ASSERT_GE(lines.size(), 4u);
  EXPECT_EQ(lines[0], "# service=git-receive-pack");
  EXPECT_EQ(lines[2].substr(0, r.c3.hex().size() + 16), r.c3.hex() + " refs/heads/main");
  EXPECT_NE(lines[2].find("report-status"), std::string::npos);

  // c4 on c3, with c3's tree: the pack holds only the commit.
  const auto c4_content = StoredRepository::commit(r.t3, r.c3, 1700000600);
  const auto c4 =
      git::object_id(sha1, git::ObjectType::commit, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(c4_content.data()), c4_content.size()));
  std::string pack;
  git::PackWriter writer(sha1, 1, [&](std::span<const uint8_t> bytes) { pack.append(reinterpret_cast<const char*>(bytes.data()), bytes.size()); });
  writer.add_object(git::ObjectType::commit, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(c4_content.data()), c4_content.size()));
  writer.finish();
  const auto pushed = post("public.git", "git-receive-pack",
                           pkt(r.c3.hex() + " " + c4.hex() + " refs/heads/main" + std::string(1, '\0') + "report-status") + protocol::encode_flush() + pack,
                           {{"Authorization", alice_token}});
  ASSERT_EQ(pushed.status, 200u) << pushed.body;
  EXPECT_EQ(pushed.header("Content-Type"), "application/x-git-receive-pack-result");
  EXPECT_EQ(lines_of(pushed.body), (std::vector<std::string>{"unpack ok", "ok refs/heads/main", "<flush>"}));

  const auto after = ls_refs("public");
  ASSERT_GE(after.size(), 2u);
  EXPECT_EQ(after[1], c4.hex() + " refs/heads/main");
}

TEST_F(HttpGitServiceTest, APushNeedsWriteAccess) {
  serve();
  EXPECT_EQ(info_refs("public", "git-receive-pack").status, 401u);
  EXPECT_EQ(info_refs("secret", "git-receive-pack", {{"Authorization", bob_token}}).status, 403u);
  EXPECT_EQ(info_refs("public", "git-receive-pack", {{"Authorization", alice_read_token}}).status, 403u);
  EXPECT_EQ(info_refs("public", "git-receive-pack", {{"Authorization", carol_token}}).status, 403u);
  EXPECT_EQ(post("public", "git-receive-pack", protocol::encode_flush(), {{"Authorization", bob_token}}).status, 403u);
}

// Law 1: a refusal from a request's work is that request's answer, never an
// exception on the event loop, where it would end the node. The ref name is
// one git's files backend takes (each component under 255 bytes, the whole
// past 1024) and longer than the repository record held it to.
TEST_F(HttpGitServiceTest, APushTheRepositoryCannotHoldIsAnsweredAndTheNodeServesOn) {
  serve();
  std::string ref = "refs/heads";
  for (int i = 0; i < 6; ++i) ref += "/" + std::string(200, 'x');
  // c4 on c3, its pack only the commit, so the pack is new to the repository.
  const auto c4_content = StoredRepository::commit(r.t3, r.c3, 1700000600);
  const auto c4 =
      git::object_id(sha1, git::ObjectType::commit, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(c4_content.data()), c4_content.size()));
  std::string pack;
  git::PackWriter writer(sha1, 1, [&](std::span<const uint8_t> bytes) { pack.append(reinterpret_cast<const char*>(bytes.data()), bytes.size()); });
  writer.add_object(git::ObjectType::commit, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(c4_content.data()), c4_content.size()));
  writer.finish();
  const auto pushed = post("public.git", "git-receive-pack",
                           pkt(null.hex() + " " + c4.hex() + " " + ref + std::string(1, '\0') + "report-status") + protocol::encode_flush() + pack,
                           {{"Authorization", alice_token}});
  ASSERT_EQ(pushed.status, 200u) << pushed.body;
  const auto lines = lines_of(pushed.body);
  ASSERT_EQ(lines.size(), 3u) << pushed.body;
  EXPECT_EQ(lines[0], "unpack ok");
  // Refused as git refuses a command, until the bound is lifted (0.2.0).
  EXPECT_EQ(lines[1], "ng " + ref + " " + repo::push_reason::ref_too_long);
  EXPECT_EQ(lines[2], "<flush>");

  const auto after = ls_refs("public");
  ASSERT_GE(after.size(), 2u);
  EXPECT_EQ(after[1], r.c3.hex() + " refs/heads/main");
}

// Law 1, damage: the stored multi-pack index gives the thin push's base an
// offset that is no entry of its pack. Reading the base throws; the push
// ends on that damage, reported as damage with the pack and the offset, and
// nothing else does.
TEST_F(HttpGitServiceTest, APushOnAStoredIndexWithAnOffsetThatIsNoEntryEndsAloneAsDamage) {
  const auto id = make_repo("damaged", directory::Visibility::public_, [&](std::vector<git::IndexEntry>& entries) {
    for (auto& entry : entries)
      if (entry.id == r.t3) entry.offset += 1;
  });
  serve();
  expect_one_damage(thin_push("damaged"), "damaged", id, true);
}

// Law 1, damage: the stored multi-pack index's entry for the base names
// another object (its offset, size and type), so what is read passes the
// reader's own checks and does not hash to the base's id: damage, though
// no reader can say where.
TEST_F(HttpGitServiceTest, APushOnAStoredIndexNamingAnotherObjectEndsAloneAsDamage) {
  const auto id = make_repo("damaged", directory::Visibility::public_, [&](std::vector<git::IndexEntry>& entries) {
    std::optional<git::IndexEntry> blob1;
    for (const auto& entry : entries)
      if (entry.id == r.blob1) blob1 = entry;
    ASSERT_TRUE(blob1);
    for (auto& entry : entries)
      if (entry.id == r.t3) {
        entry.offset = blob1->offset;
        entry.size = blob1->size;
        entry.type = blob1->type;
      }
  });
  serve();
  expect_one_damage(thin_push("damaged"), "damaged", id, false);
}

// Law 1, damage: the stored multi-pack index's entry for the base names
// another object's offset only, so the reader finds an object of another
// size than the index says. The reader's own refusal is damage too, reported
// and counted as one, not a read that merely failed.
TEST_F(HttpGitServiceTest, APushOnAStoredIndexGivingAnotherSizeEndsAloneAsDamage) {
  const auto id = make_repo("damaged", directory::Visibility::public_, [&](std::vector<git::IndexEntry>& entries) {
    uint64_t blob1_at = 0;
    for (const auto& entry : entries)
      if (entry.id == r.blob1) blob1_at = entry.offset;
    for (auto& entry : entries)
      if (entry.id == r.t3) entry.offset = blob1_at;
  });
  serve();
  expect_one_damage(thin_push("damaged"), "damaged", id, true);
}

// A client retrying a push resends the pack it sent: one the repository
// already holds (its name is its content's hash, so the same name is the
// same bytes). git takes the retry; so does the node.
TEST_F(HttpGitServiceTest, ARetriedPushResendingAHeldPackIsTaken) {
  serve();
  const auto c4_content = StoredRepository::commit(r.t3, r.c3, 1700000600);
  const auto c4 =
      git::object_id(sha1, git::ObjectType::commit, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(c4_content.data()), c4_content.size()));
  std::string pack;
  git::PackWriter writer(sha1, 1, [&](std::span<const uint8_t> bytes) { pack.append(reinterpret_cast<const char*>(bytes.data()), bytes.size()); });
  writer.add_object(git::ObjectType::commit, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(c4_content.data()), c4_content.size()));
  writer.finish();
  const auto send = [&](const std::string& ref) {
    return post("public.git", "git-receive-pack",
                pkt(null.hex() + " " + c4.hex() + " " + ref + std::string(1, '\0') + "report-status") + protocol::encode_flush() + pack,
                {{"Authorization", alice_token}});
  };
  const auto first = send("refs/heads/first");
  ASSERT_EQ(first.status, 200u) << first.body;
  EXPECT_EQ(lines_of(first.body), (std::vector<std::string>{"unpack ok", "ok refs/heads/first", "<flush>"}));
  // The same pack again, as a retry after a lost answer sends it.
  const auto again = send("refs/heads/again");
  ASSERT_EQ(again.status, 200u) << again.body;
  EXPECT_EQ(lines_of(again.body), (std::vector<std::string>{"unpack ok", "ok refs/heads/again", "<flush>"}));
  EXPECT_EQ(faults.load(), 0u);
  const auto after = ls_refs("public");
  EXPECT_NE(std::find(after.begin(), after.end(), c4.hex() + " refs/heads/again"), after.end());
  EXPECT_NE(std::find(after.begin(), after.end(), c4.hex() + " refs/heads/first"), after.end());
  // And a fetch of what both name still serves the commit.
  const auto fetched =
      post("public", "git-upload-pack",
           pkt("command=fetch\n") + protocol::encode_delim() + pkt("want " + c4.hex() + "\n") + pkt("done\n") + protocol::encode_flush(), {v2});
  ASSERT_EQ(fetched.status, 200u) << fetched.body;
  std::vector<uint8_t> got;
  (void)lines_of(fetched.body, &got);
  EXPECT_TRUE(ids_in(got).contains(c4));
}

TEST_F(HttpGitServiceTest, OnlySmartHttpAndItsContentTypesAreServed) {
  serve();
  EXPECT_EQ(exchange(bhttp::verb::get, "/alice/public/info/refs").status, 403u);
  EXPECT_EQ(info_refs("public", "git-upload-archive").status, 403u);
  EXPECT_EQ(exchange(bhttp::verb::post, "/alice/public/git-upload-pack", {{"Content-Type", "text/plain"}}, ls_refs_request()).status, 415u);
}

TEST_F(HttpGitServiceTest, UntilTheShardSpacesAreOpenEveryGitRouteIs503) {
  serve(false);
  const auto answer = info_refs("public", "git-upload-pack", {v2});
  EXPECT_EQ(answer.status, 503u);
  EXPECT_EQ(answer.header("Retry-After"), "1");
  EXPECT_EQ(post("public", "git-upload-pack", ls_refs_request(), {v2}).status, 503u);
}

// The token, its user and that user's name, then the path's owner, name and
// repository, and what the user holds there: that last is not begun when the
// six before it have used up the limit.
TEST_F(HttpGitServiceTest, SignInAndAccessHaveOneLimitTogether) {
  const auto answer =
      signed_in_to_secret(std::chrono::seconds(60), std::chrono::seconds(10),
                          {{"get token/"}, {"get user/"}, {"get owner-name/"}, {"get owner-name/"}, {"get repo-name/"}, {"get repo/", "get deleted-repo/"}});
  EXPECT_EQ(answer.status, 503u) << answer.body;
  EXPECT_EQ(answer.header("Retry-After"), "1");
}

TEST_F(HttpGitServiceTest, SignInAndAccessInsideTheirLimitAreAnswered) {
  const auto answer = signed_in_to_secret(
      std::chrono::seconds(60), std::chrono::milliseconds(100),
      {{"get token/"}, {"get user/"}, {"get owner-name/"}, {"get owner-name/"}, {"get repo-name/"}, {"get repo/", "get deleted-repo/"}, {"get access/"}});
  EXPECT_EQ(answer.status, 200u) << answer.body;
}

// A push whose finish the test holds: one blocking job takes the pack as it
// comes, the next is the finish's first.
class SlowPushTest : public HttpGitServiceTest {
 protected:
  // alice's push of c4 on c3 (c3's tree, so its pack is one commit), up to
  // its finish.
  std::shared_ptr<Sent> push_to_finish() {
    const auto content = StoredRepository::commit(r.t3, r.c3, 1700000600);
    const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(content.data()), content.size());
    c4 = git::object_id(sha1, git::ObjectType::commit, bytes);
    std::string pack;
    git::PackWriter writer(sha1, 1, [&](std::span<const uint8_t> b) { pack.append(reinterpret_cast<const char*>(b.data()), b.size()); });
    writer.add_object(git::ObjectType::commit, bytes);
    writer.finish();
    connection = connect();
    const auto sent =
        send_on(*connection, bhttp::verb::post, "/alice/public/git-receive-pack",
                {{"Authorization", alice_token}, {"Content-Type", "application/x-git-receive-pack-request"}},
                pkt(r.c3.hex() + " " + c4.hex() + " refs/heads/main" + std::string(1, '\0') + "report-status side-band-64k") + protocol::encode_flush() + pack);
    EXPECT_TRUE(turn_one()) << "the pack was never taken";
    settle();
    EXPECT_FALSE(sent->done) << "answered before its finish ran: " << sent->answer().status;
    return sent;
  }

  // The keepalives `body` begins with.
  static size_t keepalives(const std::string& body) {
    const std::string one = "0005\x01";
    size_t count = 0;
    while (body.compare(count * one.size(), one.size(), one) == 0) ++count;
    return count;
  }

  // The report the side band carries.
  static std::vector<std::string> report_in(const std::string& body) {
    std::vector<uint8_t> inner;
    EXPECT_EQ(lines_of(body, &inner, 0), (std::vector<std::string>{"<flush>"}));
    return lines_of(std::string(inner.begin(), inner.end()));
  }

  std::optional<Connection> connection;
  git::ObjectId c4 = null;
};

// The daemon's stop, with a fetch open on the store. Its load asks the other
// nodes how far they are, and no peer answers while the world stands still.
TEST_F(HttpGitServiceTest, ARequestHeldOnTheStoreLetsTheServiceGoAtTheStop) {
  serve();
  auto connection = connect();
  const auto sent = send_on(connection, bhttp::verb::get, "/alice/public/info/refs?service=git-upload-pack");
  settle();
  ASSERT_FALSE(sent->done);
  server->stop([] {});
  listener->stop();
  server.reset();
  listener.reset();
  git.reset();
  settle();
  ASSERT_EQ(services.wait(std::chrono::milliseconds(0), asked.get_executor()), std::vector<std::string>{"git"});
  repositories.at(0)->stop();
  names->stop();
  packs.at(0)->stop();
  settle();
  EXPECT_EQ(services.wait(std::chrono::milliseconds(0), asked.get_executor()), std::vector<std::string>{});
}

// The daemon's stop, with a push open whose finish is still queued.
TEST_F(SlowPushTest, ARequestCutAtTheStopHoldsTheServiceUntilItsWorkHasRun) {
  ASSERT_NO_FATAL_FAILURE(serve_by_hand());
  const auto sent = push_to_finish();
  server->stop([] {});
  listener->stop();
  server.reset();
  listener.reset();
  git.reset();
  settle();
  EXPECT_EQ(services.wait(std::chrono::milliseconds(0), asked.get_executor()), std::vector<std::string>{"git"});
  EXPECT_TRUE(services_gone());
}

TEST_F(SlowPushTest, AFinishSlowerThanTheIdleLimitStillGetsItsAnswer) {
  ASSERT_NO_FATAL_FAILURE(serve_by_hand());
  const auto sent = push_to_finish();
  // None before a whole interval has gone.
  pass(std::chrono::seconds(4));
  EXPECT_EQ(sent->answer().body, "");
  pass(std::chrono::seconds(1));
  EXPECT_EQ(sent->answer().body, "0005\x01");
  // Past the 120 s without progress at which the server closes.
  pass(std::chrono::seconds(125));
  EXPECT_FALSE(sent->done) << *sent->done;
  ASSERT_TRUE(answered(sent));
  ASSERT_EQ(*sent->done, "");
  const auto answer = sent->answer();
  EXPECT_EQ(answer.status, 200u);
  EXPECT_EQ(answer.header("Content-Type"), "application/x-git-receive-pack-result");
  EXPECT_EQ(keepalives(answer.body), 26u);
  EXPECT_EQ(report_in(answer.body), (std::vector<std::string>{"unpack ok", "ok refs/heads/main", "<flush>"}));
  const auto after = ls_refs("public");
  ASSERT_GE(after.size(), 2u);
  EXPECT_EQ(after[1], c4.hex() + " refs/heads/main");
}

// The push's own limit is met while its finish is held, so the finish fails
// with the 200 already sent: git reads the report and exits non-zero.
TEST_F(SlowPushTest, AFinishThatFailsAfterAKeepaliveIsReportedAsFailed) {
  const std::chrono::milliseconds limit(1);
  ASSERT_NO_FATAL_FAILURE(serve_by_hand([&](GitServiceOptions& options) { options.push = limit; }));
  const auto sent = push_to_finish();
  const auto held = std::chrono::steady_clock::now();
  pass(std::chrono::seconds(6));
  EXPECT_EQ(keepalives(sent->answer().body), 1u);
  while (std::chrono::steady_clock::now() - held <= limit) std::this_thread::yield();
  ASSERT_TRUE(answered(sent));
  ASSERT_EQ(*sent->done, "");
  const auto answer = sent->answer();
  EXPECT_EQ(answer.status, 200u);
  const auto report = report_in(answer.body);
  ASSERT_EQ(report.size(), 3u) << answer.body;
  EXPECT_EQ(report[0].substr(0, 7), "unpack ");
  EXPECT_NE(report[0], "unpack ok");
  EXPECT_EQ(report[1].substr(0, 19), "ng refs/heads/main ");
  EXPECT_EQ(report[2], "<flush>");
  const auto after = ls_refs("public");
  ASSERT_GE(after.size(), 2u);
  EXPECT_EQ(after[1], r.c3.hex() + " refs/heads/main");
}

// A push not finished, refused for the store, or whose commit did not finish
// is logged with the stage it ended in and how long that had run, the
// evidence an operator reads; the git client is told why, and never the
// stage. Here the store refuses its pieces, and the line names the stage
// they were refused in, not the one the push went on to.
TEST_F(SlowPushTest, APushThatDoesNotFinishLogsTheStageItEndedIn) {
  const std::chrono::milliseconds limit(1);
  ASSERT_NO_FATAL_FAILURE(serve_by_hand([&](GitServiceOptions& options) { options.push = limit; }));
  const auto sent = push_to_finish();
  const auto held = std::chrono::steady_clock::now();
  pass(std::chrono::seconds(6));
  while (std::chrono::steady_clock::now() - held <= limit) std::this_thread::yield();
  ASSERT_TRUE(answered(sent));
  const auto text = log_sink->text();
  std::smatch found;
  ASSERT_TRUE(std::regex_search(text, found, std::regex(R"(a push to /[^\n]* had its pack refused: [^\n]*, in ([^\n]*) \(\d+ ms\))"))) << text;
  const auto stage = found[1].str();
  EXPECT_EQ(stage, "writing the pack's index (put here, then offered to every node)") << text;
  EXPECT_EQ(sent->answer().body.find(", in " + stage), std::string::npos) << sent->answer().body;
}

// --- Git LFS ----------------------------------------------------------------------------------------

const std::pair<std::string, std::string> lfs_type{"Content-Type", "application/vnd.git-lfs+json"};

std::string lfs_content(size_t length) {
  std::string out(length, '\0');
  for (size_t i = 0; i < length; ++i) out[i] = static_cast<char>((i * 37 + 11) & 0xff);
  return out;
}

std::string lfs_oid(const std::string& content) {
  return dannan::encoding::hex(dannan::identity::sha256(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(content.data()), content.size())).bytes);
}

class HttpLfsTest : public HttpGitServiceTest {
 protected:
  Answer batch(const std::string& repo, const std::string& operation, const std::string& oid, uint64_t size,
               std::vector<std::pair<std::string, std::string>> fields = {}) {
    fields.push_back(lfs_type);
    fields.emplace_back("Accept", "application/vnd.git-lfs+json");
    return exchange(bhttp::verb::post, "/alice/" + repo + ".git/info/lfs/objects/batch", std::move(fields),
                    R"({"operation":")" + operation + R"(","transfers":["basic"],"objects":[{"oid":")" + oid + R"(","size":)" + std::to_string(size) + "}]}");
  }

  // The batch answer's one object, parsed.
  static dannan::json::object object_in(const Answer& answer) {
    std::string why;
    const auto value = dannan::json::parse(answer.body, &why);
    if (!value || !value->is_object()) {
      ADD_FAILURE() << "not JSON: " << why << ": " << answer.body;
      return {};
    }
    const auto& objects = value->as_object().at("objects").as_array();
    if (objects.size() != 1) {
      ADD_FAILURE() << answer.body;
      return {};
    }
    return objects[0].as_object();
  }

  static std::string text(const dannan::json::value& value) { return std::string(value.as_string().data(), value.as_string().size()); }

  Answer put(const std::string& repo, const std::string& oid, std::string content, std::vector<std::pair<std::string, std::string>> fields = {}) {
    fields.emplace_back("Content-Type", "application/octet-stream");
    return exchange(bhttp::verb::put, "/alice/" + repo + ".git/info/lfs/objects/" + oid, std::move(fields), std::move(content));
  }

  Answer get(const std::string& repo, const std::string& oid, std::vector<std::pair<std::string, std::string>> fields = {}) {
    return exchange(bhttp::verb::get, "/alice/" + repo + ".git/info/lfs/objects/" + oid, std::move(fields));
  }

  // The value as a PUT of lfs.max_object_bytes leaves it, the route as it was added.
  void lower_lfs_max(uint64_t bytes) {
    auto lowered = *cluster;
    lowered.lfs_max_object_bytes = bytes;
    cluster = std::make_shared<const directory::ClusterValues>(lowered);
  }

  // `bytes` sent as they are, the client's writes then ended: the answer, or
  // empty when the server closed with none.
  std::optional<Answer> raw(const std::string& bytes) {
    auto client = std::shared_ptr<dannan::listen::Carrier>(listener->inject(world.io.get_executor()).client);
    auto held = std::make_shared<std::string>(bytes);
    auto buffer = std::make_shared<boost::beast::flat_buffer>();
    auto parser = std::make_shared<bhttp::response_parser<bhttp::string_body>>();
    auto ended = std::make_shared<std::optional<bool>>();
    boost::asio::async_write(*client, boost::asio::buffer(*held), [client, held, buffer, parser, ended](boost::system::error_code error, size_t) {
      boost::system::error_code ignored;
      if (!error) client->shutdown_send(ignored);
      bhttp::async_read(*client, *buffer, *parser, [client, buffer, parser, ended](boost::system::error_code failed, size_t) { *ended = !failed; });
    });
    if (!dagda::test::run_paced(world, [&] { return ended->has_value(); })) {
      ADD_FAILURE() << "the raw exchange never ended";
      return std::nullopt;
    }
    if (!**ended) return std::nullopt;
    Answer out;
    out.status = parser->get().result_int();
    out.body = parser->get().body();
    return out;
  }

  std::string upload_head(const std::string& oid, const std::string& framing) const {
    return "PUT /alice/public.git/info/lfs/objects/" + oid + " HTTP/1.1\r\nHost: git.example.org\r\nAuthorization: " + alice_token +
           "\r\nContent-Type: application/octet-stream\r\n" + framing + "\r\n\r\n";
  }

  Answer verify(const std::string& repo, const std::string& oid, uint64_t size, std::vector<std::pair<std::string, std::string>> fields = {}) {
    fields.push_back(lfs_type);
    return exchange(bhttp::verb::post, "/alice/" + repo + ".git/info/lfs/objects/verify", std::move(fields),
                    R"({"oid":")" + oid + R"(","size":)" + std::to_string(size) + "}");
  }
};

// Law 1: an upload whose commit throws ends alone. A manifest's name list
// holds at most lfs_pieces_max pieces; the root refuses an extent under 16
// KiB, where the setting's bound could need more, so this fixture's 32-byte
// pieces (8193 data pieces, whose names take 8193 more) are the defect the
// guard contains: the upload is answered 500, logged and counted.
TEST_F(HttpLfsTest, AnUploadWhoseCommitThrowsEndsAloneOnAFault) {
  recut(32);
  serve();
  const auto content = lfs_content((repo::lfs_pieces_max + 1) * 32);
  const auto oid = lfs_oid(content);
  const auto uploaded = put("public", oid, content, {{"Authorization", alice_token}});
  EXPECT_EQ(uploaded.status, 500u) << uploaded.body;
  EXPECT_EQ(faults.load(), 1u);
  EXPECT_EQ(log_sink->count(dannan::status::LogLevel::error, "ended on a fault"), 1u) << log_sink->text();
  EXPECT_EQ(ls_refs("public").size(), 4u);
  const auto small = lfs_content(5000);
  EXPECT_EQ(put("public", lfs_oid(small), small, {{"Authorization", alice_token}}).status, 200u);
}

TEST_F(HttpLfsTest, AnObjectUploadedThroughABatchIsHeldVerifiedAndDownloaded) {
  serve();
  const auto content = lfs_content(5000);  // five pieces of the fixture's 1000
  const auto oid = lfs_oid(content);
  const auto offered = batch("public", "upload", oid, content.size(), {{"Authorization", alice_token}});
  ASSERT_EQ(offered.status, 200u) << offered.body;
  EXPECT_EQ(offered.header("Content-Type"), "application/vnd.git-lfs+json");
  auto object = object_in(offered);
  ASSERT_TRUE(object.contains("actions")) << offered.body;
  const auto& upload = object.at("actions").as_object().at("upload").as_object();
  EXPECT_EQ(text(upload.at("href")), "https://git.example.org/alice/public.git/info/lfs/objects/" + oid);
  EXPECT_EQ(text(upload.at("header").as_object().at("Authorization")), alice_token);
  EXPECT_EQ(text(object.at("actions").as_object().at("verify").as_object().at("href")), "https://git.example.org/alice/public.git/info/lfs/objects/verify");

  const auto uploaded = put("public", oid, content, {{"Authorization", alice_token}});
  ASSERT_EQ(uploaded.status, 200u) << uploaded.body;
  EXPECT_EQ(verify("public", oid, content.size(), {{"Authorization", alice_token}}).status, 200u);
  EXPECT_EQ(verify("public", oid, content.size() + 1, {{"Authorization", alice_token}}).status, 404u);

  // Held: a second upload batch has no action.
  const auto again = batch("public", "upload", oid, content.size(), {{"Authorization", alice_token}});
  ASSERT_EQ(again.status, 200u) << again.body;
  EXPECT_FALSE(object_in(again).contains("actions")) << again.body;

  // A public repository's objects download anonymously, without a header.
  const auto download = batch("public", "download", oid, content.size());
  ASSERT_EQ(download.status, 200u) << download.body;
  object = object_in(download);
  const auto& action = object.at("actions").as_object().at("download").as_object();
  EXPECT_EQ(text(action.at("href")), "https://git.example.org/alice/public.git/info/lfs/objects/" + oid);
  EXPECT_FALSE(action.contains("header"));
  const auto got = get("public", oid);
  ASSERT_EQ(got.status, 200u) << got.body;
  EXPECT_EQ(got.header("Content-Type"), "application/octet-stream");
  EXPECT_EQ(got.body, content);
}

// Each look-up of a batch takes a second: one object's is inside the limit of
// 20 s, thirty objects' are past it together.
TEST_F(HttpLfsTest, ABatchsLookUpsHaveOneLimitTogether) {
  ASSERT_NO_FATAL_FAILURE(serve_passing(std::chrono::seconds(1), [](GitServiceOptions& options) { options.lookup = std::chrono::seconds(20); }));
  EXPECT_EQ(batch("public", "download", lfs_oid("one"), 3).status, 200u);
  std::string objects;
  for (int i = 0; i < 30; ++i) objects += (i ? "," : "") + (R"({"oid":")" + lfs_oid(std::to_string(i))) + R"(","size":3})";
  const auto many = exchange(bhttp::verb::post, "/alice/public.git/info/lfs/objects/batch", {lfs_type, {"Accept", "application/vnd.git-lfs+json"}},
                             R"({"operation":"download","transfers":["basic"],"objects":[)" + objects + "]}");
  EXPECT_EQ(many.status, 503u) << many.body;
  EXPECT_EQ(many.header("Retry-After"), "1");
}

// Ten reads of 15 s each, 150 s in all, past the 60 s that bound the
// lookups: each window's read has a budget of its own, so a download that
// keeps moving is sent whole however long it takes (LDC, 2027-01-01).
TEST_F(HttpLfsTest, ADownloadThatKeepsMovingIsSentWholePastAnyTotal) {
  ASSERT_NO_FATAL_FAILURE(serve_passing(std::chrono::seconds(15), [](GitServiceOptions& options) {
    options.lookup = std::chrono::hours(1);
    options.fetch = std::chrono::seconds(60);
    options.lfs_read_bytes = 1000;
  }));
  const auto content = lfs_content(10000);
  const auto oid = lfs_oid(content);
  ASSERT_EQ(put("public", oid, content, {{"Authorization", alice_token}}).status, 200u);
  auto connection = connect();
  const auto sent = send_on(connection, bhttp::verb::get, "/alice/public.git/info/lfs/objects/" + oid);
  ASSERT_TRUE(answered(sent));
  EXPECT_EQ(*sent->done, "") << "cut while it still moved";
  EXPECT_EQ(sent->answer().status, 200u);
  EXPECT_EQ(sent->answer().body, content);
}

// A download's lookups are bounded as a batch's are, by `lookup`, not by a
// fetch's bound (LDC, 2027-01-02). Each step taking 15 s, past a fetch's
// 10 s and well inside a lookup of an hour: the view and the find of an
// object not held end in the 404 they come to, not in a 503. (The admission
// is under `lookup` already, with a limit of its own, so a short `lookup`
// would end there first and prove nothing of the download's.)
TEST_F(HttpLfsTest, ADownloadsLookUpsAreBoundedByTheLookupLimit) {
  ASSERT_NO_FATAL_FAILURE(serve_passing(std::chrono::seconds(15), [](GitServiceOptions& options) {
    options.lookup = std::chrono::hours(1);
    options.fetch = std::chrono::seconds(10);
  }));
  auto connection = connect();
  const auto sent = send_on(connection, bhttp::verb::get, "/alice/public.git/info/lfs/objects/" + lfs_oid("never stored"));
  ASSERT_TRUE(answered(sent));
  EXPECT_EQ(sent->answer().status, 404u) << sent->answer().body << "\n" << log_sink->text();
}

// Reads of 15 s each, a budget of 10 s a window (LDC, 2027-01-01; this
// case held one limit over every read before): the read is past its
// budget, so the download ends, never sent as if it were whole.
TEST_F(HttpLfsTest, AReadPastItsWindowsBudgetEndsTheDownload) {
  ASSERT_NO_FATAL_FAILURE(serve_passing(std::chrono::seconds(15), [](GitServiceOptions& options) {
    options.lookup = std::chrono::hours(1);
    options.fetch = std::chrono::seconds(60);
    options.lfs_read_bytes = 1000;
    options.lfs_read_budget = std::chrono::seconds(10);
  }));
  const auto content = lfs_content(5000);
  const auto oid = lfs_oid(content);
  ASSERT_EQ(put("public", oid, content, {{"Authorization", alice_token}}).status, 200u);
  auto connection = connect();
  const auto sent = send_on(connection, bhttp::verb::get, "/alice/public.git/info/lfs/objects/" + oid);
  ASSERT_TRUE(answered(sent));
  EXPECT_EQ(sent->answer().status, 503u) << "the object was sent, past its read's budget";
  EXPECT_EQ(sent->answer().header("Retry-After"), "1");
  EXPECT_NE(sent->answer().body, content);
}

// The first blocking job takes the body, the next is the store's: held past
// the 120 s without progress that end a git exchange.
TEST_F(HttpLfsTest, AnUploadSlowerToStoreThanTheIdleLimitIsAnswered) {
  ASSERT_NO_FATAL_FAILURE(serve_by_hand());
  const auto content = lfs_content(1500);
  const auto oid = lfs_oid(content);
  auto connection = connect();
  const auto sent = send_on(connection, bhttp::verb::put, "/alice/public.git/info/lfs/objects/" + oid,
                            {{"Authorization", alice_token}, {"Content-Type", "application/octet-stream"}}, content);
  ASSERT_TRUE(turn_one()) << "the body was never taken";
  settle();
  pass(std::chrono::seconds(130));
  EXPECT_FALSE(sent->done) << *sent->done;
  ASSERT_TRUE(answered(sent));
  ASSERT_EQ(*sent->done, "");
  EXPECT_EQ(sent->answer().status, 200u) << sent->answer().body;
  EXPECT_EQ(get("public", oid).body, content);
}

// Taken for as long as a whole piece (GitServiceOptions::body_piece) comes in
// each 120 s; stopped for that long is told so, and nothing is held. A piece
// is known to be full by the bytes after it, so each send is past its end.
TEST_F(HttpLfsTest, AnUploadWhoseBodyStopsIsToldAfterTheIdleLimit) {
  ASSERT_NO_FATAL_FAILURE(serve_by_hand());
  const size_t piece = GitServiceOptions{}.body_piece;
  const auto content = lfs_content(3 * piece);
  const auto oid = lfs_oid(content);
  auto connection = connect();
  const auto send = [&](std::string bytes) {
    auto held = std::make_shared<std::string>(std::move(bytes));
    boost::asio::async_write(*connection.client, boost::asio::buffer(*held), [held](boost::system::error_code error, size_t) { EXPECT_FALSE(error); });
    EXPECT_TRUE(turn_one()) << "the bytes were never taken";
    settle();
  };
  const auto sent = std::make_shared<Sent>();
  receive(connection, sent);
  send("PUT /alice/public.git/info/lfs/objects/" + oid + " HTTP/1.1\r\nHost: git.example.org\r\nAuthorization: " + alice_token +
       "\r\nContent-Type: application/octet-stream\r\nContent-Length: " + std::to_string(content.size()) + "\r\n\r\n" + content.substr(0, piece + 100));
  pass(std::chrono::seconds(100));
  send(content.substr(piece + 100, piece));
  pass(std::chrono::seconds(100));
  EXPECT_FALSE(sent->done) << "cut while it still moved: " << *sent->done;
  pass(std::chrono::seconds(25));
  ASSERT_TRUE(answered(sent));
  EXPECT_EQ(*sent->done, "") << "cut off, not told";
  EXPECT_EQ(sent->answer().status, 408u);
  EXPECT_EQ(get("public", oid).status, 404u);
}

TEST_F(HttpLfsTest, AnUploadThatIsNotItsOidIsRefusedAndNotHeld) {
  serve();
  const auto content = lfs_content(1500);
  const auto oid = lfs_oid(content);
  auto other = content;
  other[700] ^= 1;
  EXPECT_EQ(put("public", oid, other, {{"Authorization", alice_token}}).status, 422u);
  EXPECT_EQ(get("public", oid).status, 404u);
  EXPECT_EQ(verify("public", oid, content.size(), {{"Authorization", alice_token}}).status, 404u);
  const auto download = batch("public", "download", oid, content.size());
  ASSERT_EQ(download.status, 200u) << download.body;
  const auto object = object_in(download);
  ASSERT_TRUE(object.contains("error")) << download.body;
  EXPECT_EQ(object.at("error").as_object().at("code").as_int64(), 404);
  // An object of length zero is stored and downloaded empty.
  const auto none = lfs_oid("");
  EXPECT_EQ(put("public", none, "", {{"Authorization", alice_token}}).status, 200u);
  const auto empty = get("public", none);
  EXPECT_EQ(empty.status, 200u);
  EXPECT_TRUE(empty.body.empty());
}

TEST_F(HttpLfsTest, LfsIsAdmittedAsGitIs) {
  serve();
  const auto content = lfs_content(10);
  const auto oid = lfs_oid(content);
  ASSERT_EQ(put("secret", oid, content, {{"Authorization", alice_token}}).status, 200u);
  // Anonymous: asked for credentials to upload anywhere, and to read a private repository.
  EXPECT_EQ(batch("public", "upload", oid, 10).status, 401u);
  EXPECT_EQ(batch("secret", "download", oid, 10).status, 401u);
  EXPECT_EQ(get("secret", oid).status, 401u);
  EXPECT_EQ(put("public", oid, content).status, 401u);
  // A signed-in user without access is told not found; one with read may not write.
  EXPECT_EQ(batch("secret", "download", oid, 10, {{"Authorization", carol_token}}).status, 404u);
  EXPECT_EQ(get("secret", oid, {{"Authorization", carol_token}}).status, 404u);
  EXPECT_EQ(batch("secret", "upload", oid, 10, {{"Authorization", bob_token}}).status, 403u);
  EXPECT_EQ(put("secret", oid, content, {{"Authorization", bob_token}}).status, 403u);
  EXPECT_EQ(verify("secret", oid, 10, {{"Authorization", bob_token}}).status, 403u);
  EXPECT_EQ(put("public", oid, content, {{"Authorization", alice_read_token}}).status, 403u);
  // bob reads it.
  const auto got = get("secret", oid, {{"Authorization", bob_token}});
  EXPECT_EQ(got.status, 200u);
  EXPECT_EQ(got.body, content);
  // An object is its repository's: the same oid is not in another.
  EXPECT_EQ(get("public", oid).status, 404u);
}

TEST_F(HttpLfsTest, BoundsContentTypesAndTheLocksApi) {
  lower_lfs_max(100);
  serve();
  const auto content = lfs_content(101);
  const auto oid = lfs_oid(content);
  const auto past = batch("public", "upload", oid, content.size(), {{"Authorization", alice_token}});
  ASSERT_EQ(past.status, 200u) << past.body;
  EXPECT_EQ(object_in(past).at("error").as_object().at("code").as_int64(), 413);
  EXPECT_EQ(put("public", oid, content, {{"Authorization", alice_token}}).status, 413u);
  EXPECT_EQ(get("public", oid).status, 404u);
  EXPECT_EQ(put("public", "not-an-oid", "x", {{"Authorization", alice_token}}).status, 404u);
  EXPECT_EQ(exchange(bhttp::verb::post, "/alice/public.git/info/lfs/objects/batch", {{"Content-Type", "text/plain"}}, "{}").status, 415u);
  const auto malformed = exchange(bhttp::verb::post, "/alice/public.git/info/lfs/objects/batch", {lfs_type}, R"({"operation":"delete","objects":[]})");
  EXPECT_EQ(malformed.status, 422u);
  EXPECT_EQ(malformed.header("Content-Type"), "application/vnd.git-lfs+json");
  EXPECT_EQ(exchange(bhttp::verb::post, "/alice/public.git/info/lfs/locks/verify", {lfs_type, {"Authorization", alice_token}}, "{}").status, 404u);
}

// Red 8a (TODO/2027-01-01-cluster-settings.md): the value lowered, as a PUT of
// lfs.max_object_bytes lowers it, with the route as it was added: past the
// value as it now is, the batch's object and the upload's Content-Length are
// 413; at it, the upload is taken; a stated length under it whose body ends
// short is refused and stores nothing, so the stated length is the whole bound.
TEST_F(HttpLfsTest, AnUploadPastTheValueAsItNowIsIs413WithTheRouteUnchanged) {
  serve();
  lower_lfs_max(100);
  const auto past = lfs_content(101);
  const auto past_oid = lfs_oid(past);
  const auto offered = batch("public", "upload", past_oid, past.size(), {{"Authorization", alice_token}});
  ASSERT_EQ(offered.status, 200u) << offered.body;
  const auto object = object_in(offered);
  ASSERT_TRUE(object.contains("error")) << "the batch offered what is past the value: " << offered.body;
  EXPECT_EQ(object.at("error").as_object().at("code").as_int64(), 413);
  EXPECT_EQ(put("public", past_oid, past, {{"Authorization", alice_token}}).status, 413u);
  EXPECT_EQ(get("public", past_oid).status, 404u);

  const auto at = lfs_content(100);
  EXPECT_EQ(put("public", lfs_oid(at), at, {{"Authorization", alice_token}}).status, 200u);

  const auto whole = lfs_content(90);
  const auto whole_oid = lfs_oid(whole);
  const auto short_body = raw(upload_head(whole_oid, "Content-Length: 90") + whole.substr(0, 50));
  if (short_body) {
    EXPECT_NE(short_body->status, 200u) << short_body->body;
  }
  EXPECT_EQ(get("public", whole_oid).status, 404u);
}

// Red 8b (LDC's ruling): an upload states its length, so a chunked one is 411,
// with the value lowered and the route unchanged, and nothing is stored.
TEST_F(HttpLfsTest, AChunkedUploadIs411AndStoresNothing) {
  serve();
  lower_lfs_max(100);
  const auto content = lfs_content(101);
  const auto oid = lfs_oid(content);
  const auto chunked = raw(upload_head(oid, "Transfer-Encoding: chunked") + "65\r\n" + content + "\r\n0\r\n\r\n");
  ASSERT_TRUE(chunked);
  EXPECT_EQ(chunked->status, 411u) << chunked->body;
  EXPECT_EQ(get("public", oid).status, 404u);
}

// Law 1, at the route: a handler that throws as it starts ends its own request, answered 500,
// logged and counted, and the node serves the next.
TEST_F(HttpGitServiceTest, AHandlerThatThrowsEndsItsRequestAloneOnAFault) {
  serve(true, [this](dannan::http::Router& router) {
    router.add(dannan::http::Verb::get, "/throws", git->guard([](std::shared_ptr<dannan::http::Exchange>) -> void { throw 7; }));
  });
  const auto answered = exchange(bhttp::verb::get, "/throws");
  EXPECT_EQ(answered.status, 500u) << answered.body;
  EXPECT_EQ(faults.load(), 1u);
  EXPECT_EQ(log_sink->count(dannan::status::LogLevel::error, "GET /throws ended on a fault: an exception of no standard type"), 1u) << log_sink->text();
  EXPECT_EQ(ls_refs("public").size(), 4u);
  EXPECT_EQ(faults.load(), 1u);
}

}  // namespace
}  // namespace ilmarinen::http
