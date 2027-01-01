//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The REST API's first part (design, section 7; Tom, 2026-12-01: the first cluster's accounts are
// made through it with the administrator token `ilmarinend init` prints), served by Dannan's HTTP
// server on one of three simulated Dagda nodes, requests written by hand:
//
// - the OpenAPI document is served as written, at /api/v1/openapi.json, to anyone;
// - an administrator's admin token makes a user and its tokens, the text shown once; with one of
//   them the user makes its repository, founded in its shard and named in the directory, and git
//   can use the token;
// - only an administrator's admin token makes users and tokens (403 otherwise), anonymous is
//   asked for a Bearer token (401), and a token that does not check is 401;
// - `admin` is given only to an administrator; a token cannot be made already expired;
// - a user sees itself and no one else (404); a token is revoked by its user;
// - a repository is made by its owner with repo:write, or by an owner of its organisation, not by
//   a member or another user; its name is held once (409);
// - a private repository is 404 to those who may not read it and 401 to anonymous; a public one is
//   read by anyone;
// - bodies: not JSON is 400, a wrong member 422, another content type 415, each as
//   {"error": {"code", "message"}};
// - until the shard spaces are open, making a repository is 503 with Retry-After;
// - a repository is changed and deleted by whoever may make it, and by a user it gives admin: 403
//   to one who may only read or write it, 404 to one who may not read it. A change of name frees
//   the old one; one already taken is 409, a branch that is not there 422, and neither changes
//   anything; a default branch is HEAD in the shard too. Deleted, it is 404, its name is free and
//   its purge is asked for;
// - a repository's copy census is an administrator's admin token's only: its pack's index and
//   pieces, each with Dagda's copy count, every copy held once made; 404 to anyone else, even its
//   owner, 401 to anonymous, 503 until the shard spaces are open;
// - a repository's README is GitHub's answer, for whoever may read the repository: at the default
//   branch, or at a branch, a tag or an object; its content in base64, left out past the bound; 404
//   where there is no such ref or no README; a stored object missing is damage, answered 500,
//   counted and logged;
// - a repository's copy census comes in pages within the census's bound, each naming the next
//   page's cursor, the head it read and the counts left unknown, with a Link of rel "next";
//   following the cursors lists every object once, and a cursor that does not parse, or is given
//   twice, is 422;
// - this node's check against its peers, with the copies it owes, and its CONTROL claims, read or
//   made again, are an administrator's admin token's only, as the census is; each names the node
//   that answers. A check that does not pass is 200 with its evidence: a peer missing from those
//   expected, a claim that does not stand. How many peers to expect must be given (422). The same
//   answer carries the node's figures, one that is not known as null and never as zero;
// - this node's stores are filled again for the same token only: what they lost and a peer holds is
//   here after it; what no node holds is named and the answer is 200, not complete;
// - law 1: a request whose handler throws ends alone, answered 500, logged as an error with its
//   method and path and counted; the next request is served.
// - every wait of a request has its limit (Tom, 2026-12-26: "All calls are bounded as per the
//   laws"): the reads up to the body share one, a handler's writes and the read after them another,
//   and the body, however it is sent, has 30 s (408). A repository named when the limit is met was
//   made, and is answered so, by its owner's name as the request gave it; no field is null for it.
// - every API path answers JSON (docs/api.md): one no route serves is 404 not_found, as
//   {"error": {"code", "message"}}, signed in or not; a path served under another method is 405
//   method_not_allowed with Allow naming those methods, as JSON too (both wait on the Dannan
//   0.16.0 pin: a Router::fallback that may decline, or add_last).
// - the cluster's settings (TODO/2027-01-01-cluster-settings.md, "The API"; reds 4 and 5) are an
//   administrator's admin token's only, as the node's checks are: each of the six listed and read
//   with its value, its default, whether it is set, and its bounds; put and deleted by name, a
//   DELETE returning it to its default. An unknown name is 404; a value of the wrong form or out
//   of its bounds is 422 naming the bounds, never the value, and nothing is written.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <boost/asio/buffer.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http.hpp>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "dannan/http/server.h"
#include "dannan/json/json.h"
#include "dannan/listen/listener.h"
#include "dannan/status/log.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/api/service.h"
#include "ilmarinen/auth/token.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/http/git_service.h"
#include "ilmarinen/node/cluster_settings.h"
#include "ilmarinen/node/last_holder.h"
#include "ilmarinen/node/peer_check.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/repo/control_claims.h"
#include "ilmarinen/repo/copy_census.h"
#include "ilmarinen/repo/refill.h"
#include "ilmarinen/test/fixtures/passing_time.h"
#include "ilmarinen/test/fixtures/recorded_registers.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::api {
namespace {

namespace bhttp = boost::beast::http;
namespace json = dannan::json;
using repo::testing::call;

class FixedWall final : public dannan::contract::WallClock {
 public:
  uint64_t unix_ms() const noexcept override { return 1'800'000'000'000; }
};

struct Answer {
  unsigned status = 0;
  std::map<std::string, std::string> headers;
  std::string body;
  std::string header(const std::string& name) const {
    const auto it = headers.find(name);
    return it == headers.end() ? std::string() : it->second;
  }
  json::value value() const {
    auto parsed = json::parse(body);
    EXPECT_TRUE(parsed) << "not JSON: " << body;
    return parsed ? *parsed : json::value();
  }
  std::string code() const {
    const auto parsed = json::parse(body);
    if (!parsed || !parsed->is_object() || !parsed->as_object().contains("error")) return "(no error body: " + body + ")";
    return std::string(parsed->at("error").at("code").as_string());
  }
};

// The times a test makes. The fixture's first base, so they outlive the stores'
// drain, where a call they bound may still end.
struct OwnTimes {
  std::vector<std::unique_ptr<ilmarinen::testing::PassingTime>> times;
  std::vector<std::unique_ptr<ilmarinen::testing::RecordedRegisters>> recorders;
  // What the services' wait is measured on; a zero bound never reads it.
  dannan::test::SteppedTime stepped;
  // Told when a service's last holder has let it go.
  node::LastHolder services{stepped};
};

class ApiServiceTest : protected OwnTimes, public repo::testing::SimRepositories {
 protected:
  ApiServiceTest() {
    auto opened = call<std::pair<std::shared_ptr<const directory::Directory>, std::string>>(world, [&](auto executor, auto done) {
      directory::Directory::open(registers(0), time, deadline, executor,
                                 [done](std::shared_ptr<const directory::Directory> got, std::string why) { done({std::move(got), std::move(why)}); });
    });
    if (!opened || !opened->first) {
      ADD_FAILURE() << "the directory did not open: " << (opened ? opened->second : "never answered");
      return;
    }
    names = opened->first;
  }

  void SetUp() override {
    ASSERT_TRUE(names);
    root = make_user("root", true);
    root_admin = token_for(root, {"admin"});
    root_write = token_for(root, {"repo:write"});
  }

  // As the daemon stops: what serves is gone before what it stands on.
  void TearDown() override {
    stop_serving();
    api.reset();
    git.reset();
    EXPECT_TRUE(dagda::test::run_paced(world, [&] { return services.wait(std::chrono::milliseconds(0), world.io.get_executor()).empty(); }))
        << "a request still holds a service";
  }

  void stop_serving() {
    if (server) {
      bool stopped = false;
      server->stop([&] { stopped = true; });
      dagda::test::run_paced(world, [&] { return stopped; }, std::chrono::seconds(10));
    }
    if (listener) listener->stop();
    server.reset();
    listener.reset();
  }

  template <class Start>
  bool write(Start&& start) {
    const auto written = call<directory::Written>(world, start);
    if (!written || !written->done()) ADD_FAILURE() << "a directory write: " << (written ? written->why + written->conflict : "never answered");
    return written && written->done();
  }

  directory::User make_user(const std::string& name, bool admin = false) {
    directory::User user;
    user.id = directory::UserId::random();
    user.name = name;
    user.admin = admin;
    write([&](auto executor, auto done) { names->create_user(user, deadline, executor, done); });
    return user;
  }

  // The token's Bearer field.
  std::string token_for(const directory::User& user, std::vector<std::string> scopes) {
    auto made = auth::make_token(user.id, "test", std::move(scopes), std::nullopt, 0);
    write([&](auto executor, auto done) { names->add_token(made.record, deadline, executor, done); });
    const auto text = made.text.reveal();
    return "Bearer " + std::string(reinterpret_cast<const char*>(text.data()), text.size());
  }

  ApiOptions limits(std::chrono::milliseconds lookup, std::chrono::milliseconds write) const {
    ApiOptions options;
    options.lookup = lookup;
    options.write = write;
    // No test by a passing time has its body meet its limit first.
    if (lookup > std::chrono::minutes(1)) options.body = lookup;
    directory::ClusterValues values;
    values.public_url = "https://git.example.org";
    options.settings = [held = std::make_shared<const directory::ClusterValues>(values)] { return held; };
    options.readme_content = readme_content;
    return options;
  }

  // The same directory, each round of whose calls is recorded and takes `each`.
  std::shared_ptr<const directory::Directory> recorded(std::chrono::milliseconds each) {
    recorders.push_back(std::make_unique<ilmarinen::testing::RecordedRegisters>(registers(0), each));
    return std::make_shared<const directory::Directory>(*recorders.back(), recorders.back()->time(), names->space());
  }

  // The calls a round of a request made to the directory, by kind; its rounds, in order.
  using Rounds = std::vector<std::set<std::string>>;
  // Who asks is read first: the token, its user, and that user's name.
  static Rounds signed_in(const Rounds& then) {
    Rounds out{{"get token/"}, {"get user/"}, {"get owner-name/"}};
    out.insert(out.end(), then.begin(), then.end());
    return out;
  }

  // `ask`, by a service whose directory's rounds take `each` of the request's
  // limit: it makes `rounds`, and every call in them ends where the request does.
  Answer ask_within(std::chrono::milliseconds limit, std::chrono::milliseconds each, const Rounds& rounds, const std::function<Answer()>& ask) {
    stop_serving();
    serve_with(recorded(each), limits(limit, limit));
    const auto& recorder = *recorders.back();
    const auto ends = recorder.time().now() + limit;
    const auto answer = ask();
    EXPECT_EQ(recorder.rounds(), rounds);
    for (const auto& step : recorder.steps())
      EXPECT_EQ(step.ends(), ends) << step.what << " was given " << step.given.count() << " ms, "
                                   << std::chrono::duration_cast<std::chrono::milliseconds>(ends - step.began).count() << " ms before the limit";
    return answer;
  }

  // `ask`, once signed in, makes `then`, and is answered `status` with time for
  // it all; with the limit used up as its last step would begin, it is answered
  // 503 and that step is never begun. The last step is the last of `then`, or
  // one `beyond` the directory, which no recorder sees.
  void expect_one_limit(unsigned status, const Rounds& then, const std::function<Answer()>& ask, bool beyond = false) {
    const std::chrono::milliseconds limit = std::chrono::minutes(10);
    auto rounds = signed_in(then);
    const auto whole = ask_within(limit, std::chrono::milliseconds(100), rounds, ask);
    EXPECT_EQ(whole.status, status) << whole.body;
    if (!beyond) rounds.pop_back();
    const auto before = static_cast<int64_t>(rounds.size());
    const auto late = ask_within(limit, std::chrono::milliseconds((limit.count() + before - 1) / before), rounds, ask);
    EXPECT_EQ(late.status, 503u) << late.body;
    EXPECT_EQ(late.header("Retry-After"), "1");
  }

  // The copy census's page bounds, as a test sets them before serve().
  repo::CensusLimits census_limits;

  // The service on node 0, its shard spaces open unless told, beside any
  // routes `more` adds.
  void serve(bool open = true, std::function<void(dannan::http::Router&)> more = {}) { serve_with(names, limits(deadline, deadline), open, std::move(more)); }

  void serve_with(std::shared_ptr<const directory::Directory> directory, ApiOptions options, bool open = true,
                  std::function<void(dannan::http::Router&)> more = {}) {
    options.held = services.hold("api");
    api = ApiService::make(std::move(directory), world.io.get_executor(), options, dannan::status::ScopedLogger(log_sink, "api"), faults, damage, &wall);
    if (open) {
      auto& objects = stores.api(0).objects();
      api->serve_repositories(repositories.at(0), packs.at(0),
                              std::make_shared<const repo::CopyCensus>(
                                  repositories.at(0), packs.at(0),
                                  [&objects](const dagda::store::ObjectId& id, std::chrono::milliseconds wait, boost::asio::any_io_executor executor,
                                             std::function<void(repo::CopyCount)> done) { objects.copies(id, wait, std::move(executor), std::move(done)); },
                                  census_limits),
                              [this](const directory::RepoId& repo) { purges_asked.push_back(repo); });
      serve_node();
    }
    api->serve_owned([this] { return indexed; });
    dannan::http::Router router;
    api->route(router);
    if (more) more(router);
    if (git) git->route(router);
    dannan::http::ServerOptions server_options;
    server_options.time = &time;
    server = std::make_unique<dannan::http::Server>(world.io.get_executor(), std::move(server_options), std::move(router));
    dannan::listen::ListenerConfig config;
    config.name = "https";
    config.host = "127.0.0.1";
    listener = std::make_unique<dannan::listen::StreamListener>(world.io, config, &time);
    server->serve(*listener);
  }

  // Node 0's checks, over the shard spaces: the directory's is open on node 0 alone here.
  void serve_node() {
    std::vector<node::NamedSpace> spaces;
    for (const auto& id : repositories.at(0)->spaces()) spaces.push_back({"shard " + std::to_string(spaces.size()), id});
    auto& context = stores.api(0);
    auto peers = std::make_shared<const node::PeerCheck>(
        spaces,
        [&context](const dagda::heads::SpaceId& space, std::chrono::milliseconds wait, boost::asio::any_io_executor executor,
                   std::function<void(dagda::CaughtUp)> done) {
          context.heads().caught_up(space, dagda::heads::Freshness::fresh, wait, std::move(executor), std::move(done));
        },
        time);
    auto claims = std::make_shared<const repo::ControlClaims>(
        *stores.node(0).spaces(), std::make_shared<const repo::ShardOwner>(), repositories.at(0)->spaces(),
        [&context](std::vector<dagda::store::ObjectId> ids, dagda::contract::RetentionDot dot, std::chrono::milliseconds wait,
                   boost::asio::any_io_executor executor, std::function<void(dagda::ClaimEvidence)> done) {
          context.claims().retain(dagda::contract::RetentionClass::control, std::move(ids), dot, {}, wait, std::move(executor), std::move(done),
                                  dagda::Context::Claims::Scope::every_node);
        },
        [&context](const dagda::store::ObjectId& id) { return context.claims().retained(dagda::contract::RetentionClass::control, id); }, time,
        blocking.get_executor());
    auto refill =
        std::make_shared<const repo::Refill>(*stores.node(0).spaces(), std::make_shared<const repo::ShardOwner>(), repositories.at(0)->spaces(), packs.at(0),
                                             repo::LocalStore{[&context](const dagda::store::ObjectId& id) { return context.control().has(id); },
                                                              [&context](const dagda::store::ObjectId& id) { return context.control().ensure_local(id); }},
                                             repo::LocalStore{[&context](const dagda::store::ObjectId& id) { return context.objects().has(id); },
                                                              [&context](const dagda::store::ObjectId& id) { return context.objects().ensure_local(id); }},
                                             time, blocking.get_executor());
    api->serve_node(
        std::make_shared<const NodeChecks>(NodeChecks{nodes.id(0), std::move(spaces), std::move(peers), [this] { return owed; }, [this] { return figures; },
                                                      [this] { return maintenance; }, std::move(claims), std::move(refill), time}));
  }

  // Git's routes too, beside the API's as the daemon has them, once served.
  void with_git() {
    http::GitServiceOptions options;
    options.agent = "ilmarinen/test";
    options.spool = spool;
    options.lookup = deadline;
    options.held = services.hold("git");
    options.settings = git_settings;
    git = http::GitService::make(names, packs.at(0), world.io.get_executor(), blocking.get_executor(), options, dannan::status::ScopedLogger(log_sink, "http"),
                                 faults, damage, files, entropy, &wall);
    git->serve_repositories(repositories.at(0));
  }

  // One exchange over a connection of its own.
  Answer exchange(bhttp::verb method, const std::string& target, std::optional<std::string> authorization = std::nullopt,
                  std::optional<std::string> body = std::nullopt, std::string content_type = "application/json",
                  std::vector<std::pair<std::string, std::string>> fields = {}) {
    auto injected = listener->inject(world.io.get_executor());
    auto client = std::shared_ptr<dannan::listen::Carrier>(std::move(injected.client));
    auto request = std::make_shared<bhttp::request<bhttp::string_body>>(method, target, 11);
    request->set(bhttp::field::host, "git.example.org");
    if (authorization) request->set(bhttp::field::authorization, *authorization);
    for (const auto& [name, value] : fields) request->set(name, value);
    if (body) {
      request->set(bhttp::field::content_type, content_type);
      request->body() = *body;
    }
    request->prepare_payload();
    auto buffer = std::make_shared<boost::beast::flat_buffer>();
    auto parser = std::make_shared<bhttp::response_parser<bhttp::string_body>>();
    auto done = std::make_shared<std::optional<std::string>>();
    bhttp::async_write(*client, *request, [client, request, buffer, parser, done](boost::system::error_code error, size_t) {
      if (error) {
        *done = "write: " + error.message();
        return;
      }
      bhttp::async_read(*client, *buffer, *parser, [client, buffer, parser, done](boost::system::error_code failed, size_t) {
        *done = failed ? "read: " + failed.message() : std::string();
      });
    });
    if (!dagda::test::run_paced(world, [&] { return done->has_value(); })) {
      ADD_FAILURE() << method << " " << target << " never answered";
      return {};
    }
    if (!done->value().empty()) ADD_FAILURE() << method << " " << target << ": " << done->value();
    Answer out;
    const auto& response = parser->get();
    out.status = response.result_int();
    for (const auto& field : response) out.headers[std::string(field.name_string())] = std::string(field.value());
    out.body = response.body();
    return out;
  }

  Answer post(const std::string& target, std::optional<std::string> authorization, std::string body) {
    return exchange(bhttp::verb::post, target, std::move(authorization), std::move(body));
  }
  Answer get(const std::string& target, std::optional<std::string> authorization = std::nullopt) {
    return exchange(bhttp::verb::get, target, std::move(authorization));
  }

  // A user made through the API by root; its id.
  std::string api_user(const std::string& name) {
    const auto made = post("/api/v1/users", root_admin, R"({"name":")" + name + R"("})");
    EXPECT_EQ(made.status, 201u) << made.body;
    return made.status == 201 ? std::string(made.value().at("id").as_string()) : std::string();
  }
  // A token made through the API by root for user `id`; its Bearer field.
  std::string api_token(const std::string& id, const std::string& scopes) {
    const auto made = post("/api/v1/users/" + id + "/tokens", root_admin, R"({"name":"t","scopes":)" + scopes + "}");
    EXPECT_EQ(made.status, 201u) << made.body;
    return made.status == 201 ? "Bearer " + std::string(made.value().at("token").as_string()) : std::string();
  }

  // A repository named in the directory alone, which is all a list reads.
  directory::Repo make_repo(const directory::Owner& owner, const std::string& name, directory::Visibility visibility) {
    directory::Repo repo;
    repo.id = directory::RepoId::random();
    repo.owner = owner;
    repo.name = name;
    repo.visibility = visibility;
    write([&](auto executor, auto done) { names->create_repo(repo, deadline, executor, done); });
    return repo;
  }
  // A repository made through the API; its id.
  directory::RepoId api_repo(const std::string& authorization, const std::string& owner, const std::string& name, const std::string& visibility = "private") {
    const auto made = post("/api/v1/repos", authorization, R"({"owner":")" + owner + R"(","name":")" + name + R"(","visibility":")" + visibility + "\"}");
    EXPECT_EQ(made.status, 201u) << made.body;
    const auto id = made.status == 201 ? directory::RepoId::parse(std::string(made.value().at("id").as_string())) : std::nullopt;
    return id.value_or(directory::RepoId{});
  }
  static std::string path_of(const directory::RepoId& id) { return "/api/v1/repos/" + dannan::identity::to_string(id); }
  Answer patch(const std::string& target, std::optional<std::string> authorization, std::string body) {
    return exchange(bhttp::verb::patch, target, std::move(authorization), std::move(body));
  }
  Answer remove(const std::string& target, std::optional<std::string> authorization) {
    return exchange(bhttp::verb::delete_, target, std::move(authorization));
  }
  Answer put(const std::string& target, std::optional<std::string> authorization, std::string body) {
    return exchange(bhttp::verb::put, target, std::move(authorization), std::move(body));
  }
  // The cluster's settings as the directory holds them.
  std::map<std::string, directory::SettingValue> settings_held() {
    const auto read = call<directory::Found<std::map<std::string, directory::SettingValue>>>(
        world, [&](auto executor, auto done) { names->settings(deadline, executor, done); });
    if (!read || !read->finished) {
      ADD_FAILURE() << "the settings were not read: " << (read ? read->why : "never answered");
      return {};
    }
    return read->value.value_or(std::map<std::string, directory::SettingValue>{});
  }
  // Puts each ref in the repository, or takes it away.
  void set_refs(const directory::RepoId& id, const std::vector<std::string>& refs, bool there = true) {
    const auto null = git::ObjectId::null(git::ObjectFormat::sha1);
    std::array<uint8_t, 20> raw{};
    raw.fill(7);
    const auto one = *git::ObjectId::from_raw(git::ObjectFormat::sha1, raw);
    std::vector<repo::Operation> ops;
    for (const auto& ref : refs) ops.push_back(repo::UpdateRef{id, ref, there ? null : one, there ? one : null});
    const auto committed = commit(0, std::move(ops), true);
    ASSERT_TRUE(committed.done()) << committed.why;
  }
  // HEAD as git is served it.
  std::string head_of(const directory::RepoId& id) {
    const auto meta =
        call<repo::Found<repo::MetaSlot>>(world, [&](auto executor, auto done) { repositories.at(0)->meta(id, std::nullopt, deadline, executor, done); });
    if (!meta || !meta->value) return "(no meta)";
    const auto held = repo::values(*meta->value);
    return held.size() == 1 ? held.front().head : "(" + std::to_string(held.size()) + " values)";
  }
  // Each item's `member`, through every page from `target` on by its Link field.
  std::vector<std::string> listed(std::string target, const std::string& member, std::optional<std::string> authorization, size_t per_page = 100) {
    std::vector<std::string> out;
    target += "?per_page=" + std::to_string(per_page);
    for (int page = 0; page < 20; ++page) {
      const auto answer = get(target, authorization);
      EXPECT_EQ(answer.status, 200u) << target << ": " << answer.body;
      if (answer.status != 200) return out;
      const auto value = answer.value();
      if (!value.is_array()) {
        ADD_FAILURE() << target << " is no list: " << answer.body;
        return out;
      }
      EXPECT_LE(value.as_array().size(), per_page);
      for (const auto& item : value.as_array()) out.emplace_back(item.at(member).as_string());
      const auto link = answer.header("Link");
      if (link.empty()) return out;
      EXPECT_EQ(value.as_array().size(), per_page) << "only the last page is short";
      const std::string start = "<https://git.example.org", rest = ">; rel=\"next\"";
      if (link.rfind(start, 0) != 0 || link.size() < start.size() + rest.size() || link.substr(link.size() - rest.size()) != rest) {
        ADD_FAILURE() << "not a Link to the next page: " << link;
        return out;
      }
      target = link.substr(start.size(), link.size() - start.size() - rest.size());
    }
    ADD_FAILURE() << "the list never ended";
    return out;
  }

  FixedWall wall;
  // Declared before the service, which writes to both.
  std::shared_ptr<dannan::test::RecordingSink> log_sink = std::make_shared<dannan::test::RecordingSink>();
  std::atomic<uint64_t> faults{0};
  std::atomic<uint64_t> damage{0};
  // The most bytes of a README served with its content.
  uint64_t readme_content = 1024;
  // The repositories whose purge the service asked for.
  std::vector<directory::RepoId> purges_asked;
  // Whether every token made before this version is in its user's index.
  bool indexed = true;
  // What node 0 is told it could not maintain, and what it owes.
  repo::MaintenanceStanding maintenance;
  OwedCopies owed;
  node::Figures figures;
  std::shared_ptr<const directory::Directory> names;
  std::shared_ptr<ApiService> api;
  std::shared_ptr<http::GitService> git;
  // What with_git() hands the git service: git's values unless a case serves another snapshot.
  directory::CurrentValues git_settings = directory::default_values();
  std::unique_ptr<dannan::listen::StreamListener> listener;
  std::unique_ptr<dannan::http::Server> server;
  directory::User root;
  std::string root_admin;
  std::string root_write;
};

TEST_F(ApiServiceTest, TheOpenApiDocumentIsServedAsWrittenToAnyone) {
  serve();
  const auto answer = get("/api/v1/openapi.json");
  ASSERT_EQ(answer.status, 200u);
  EXPECT_EQ(answer.header("Content-Type"), "application/json");
  EXPECT_EQ(answer.body, openapi_document());
  const auto document = answer.value();
  EXPECT_EQ(document.at("openapi").as_string(), "3.1.0");
  for (const auto& path : document.at("paths").as_object()) EXPECT_TRUE(std::string_view(path.key()).starts_with("/api/v1/")) << path.key();
}

// The copy census's kinds as the document states them are those the census
// emits, counted and uncounted, so the two cannot drift apart.
TEST_F(ApiServiceTest, TheDocumentsCensusKindsAreThoseTheCensusEmits) {
  const auto parsed = json::parse(openapi_document());
  ASSERT_TRUE(parsed);
  const auto& copies = parsed->at("components").at("schemas").at("Copies").at("properties");
  const auto kinds = [](const json::value& list) {
    std::set<std::string> out;
    for (const auto& kind : list.at("items").at("properties").at("kind").at("enum").as_array()) out.insert(std::string(kind.as_string()));
    return out;
  };
  std::set<std::string> counted, uncounted;
  for (const auto kind : repo::stored_kinds) (repo::counted(kind) ? counted : uncounted).insert(std::string(repo::kind_name(kind)));
  EXPECT_EQ(kinds(copies.at("objects")), counted);
  EXPECT_EQ(kinds(copies.at("uncounted")), uncounted);
}

TEST_F(ApiServiceTest, AnAdministratorMakesAUserWhoseTokenMakesAndReadsItsRepository) {
  serve();
  const auto made = post("/api/v1/users", root_admin, R"({"name":"Ada","full_name":"Ada Lovelace","email":"ada@example.org"})");
  ASSERT_EQ(made.status, 201u) << made.body;
  const auto user = made.value();
  const std::string id(user.at("id").as_string());
  EXPECT_EQ(made.header("Location"), "/api/v1/users/" + id);
  EXPECT_EQ(user.at("name").as_string(), "Ada");
  EXPECT_FALSE(user.at("admin").as_bool());
  EXPECT_FALSE(user.at("needs_rename").as_bool());
  EXPECT_EQ(user.at("created_at").as_string(), "2027-01-15T08:00:00Z");

  const auto token = post("/api/v1/users/" + id + "/tokens", root_admin, R"({"name":"laptop","scopes":["repo:write"],"expires_at":"2027-06-01T00:00:00Z"})");
  ASSERT_EQ(token.status, 201u) << token.body;
  const auto shown = token.value();
  const std::string text(shown.at("token").as_string());
  ASSERT_TRUE(auth::parse_token(text));
  EXPECT_EQ(shown.at("user").as_string(), id);
  EXPECT_EQ(shown.at("expires_at").as_string(), "2027-06-01T00:00:00Z");
  const auto ada = "Bearer " + text;

  // The user sees itself with its token, and makes its repository.
  EXPECT_EQ(get("/api/v1/users/" + id, ada).status, 200u);
  const auto repo = post("/api/v1/repos", ada, R"({"owner":"ada","name":"engine","description":"the analytical one","default_branch":"trunk"})");
  ASSERT_EQ(repo.status, 201u) << repo.body;
  const auto record = repo.value();
  const std::string repo_id(record.at("id").as_string());
  EXPECT_EQ(record.at("full_name").as_string(), "Ada/engine");
  EXPECT_EQ(record.at("clone_url").as_string(), "https://git.example.org/Ada/engine.git");
  EXPECT_EQ(record.at("visibility").as_string(), "private");
  EXPECT_EQ(repo.header("Location"), "/api/v1/repos/" + repo_id);

  // Founded in its shard, HEAD at its default branch; named in the directory at its path.
  const auto parsed = directory::RepoId::parse(repo_id);
  ASSERT_TRUE(parsed);
  const auto meta =
      call<repo::Found<repo::MetaSlot>>(world, [&](auto executor, auto done) { repositories.at(0)->meta(*parsed, std::nullopt, deadline, executor, done); });
  ASSERT_TRUE(meta && meta->finished && meta->value) << (meta ? meta->why : "never answered");
  const auto at_path = call<directory::Found<directory::Entry<directory::Repo>>>(
      world, [&](auto executor, auto done) { names->repo_at_path("ada", "engine", deadline, executor, done); });
  ASSERT_TRUE(at_path && at_path->value);
  EXPECT_EQ(at_path->value->record.id, *parsed);

  const auto read = get("/api/v1/repos/" + repo_id, ada);
  ASSERT_EQ(read.status, 200u) << read.body;
  EXPECT_EQ(read.value().at("default_branch").as_string(), "trunk");
}

TEST_F(ApiServiceTest, ATokenReadsItsOwnUserAndIsToldItsScopes) {
  // As GitHub's `GET /user` and its X-OAuth-Scopes field, which `ilm auth
  // status` reads.
  serve();
  const auto ada = api_user("Ada");
  const auto both = api_token(ada, R"(["repo:read","repo:write"])");
  const auto read = get("/api/v1/user", both);
  ASSERT_EQ(read.status, 200u) << read.body;
  EXPECT_EQ(read.body, get("/api/v1/users/" + ada, both).body);
  EXPECT_EQ(read.value().at("name").as_string(), "Ada");
  EXPECT_EQ(read.header("X-OAuth-Scopes"), "repo:read, repo:write");
  EXPECT_EQ(get("/api/v1/user", root_admin).header("X-OAuth-Scopes"), "admin");
  EXPECT_EQ(get("/api/v1/user").status, 401u);
}

TEST_F(ApiServiceTest, OnlyAnAdministratorsAdminTokenMakesUsersAndTokens) {
  serve();
  const auto plain = make_user("plain");
  // `admin` on a user who is not an administrator gives nothing.
  const auto plain_admin = token_for(plain, {"admin"});
  for (const auto& who : {root_write, plain_admin}) {
    const auto answer = post("/api/v1/users", who, R"({"name":"eve"})");
    EXPECT_EQ(answer.status, 403u) << answer.body;
    EXPECT_EQ(answer.code(), "forbidden");
  }
  const auto own = post("/api/v1/users/" + dannan::identity::to_string(plain.id) + "/tokens", plain_admin, R"({"name":"t","scopes":["repo:read"]})");
  EXPECT_EQ(own.status, 403u) << own.body;

  const auto anonymous = post("/api/v1/users", std::nullopt, R"({"name":"eve"})");
  EXPECT_EQ(anonymous.status, 401u);
  EXPECT_EQ(anonymous.header("WWW-Authenticate"), "Bearer realm=\"Ilmarinen\"");
  EXPECT_EQ(anonymous.code(), "unauthenticated");
  const auto wrong = post("/api/v1/users", "Bearer ilm_00000000000000000000000000000000_AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", R"({"name":"eve"})");
  EXPECT_EQ(wrong.status, 401u);
  EXPECT_EQ(post("/api/v1/users", "Bearer nonsense", R"({"name":"eve"})").status, 401u);
}

TEST_F(ApiServiceTest, BodiesAreRefusedAsTheyAreWrong) {
  serve();
  const auto malformed = post("/api/v1/users", root_admin, "{");
  EXPECT_EQ(malformed.status, 400u);
  EXPECT_EQ(malformed.code(), "malformed");
  const auto invalid = post("/api/v1/users", root_admin, R"({"name":"ada","role":"x"})");
  EXPECT_EQ(invalid.status, 422u);
  EXPECT_EQ(invalid.code(), "invalid");
  const auto unsupported = exchange(bhttp::verb::post, "/api/v1/users", root_admin, std::string(R"({"name":"ada"})"), "text/plain");
  EXPECT_EQ(unsupported.status, 415u);
  EXPECT_EQ(unsupported.code(), "unsupported_media_type");
  EXPECT_EQ(exchange(bhttp::verb::post, "/api/v1/users", root_admin, std::string(R"({"name":"ada"})"), "Application/JSON; charset=utf-8").status, 201u);

  const auto taken = post("/api/v1/users", root_admin, R"({"name":"ADA"})");
  EXPECT_EQ(taken.status, 409u);
  EXPECT_EQ(taken.code(), "conflict");
}

TEST_F(ApiServiceTest, AdminIsGivenOnlyToAnAdministratorAndNoTokenIsMadeExpired) {
  serve();
  const auto id = api_user("ada");
  const auto admin = post("/api/v1/users/" + id + "/tokens", root_admin, R"({"name":"t","scopes":["admin"]})");
  EXPECT_EQ(admin.status, 422u) << admin.body;
  const auto expired = post("/api/v1/users/" + id + "/tokens", root_admin, R"({"name":"t","scopes":["repo:read"],"expires_at":"2020-01-01T00:00:00Z"})");
  EXPECT_EQ(expired.status, 422u) << expired.body;
  const auto nobody = post("/api/v1/users/" + std::string(32, '0') + "/tokens", root_admin, R"({"name":"t","scopes":["repo:read"]})");
  EXPECT_EQ(nobody.status, 404u);
  const auto other_admin = post("/api/v1/users/" + dannan::identity::to_string(root.id) + "/tokens", root_admin, R"({"name":"t","scopes":["admin"]})");
  EXPECT_EQ(other_admin.status, 201u) << other_admin.body;
}

TEST_F(ApiServiceTest, AUserSeesItselfAndNoOneElseAndRevokesItsToken) {
  serve();
  const auto ada = api_user("ada");
  const auto bob = api_user("bob");
  const auto ada_token = api_token(ada, R"(["repo:read"])");
  EXPECT_EQ(get("/api/v1/users/" + ada, ada_token).status, 200u);
  EXPECT_EQ(get("/api/v1/users/" + bob, ada_token).status, 404u);
  EXPECT_EQ(get("/api/v1/users/" + bob, root_admin).status, 200u);
  EXPECT_EQ(get("/api/v1/users/" + bob).status, 401u);
  EXPECT_EQ(get("/api/v1/users/NOT-AN-ID", root_admin).status, 404u);

  const auto parsed = auth::parse_token(ada_token.substr(7));
  ASSERT_TRUE(parsed);
  const auto token_id = dannan::identity::to_string(parsed->id);
  // Another user's token is not there to bob.
  const auto bob_token = api_token(bob, R"(["repo:read"])");
  EXPECT_EQ(exchange(bhttp::verb::delete_, "/api/v1/users/" + ada + "/tokens/" + token_id, bob_token).status, 404u);
  EXPECT_EQ(exchange(bhttp::verb::delete_, "/api/v1/users/" + bob + "/tokens/" + token_id, bob_token).status, 404u);
  const auto revoked = exchange(bhttp::verb::delete_, "/api/v1/users/" + ada + "/tokens/" + token_id, ada_token);
  EXPECT_EQ(revoked.status, 204u) << revoked.body;
  EXPECT_EQ(get("/api/v1/users/" + ada, ada_token).status, 401u);
}

TEST_F(ApiServiceTest, ARepositoryIsMadeByItsOwnerOrAnOwnerOfItsOrganisation) {
  serve();
  const auto ada = api_user("ada");
  const auto bob = api_user("bob");
  const auto ada_write = api_token(ada, R"(["repo:write"])");
  const auto ada_read = api_token(ada, R"(["repo:read"])");
  const auto bob_write = api_token(bob, R"(["repo:write"])");

  EXPECT_EQ(post("/api/v1/repos", ada_read, R"({"owner":"ada","name":"r"})").status, 403u);
  EXPECT_EQ(post("/api/v1/repos", bob_write, R"({"owner":"ada","name":"r"})").status, 403u);
  EXPECT_EQ(post("/api/v1/repos", ada_write, R"({"owner":"nobody","name":"r"})").status, 422u);
  EXPECT_EQ(post("/api/v1/repos", ada_write, R"({"owner":"ada","name":"r"})").status, 201u);
  const auto twice = post("/api/v1/repos", ada_write, R"({"owner":"ada","name":"R"})");
  EXPECT_EQ(twice.status, 409u) << twice.body;
  EXPECT_EQ(post("/api/v1/repos", root_admin, R"({"owner":"bob","name":"r"})").status, 201u);

  // An organisation ada owns and bob is a member of.
  directory::Org org;
  org.id = directory::OrgId::random();
  org.name = "forge";
  const auto ada_id = directory::UserId::parse(ada);
  const auto bob_id = directory::UserId::parse(bob);
  ASSERT_TRUE(ada_id && bob_id);
  ASSERT_TRUE(write([&](auto executor, auto done) { names->create_org(org, *ada_id, deadline, executor, done); }));
  ASSERT_TRUE(
      write([&](auto executor, auto done) { names->set_member(org.id, *bob_id, directory::Member{directory::OrgRole::member}, deadline, executor, done); }));
  EXPECT_EQ(post("/api/v1/repos", bob_write, R"({"owner":"forge","name":"r"})").status, 403u);
  const auto owned = post("/api/v1/repos", ada_write, R"({"owner":"forge","name":"r","visibility":"public"})");
  ASSERT_EQ(owned.status, 201u) << owned.body;
  EXPECT_EQ(owned.value().at("owner").at("kind").as_string(), "org");
  EXPECT_EQ(owned.value().at("full_name").as_string(), "forge/r");
}

TEST_F(ApiServiceTest, APrivateRepositoryIsHiddenAndAPublicOneIsReadByAnyone) {
  serve();
  const auto ada = api_user("ada");
  const auto bob = api_user("bob");
  const auto ada_write = api_token(ada, R"(["repo:write"])");
  const auto bob_read = api_token(bob, R"(["repo:read"])");
  const auto closed = post("/api/v1/repos", ada_write, R"({"owner":"ada","name":"closed"})");
  const auto open = post("/api/v1/repos", ada_write, R"({"owner":"ada","name":"open","visibility":"public"})");
  ASSERT_EQ(closed.status, 201u);
  ASSERT_EQ(open.status, 201u);
  const std::string closed_id(closed.value().at("id").as_string());
  const std::string open_id(open.value().at("id").as_string());

  EXPECT_EQ(get("/api/v1/repos/" + closed_id, bob_read).status, 404u);
  EXPECT_EQ(get("/api/v1/repos/" + closed_id).status, 401u);
  EXPECT_EQ(get("/api/v1/repos/" + closed_id, root_admin).status, 200u);
  EXPECT_EQ(get("/api/v1/repos/" + std::string(32, 'f'), bob_read).status, 404u);
  EXPECT_EQ(get("/api/v1/repos/" + open_id).status, 200u);
  EXPECT_EQ(get("/api/v1/repos/" + open_id, bob_read).status, 200u);
}

TEST_F(ApiServiceTest, ARepositoryIsReadByItsOwnerAndNameAsByItsId) {
  serve();
  const auto ada = api_user("Ada");
  const auto bob = api_user("bob");
  const auto ada_write = api_token(ada, R"(["repo:write"])");
  const auto bob_read = api_token(bob, R"(["repo:read"])");
  const auto closed = post("/api/v1/repos", ada_write, R"({"owner":"ada","name":"closed"})");
  ASSERT_EQ(closed.status, 201u) << closed.body;
  ASSERT_EQ(post("/api/v1/repos", ada_write, R"({"owner":"ada","name":"Open","visibility":"public"})").status, 201u);

  const auto read = get("/api/v1/repos/ada/closed", ada_write);
  ASSERT_EQ(read.status, 200u) << read.body;
  EXPECT_EQ(read.body, get("/api/v1/repos/" + std::string(closed.value().at("id").as_string()), ada_write).body);
  // A name is found in any case, and shown in its own.
  const auto open = get("/api/v1/repos/ADA/oPEN");
  ASSERT_EQ(open.status, 200u) << open.body;
  EXPECT_EQ(open.value().at("full_name").as_string(), "Ada/Open");

  // Hidden as it is by its id: what is private and what is absent answer alike.
  const auto hidden = get("/api/v1/repos/ada/closed", bob_read);
  const auto absent = get("/api/v1/repos/ada/absent", bob_read);
  EXPECT_EQ(hidden.status, 404u);
  EXPECT_EQ(absent.status, 404u);
  EXPECT_EQ(hidden.body, absent.body);
  EXPECT_EQ(get("/api/v1/repos/ada/closed").status, 401u);
  EXPECT_EQ(get("/api/v1/repos/nobody/closed").status, 401u);
  EXPECT_EQ(get("/api/v1/repos/nobody/closed", bob_read).status, 404u);
  EXPECT_EQ(get("/api/v1/repos/ada/closed", root_admin).status, 200u);
}

TEST_F(ApiServiceTest, ARepositoryNamedCopiesIsReachedByItsName) {
  // `/repos/{id}/copies` is the copy census: no name is lost to it, not even
  // under an owner whose name has an id's shape.
  serve();
  const std::string shaped(32, 'a');
  for (const std::string& owner : {std::string("ada"), shaped}) {
    const auto write = api_token(api_user(owner), R"(["repo:write"])");
    ASSERT_EQ(post("/api/v1/repos", write, R"({"owner":")" + owner + R"(","name":"copies","visibility":"public"})").status, 201u);
    for (const std::string& asking : {write, root_admin}) {
      const auto read = get("/api/v1/repos/" + owner + "/copies", asking);
      ASSERT_EQ(read.status, 200u) << owner << ": " << read.body;
      EXPECT_EQ(read.value().at("full_name").as_string(), owner + "/copies");
    }
    EXPECT_EQ(get("/api/v1/repos/" + owner + "/copies").status, 200u) << owner;
  }
}

// Changing and deleting (TODO/2026-12-14-ilm.md, "Changing and deleting a repository").
TEST_F(ApiServiceTest, AChangeReplacesWhatItNamesAndNothingElse) {
  serve();
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  const auto id = api_repo(ada_write, "ada", "engine");
  const auto before = get(path_of(id), ada_write);

  const auto same = patch(path_of(id), ada_write, "{}");
  EXPECT_EQ(same.status, 200u) << same.body;
  EXPECT_EQ(same.body, before.body);

  const auto described = patch(path_of(id), ada_write, R"({"description":"steam"})");
  ASSERT_EQ(described.status, 200u) << described.body;
  auto expected = before.value();
  expected.as_object()["description"] = "steam";
  EXPECT_EQ(described.value(), expected);

  // By its name as by its id, another name frees the old one, and what is answered is what is read.
  const auto renamed = patch("/api/v1/repos/ada/engine", ada_write, R"({"name":"Mill","visibility":"public"})");
  ASSERT_EQ(renamed.status, 200u) << renamed.body;
  EXPECT_EQ(renamed.value().at("id").as_string(), dannan::identity::to_string(id));
  EXPECT_EQ(renamed.value().at("full_name").as_string(), "ada/Mill");
  EXPECT_EQ(renamed.value().at("visibility").as_string(), "public");
  EXPECT_EQ(renamed.value().at("description").as_string(), "steam");
  EXPECT_EQ(get("/api/v1/repos/ada/mill").body, renamed.body);
  EXPECT_EQ(get("/api/v1/repos/ada/engine", ada_write).status, 404u);
  api_repo(ada_write, "ada", "engine");

  // Its own name in another case is no conflict.
  const auto cased = patch(path_of(id), ada_write, R"({"name":"mill"})");
  ASSERT_EQ(cased.status, 200u) << cased.body;
  EXPECT_EQ(cased.value().at("full_name").as_string(), "ada/mill");

  EXPECT_EQ(patch(path_of(id), ada_write, R"({"name":"x.git"})").status, 422u);
  EXPECT_EQ(patch(path_of(id), ada_write, "{").status, 400u);
  EXPECT_EQ(exchange(bhttp::verb::patch, path_of(id), ada_write, "{}", "text/plain").status, 415u);
  EXPECT_TRUE(purges_asked.empty());
}

TEST_F(ApiServiceTest, AnAdministratorChangesAUser) {
  serve();
  const auto id = api_user("ada");
  api_user("bob");
  const auto hers = api_token(id, R"(["repo:write"])");
  const auto path = "/api/v1/users/" + id;

  auto answer = patch(path, root_admin, R"({"name":"lovelace","full_name":"Ada Lovelace","email":"ada@example.org","admin":true})");
  ASSERT_EQ(answer.status, 200u) << answer.body;
  for (const auto& shown : {answer.value(), get(path, root_admin).value()}) {
    EXPECT_EQ(shown.at("id").as_string(), id);
    EXPECT_EQ(shown.at("name").as_string(), "lovelace");
    EXPECT_EQ(shown.at("full_name").as_string(), "Ada Lovelace");
    EXPECT_EQ(shown.at("email").as_string(), "ada@example.org");
    EXPECT_TRUE(shown.at("admin").as_bool());
    EXPECT_EQ(shown.at("state").as_string(), "active");
    EXPECT_FALSE(shown.at("needs_rename").as_bool());
  }
  // What is not named is kept.
  answer = patch(path, root_admin, R"({"admin":false})");
  ASSERT_EQ(answer.status, 200u) << answer.body;
  EXPECT_FALSE(answer.value().at("admin").as_bool());
  EXPECT_EQ(answer.value().at("full_name").as_string(), "Ada Lovelace");
  EXPECT_EQ(patch(path, root_admin, "{}").status, 200u);

  // A name that is taken changes nothing named beside it.
  answer = patch(path, root_admin, R"({"name":"bob","email":"other@example.org"})");
  EXPECT_EQ(answer.status, 409u);
  EXPECT_EQ(answer.code(), "conflict");
  EXPECT_EQ(get(path, root_admin).value().at("email").as_string(), "ada@example.org");

  // Her own token sees her and changes nothing; another's does not see her.
  EXPECT_EQ(patch(path, hers, R"({"full_name":"x"})").status, 403u);
  EXPECT_EQ(patch("/api/v1/users/" + dannan::identity::to_string(root.id), hers, R"({"full_name":"x"})").status, 404u);
  EXPECT_EQ(patch(path, std::nullopt, "{}").status, 401u);
  EXPECT_EQ(patch("/api/v1/users/" + std::string(32, '0'), root_admin, "{}").status, 404u);
  EXPECT_EQ(patch(path, root_admin, R"({"name":"not a name"})").status, 422u);
  EXPECT_EQ(patch(path, root_admin, R"({"id":"x"})").status, 422u);

  // Suspended, her token signs in no more, until she is active again.
  ASSERT_EQ(patch(path, root_admin, R"({"state":"suspended"})").status, 200u);
  EXPECT_EQ(get("/api/v1/user", hers).status, 401u);
  ASSERT_EQ(patch(path, root_admin, R"({"state":"active"})").status, 200u);
  EXPECT_EQ(get("/api/v1/user", hers).status, 200u);
}

TEST_F(ApiServiceTest, AnAdministratorDoesNotUndoThemselves) {
  serve();
  const auto path = "/api/v1/users/" + dannan::identity::to_string(root.id);
  for (const char* body : {R"({"admin":false})", R"({"state":"suspended"})"}) {
    const auto answer = patch(path, root_admin, body);
    EXPECT_EQ(answer.status, 422u) << body;
    EXPECT_EQ(answer.code(), "invalid");
  }
  EXPECT_EQ(remove(path, root_admin).status, 422u);
  EXPECT_EQ(patch(path, root_admin, R"({"admin":true,"state":"active","full_name":"Root"})").status, 200u);
  EXPECT_EQ(get(path, root_admin).status, 200u);
}

TEST_F(ApiServiceTest, AUserIsDeletedOnceItOwnsNoRepository) {
  serve();
  const auto id = api_user("ada");
  const auto hers = api_token(id, R"(["repo:write"])");
  const auto path = "/api/v1/users/" + id;
  const auto repo = api_repo(hers, "ada", "engine");

  EXPECT_EQ(remove(path, hers).status, 403u);
  auto answer = remove(path, root_admin);
  EXPECT_EQ(answer.status, 409u);
  EXPECT_EQ(answer.code(), "conflict");
  EXPECT_EQ(get("/api/v1/user", hers).status, 200u);

  ASSERT_EQ(remove(path_of(repo), hers).status, 204u);
  // What she holds is not known whole until the index is.
  indexed = false;
  EXPECT_EQ(remove(path, root_admin).status, 503u);
  indexed = true;
  answer = remove(path, root_admin);
  ASSERT_EQ(answer.status, 204u) << answer.body;
  EXPECT_EQ(get(path, root_admin).status, 404u);
  EXPECT_EQ(get("/api/v1/user", hers).status, 401u);
  EXPECT_EQ(remove(path, root_admin).status, 404u);
  EXPECT_FALSE(api_user("ada").empty()) << "her name is free";
}

TEST_F(ApiServiceTest, AUsersTokensAreListedWithoutTheirText) {
  serve();
  const auto id = api_user("ada");
  const auto other = api_user("bob");
  std::vector<std::string> made;
  std::string hers;
  for (int i = 0; i < 3; ++i) {
    const auto answer = post("/api/v1/users/" + id + "/tokens", root_admin, R"({"name":"t","scopes":["repo:read"]})");
    ASSERT_EQ(answer.status, 201u);
    made.emplace_back(answer.value().at("id").as_string());
    hers = std::string(answer.value().at("token").as_string());
  }
  std::sort(made.begin(), made.end());
  const auto path = "/api/v1/users/" + id + "/tokens";
  EXPECT_EQ(listed(path, "id", root_admin, 2), made);
  EXPECT_EQ(listed(path, "id", "Bearer " + hers), made);
  const auto answer = get(path, root_admin);
  EXPECT_EQ(answer.body.find(hers), std::string::npos);
  const auto shown = answer.value();
  for (const auto& each : shown.as_array()) EXPECT_FALSE(each.as_object().contains("token"));

  EXPECT_EQ(get("/api/v1/users/" + other + "/tokens", "Bearer " + hers).status, 404u);
  EXPECT_EQ(get("/api/v1/users/" + std::string(32, '0') + "/tokens", root_admin).status, 404u);
  EXPECT_EQ(get(path).status, 401u);
  EXPECT_EQ(get(path + "?after=x", root_admin).status, 422u);
  // A list that may leave a token out is not given.
  indexed = false;
  EXPECT_EQ(get(path, root_admin).status, 503u);
  indexed = true;
  ASSERT_EQ(remove(path + "/" + made[1], root_admin).status, 204u);
  EXPECT_EQ(listed(path, "id", root_admin), (std::vector<std::string>{made[0], made[2]}));
}

TEST_F(ApiServiceTest, ANameAlreadyTakenChangesNothing) {
  serve();
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  const auto id = api_repo(ada_write, "ada", "engine");
  api_repo(ada_write, "ada", "mill");
  set_refs(id, {"refs/heads/main", "refs/heads/trunk"});
  const auto before = get(path_of(id), ada_write);
  const auto taken = patch(path_of(id), ada_write, R"({"name":"MILL","description":"d","default_branch":"trunk"})");
  EXPECT_EQ(taken.status, 409u) << taken.body;
  EXPECT_EQ(taken.value().at("error").at("message").as_string(), "the owner already has a repository named MILL");
  EXPECT_EQ(get(path_of(id), ada_write).body, before.body);
  EXPECT_EQ(head_of(id), "refs/heads/main");
}

TEST_F(ApiServiceTest, ADefaultBranchIsHeadAndMustBeThere) {
  serve();
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  const auto id = api_repo(ada_write, "ada", "engine");

  // With no refs HEAD names the branch the first push will make; a deleted ref is none.
  for (const std::string branch : {"first", "second"}) {
    const auto unborn = patch(path_of(id), ada_write, R"({"default_branch":")" + branch + "\"}");
    ASSERT_EQ(unborn.status, 200u) << unborn.body;
    EXPECT_EQ(unborn.value().at("default_branch").as_string(), branch);
    EXPECT_EQ(head_of(id), "refs/heads/" + branch);
    if (branch == "second") break;
    set_refs(id, {"refs/heads/gone"});
    set_refs(id, {"refs/heads/gone"}, false);
  }

  set_refs(id, {"refs/heads/second", "refs/heads/trunk", "refs/tags/v1"});
  const auto before = get(path_of(id), ada_write);
  for (const std::string branch : {"absent", "gone", "v1"}) {
    const auto refused = patch(path_of(id), ada_write, R"({"description":"d","default_branch":")" + branch + "\"}");
    EXPECT_EQ(refused.status, 422u) << refused.body;
    EXPECT_EQ(refused.value().at("error").at("message").as_string(), "default_branch names no branch of the repository");
    EXPECT_EQ(get(path_of(id), ada_write).body, before.body) << branch;
    EXPECT_EQ(head_of(id), "refs/heads/second");
  }

  const auto moved = patch(path_of(id), ada_write, R"({"default_branch":"trunk"})");
  ASSERT_EQ(moved.status, 200u) << moved.body;
  EXPECT_EQ(head_of(id), "refs/heads/trunk");
}

TEST_F(ApiServiceTest, AChangeThatStoppedBeforeItsShardIsFinishedByTheSameChange) {
  serve();
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  const auto id = api_repo(ada_write, "ada", "engine");
  set_refs(id, {"refs/heads/main", "refs/heads/trunk"});
  const auto read =
      call<directory::Found<directory::Named<directory::Repo>>>(world, [&](auto executor, auto done) { names->named_repo(id, deadline, executor, done); });
  ASSERT_TRUE(read && read->value);
  auto record = read->value->entry.record;
  record.default_branch = "trunk";
  ASSERT_TRUE(write([&](auto executor, auto done) { names->update_repo(*read->value, record, deadline, executor, done); }));
  ASSERT_EQ(head_of(id), "refs/heads/main");
  EXPECT_EQ(patch(path_of(id), ada_write, R"({"default_branch":"trunk"})").status, 200u);
  EXPECT_EQ(head_of(id), "refs/heads/trunk");
}

TEST_F(ApiServiceTest, ARepositoryIsChangedAndDeletedByThoseWhoAdministerIt) {
  serve();
  const auto ada = api_user("ada");
  const auto bob = api_user("bob");
  const auto ada_write = api_token(ada, R"(["repo:write"])");
  const auto ada_read = api_token(ada, R"(["repo:read"])");
  const auto bob_write = api_token(bob, R"(["repo:write"])");
  const auto bob_id = directory::UserId::parse(bob);
  ASSERT_TRUE(bob_id);
  const auto closed = api_repo(ada_write, "ada", "closed");
  const auto open = api_repo(ada_write, "ada", "open", "public");
  const std::string change = R"({"description":"d"})";

  const auto refused = [&](const directory::RepoId& id, const std::optional<std::string>& authorization, unsigned status) {
    EXPECT_EQ(patch(path_of(id), authorization, change).status, status);
    EXPECT_EQ(remove(path_of(id), authorization).status, status);
  };
  refused(closed, std::nullopt, 401);
  refused(open, std::nullopt, 401);
  refused(closed, bob_write, 404);
  refused(open, bob_write, 403);
  refused(closed, ada_read, 403);
  // An administrator acts with an admin token alone.
  refused(closed, root_write, 403);
  refused(directory::RepoId::random(), root_admin, 404);
  EXPECT_EQ(patch("/api/v1/repos/not-an-id", ada_write, change).status, 404u);
  EXPECT_EQ(remove("/api/v1/repos/ada/absent", ada_write).status, 404u);

  const auto give = [&](directory::AccessLevel level) {
    return write([&](auto executor, auto done) { names->set_access(closed, *bob_id, {level}, deadline, executor, done); });
  };
  ASSERT_TRUE(give(directory::AccessLevel::write));
  refused(closed, bob_write, 403);
  EXPECT_TRUE(purges_asked.empty());
  ASSERT_TRUE(give(directory::AccessLevel::admin));
  EXPECT_EQ(patch(path_of(closed), bob_write, change).status, 200u);
  EXPECT_EQ(remove(path_of(closed), bob_write).status, 204u);
  EXPECT_EQ(patch(path_of(open), root_admin, change).status, 200u);
  EXPECT_EQ(remove(path_of(open), root_admin).status, 204u);

  // An organisation's: its owners, not its members.
  directory::Org org;
  org.id = directory::OrgId::random();
  org.name = "forge";
  const auto ada_id = directory::UserId::parse(ada);
  ASSERT_TRUE(ada_id);
  ASSERT_TRUE(write([&](auto executor, auto done) { names->create_org(org, *ada_id, deadline, executor, done); }));
  ASSERT_TRUE(
      write([&](auto executor, auto done) { names->set_member(org.id, *bob_id, directory::Member{directory::OrgRole::member}, deadline, executor, done); }));
  const auto shared = api_repo(ada_write, "forge", "shared");
  refused(shared, bob_write, 403);
  EXPECT_EQ(patch(path_of(shared), ada_write, change).status, 200u);
  EXPECT_EQ(remove(path_of(shared), ada_write).status, 204u);
}

TEST_F(ApiServiceTest, ADeletedRepositoryIsGoneItsNameFreeAndItsPurgeAskedFor) {
  serve();
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  const auto by_id = api_repo(ada_write, "ada", "engine");
  const auto by_name = api_repo(ada_write, "ada", "mill");
  const auto gone = remove(path_of(by_id), ada_write);
  EXPECT_EQ(gone.status, 204u) << gone.body;
  EXPECT_TRUE(gone.body.empty());
  EXPECT_EQ(remove("/api/v1/repos/ada/MILL", ada_write).status, 204u);
  EXPECT_EQ(purges_asked, (std::vector<directory::RepoId>{by_id, by_name}));
  for (const auto& id : {by_id, by_name}) {
    EXPECT_EQ(get(path_of(id), ada_write).status, 404u);
    EXPECT_EQ(remove(path_of(id), ada_write).status, 404u);
    const auto marker = call<directory::Found<directory::Entry<directory::DeletedRepo>>>(
        world, [&](auto executor, auto done) { names->deleted_repo(id, deadline, executor, done); });
    ASSERT_TRUE(marker && marker->value);
    EXPECT_EQ(marker->value->record.deleted_ns, int64_t{1'800'000'000'000} * 1'000'000);
  }
  EXPECT_EQ(purges_asked.size(), 2u);
  EXPECT_NE(api_repo(ada_write, "ada", "engine"), by_id);
}

// A record and name a split brings back beside the marker: until the purge,
// no one may read, change or delete the repository by its id or path.
TEST_F(ApiServiceTest, ARepositoryBroughtBackBesideItsMarkerIs404) {
  serve();
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  const auto id = api_repo(ada_write, "ada", "engine");
  const auto read =
      call<directory::Found<directory::Named<directory::Repo>>>(world, [&](auto executor, auto done) { names->named_repo(id, deadline, executor, done); });
  ASSERT_TRUE(read && read->value);
  const auto record = read->value->entry.record;
  ASSERT_EQ(remove(path_of(id), ada_write).status, 204u);
  const auto back = call<dagda::RegisterEvidence>(world, [&](auto executor, auto done) {
    stores.api(0).registers().commit(
        names->space(),
        {dagda::heads::RegisterOp::put(directory::repo_key(id), directory::encode(record)),
         dagda::heads::RegisterOp::put(directory::repo_name_key(record.owner, record.name), directory::encode(directory::RepoName{id}))},
        deadline, executor, done);
  });
  ASSERT_TRUE(back && back->mutation.finished) << (back ? back->mutation.why : "never answered");
  EXPECT_EQ(patch(path_of(id), ada_write, R"({"description":"d"})").status, 404u);
  EXPECT_EQ(get(path_of(id), ada_write).status, 404u);
  EXPECT_EQ(get("/api/v1/repos/ada/engine", ada_write).status, 404u);
  EXPECT_EQ(remove(path_of(id), ada_write).status, 404u);
  EXPECT_EQ(purges_asked, std::vector<directory::RepoId>{id});
}

TEST_F(ApiServiceTest, UntilTheShardSpacesAreOpenADefaultBranchIs503AndChangesNothing) {
  serve(false);
  const auto ada = make_user("ada");
  const auto ada_write = token_for(ada, {"repo:write"});
  const auto repo = make_repo(directory::Owner::of(ada.id), "engine", directory::Visibility::private_);
  const auto before = get(path_of(repo.id), ada_write);
  ASSERT_EQ(before.status, 200u) << before.body;
  const auto answer = patch(path_of(repo.id), ada_write, R"({"description":"d","default_branch":"trunk"})");
  EXPECT_EQ(answer.status, 503u) << answer.body;
  EXPECT_EQ(answer.header("Retry-After"), "1");
  EXPECT_EQ(get(path_of(repo.id), ada_write).body, before.body);
  // What needs the directory alone is done; a purge is the node's, when it opens them.
  EXPECT_EQ(patch(path_of(repo.id), ada_write, R"({"description":"d"})").status, 200u);
  EXPECT_EQ(remove(path_of(repo.id), ada_write).status, 204u);
}

// Commits made here and stored in one pack, each with one file.
struct ReadmeCommits {
  std::vector<std::pair<git::ObjectType, std::string>> objects;

  git::ObjectId add(git::ObjectType type, const std::string& content) {
    objects.emplace_back(type, content);
    return git::object_id(git::ObjectFormat::sha1, type, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(content.data()), content.size()));
  }
  git::ObjectId commit_naming(const std::string& name, const git::ObjectId& blob) {
    const auto tree = add(git::ObjectType::tree, repo::testing::StoredRepository::entry("100644", name, blob));
    return add(git::ObjectType::commit, repo::testing::StoredRepository::commit(tree, std::nullopt, 1700000000));
  }
  git::ObjectId commit(const std::string& name, const std::string& content) { return commit_naming(name, add(git::ObjectType::blob, content)); }
  std::vector<uint8_t> pack() const {
    std::vector<uint8_t> out;
    git::PackWriter writer(git::ObjectFormat::sha1, static_cast<uint32_t>(objects.size()),
                           [&](std::span<const uint8_t> b) { out.insert(out.end(), b.begin(), b.end()); });
    for (const auto& [type, content] : objects)
      writer.add_object(type, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(content.data()), content.size()));
    writer.finish();
    return out;
  }
};

class ApiReadmeTest : public ApiServiceTest {
 protected:
  // Stores `made` in repository `id`, its refs as given.
  void push(const directory::RepoId& id, const ReadmeCommits& made, const std::vector<std::pair<std::string, git::ObjectId>>& refs) {
    const auto pack = store_pack(0, id, made.pack());
    ASSERT_TRUE(pack);
    std::vector<repo::Operation> ops{*pack};
    for (const auto& [name, to] : refs) ops.push_back(repo::UpdateRef{id, name, git::ObjectId::null(git::ObjectFormat::sha1), to});
    const auto pushed = commit(0, std::move(ops), true);
    ASSERT_TRUE(pushed.done()) << pushed.why;
  }
  static std::string readme(const std::string& path, const std::string& ref = {}) {
    return "/api/v1/repos/" + path + "/readme" + (ref.empty() ? "" : "?ref=" + ref);
  }
};

TEST_F(ApiReadmeTest, IsTheDefaultBranchsAsGitHubAnswersIt) {
  serve();
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  const auto id = api_repo(ada_write, "ada", "engine", "public");
  ReadmeCommits made;
  const auto text = made.add(git::ObjectType::blob, "# Engine\n");
  const auto main = made.commit_naming("ReadMe.md", text);
  push(id, made, {{"refs/heads/main", main}});
  const auto answer = get(readme("Ada/ENGINE"));
  ASSERT_EQ(answer.status, 200u) << answer.body;
  EXPECT_EQ(answer.value(), (json::value{{"type", "file"},
                                         {"name", "ReadMe.md"},
                                         {"path", "ReadMe.md"},
                                         {"sha", text.hex()},
                                         {"size", 9},
                                         {"encoding", "base64"},
                                         {"content", "IyBFbmdpbmUK"}}));
}

TEST_F(ApiReadmeTest, IsReadAtABranchATagOrAnObject) {
  serve();
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  const auto id = api_repo(ada_write, "ada", "engine", "public");
  ReadmeCommits made;
  const auto main = made.commit("README", "main");
  const auto dev = made.commit("README.dev", "dev");
  const auto old = made.commit("README.old", "old");
  const auto none = made.commit("a", "none");
  const auto tag =
      made.add(git::ObjectType::tag, "object " + old.hex() + "\ntype commit\ntag v1\ntagger A U Thor <author@example.com> 1700000300 +0000\n\nt\n");
  push(id, made,
       {{"refs/heads/main", main},
        {"refs/heads/fix/dev", dev},
        {"refs/heads/both", dev},
        {"refs/heads/bare", none},
        {"refs/tags/v1", tag},
        {"refs/tags/both", old}});
  const auto path_at = [&](const std::string& ref) {
    const auto answer = get(readme("ada/engine", ref));
    return answer.status == 200 ? std::string(answer.value().at("path").as_string()) : std::to_string(answer.status) + " " + answer.code();
  };
  EXPECT_EQ(path_at(""), "README");
  EXPECT_EQ(path_at("fix/dev"), "README.dev");
  EXPECT_EQ(path_at("fix%2Fdev"), "README.dev");
  EXPECT_EQ(path_at("refs/heads/fix/dev"), "README.dev");
  EXPECT_EQ(path_at("v1"), "README.old");
  EXPECT_EQ(path_at("refs/tags/both"), "README.old");
  EXPECT_EQ(path_at("both"), "README.dev") << "a branch before a tag";
  EXPECT_EQ(path_at(old.hex()), "README.old");
  EXPECT_EQ(path_at("bare"), "404 not_found");
  EXPECT_EQ(path_at("gone"), "404 not_found");
  EXPECT_EQ(path_at(std::string(40, 'f')), "404 not_found");
  // The two are told apart by what they say, which `ilm repo view` reads.
  const auto said_at = [&](const std::string& ref) { return get(readme("ada/engine", ref)).value().at("error").at("message").as_string(); };
  EXPECT_EQ(said_at("bare"), "README not found");
  EXPECT_EQ(said_at("gone"), "ref not found");
  EXPECT_EQ(path_at("v1&ref=both"), "422 invalid");
  EXPECT_EQ(get("/api/v1/repos/ada/engine/readme?ref=").status, 422u);
  EXPECT_EQ(damage.load(), 0u);
}

TEST_F(ApiReadmeTest, IsForWhoeverMayReadTheRepository) {
  serve();
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  const auto bob_write = api_token(api_user("bob"), R"(["repo:write"])");
  const auto id = api_repo(ada_write, "ada", "engine");
  // Nothing pushed: no README yet.
  EXPECT_EQ(get(readme("ada/engine"), ada_write).status, 404u);
  ReadmeCommits made;
  const auto main = made.commit("README", "x");
  push(id, made, {{"refs/heads/main", main}});
  EXPECT_EQ(get(readme("ada/engine"), ada_write).status, 200u);
  EXPECT_EQ(get(readme("ada/engine"), root_admin).status, 200u);
  EXPECT_EQ(get(readme("ada/engine"), bob_write).status, 404u);
  EXPECT_EQ(get(readme("ada/engine")).status, 401u);
  EXPECT_EQ(get(readme("ada/gone"), ada_write).status, 404u);
  EXPECT_EQ(get(readme("ada/gone")).status, 401u);
}

TEST_F(ApiReadmeTest, PastTheBoundItsContentIsLeftOut) {
  readme_content = 4;
  serve();
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  const auto id = api_repo(ada_write, "ada", "engine", "public");
  ReadmeCommits made;
  const auto at = made.commit("README", "four");
  const auto past = made.commit("README", "fives");
  push(id, made, {{"refs/heads/main", at}, {"refs/heads/past", past}});
  const auto whole = get(readme("ada/engine")).value();
  EXPECT_EQ(whole.at("encoding").as_string(), "base64");
  EXPECT_EQ(whole.at("content").as_string(), "Zm91cg==");
  const auto answer = get(readme("ada/engine", "past"));
  ASSERT_EQ(answer.status, 200u) << answer.body;
  const auto left = answer.value();
  EXPECT_EQ(left.at("encoding").as_string(), "none");
  EXPECT_EQ(left.at("content").as_string(), "");
  EXPECT_EQ(left.at("size").to_number<int64_t>(), 5);
}

TEST_F(ApiReadmeTest, AMissingStoredObjectIsDamageAndTheNextRequestIsServed) {
  serve();
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  const auto id = api_repo(ada_write, "ada", "engine", "public");
  ReadmeCommits made;
  const auto main = made.commit("README", "x");
  std::array<uint8_t, 20> raw{};
  raw.fill(7);
  const auto broken = made.commit_naming("README", *git::ObjectId::from_raw(git::ObjectFormat::sha1, raw));
  push(id, made, {{"refs/heads/main", main}, {"refs/heads/broken", broken}});
  const auto answer = get(readme("ada/engine", "broken"));
  EXPECT_EQ(answer.status, 500u) << answer.body;
  EXPECT_EQ(answer.code(), "damaged");
  EXPECT_EQ(damage.load(), 1u);
  EXPECT_EQ(faults.load(), 0u);
  EXPECT_EQ(get(readme("ada/engine")).status, 200u);
}

TEST_F(ApiReadmeTest, UntilTheShardSpacesAreOpenIs503) {
  serve(false);
  const auto ada = make_user("ada");
  make_repo(directory::Owner::of(ada.id), "engine", directory::Visibility::public_);
  const auto answer = get(readme("ada/engine"));
  EXPECT_EQ(answer.status, 503u) << answer.body;
  EXPECT_EQ(answer.header("Retry-After"), "1");
}

TEST_F(ApiServiceTest, ARepositorysCopyCensusIsAnAdministratorsOnly) {
  serve();
  const auto ada = api_user("ada");
  const auto ada_write = api_token(ada, R"(["repo:write"])");
  const auto made = post("/api/v1/repos", ada_write, R"({"owner":"ada","name":"counted"})");
  ASSERT_EQ(made.status, 201u) << made.body;
  const std::string id(made.value().at("id").as_string());
  const auto repo = directory::RepoId::parse(id);
  ASSERT_TRUE(repo);
  repo::testing::StoredRepository r;
  const auto pack = store_pack(0, *repo, r.pack);
  ASSERT_TRUE(pack);
  const auto pushed = commit(0, {*pack, repo::UpdateRef{*repo, "refs/heads/main", git::ObjectId::null(git::ObjectFormat::sha1), r.c3}}, true);
  ASSERT_TRUE(pushed.done()) << pushed.why;
  std::set<std::string> named;
  for (const auto& extent : pack->extents) named.insert(dagda::store::to_string(extent));

  Answer answer;
  for (int attempt = 0; attempt < 100; ++attempt) {
    answer = get("/api/v1/repos/" + id + "/copies", root_admin);
    ASSERT_EQ(answer.status, 200u) << answer.body;
    if (answer.value().at("short").to_number<int64_t>() == 0) break;
    dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
  }
  const auto census = answer.value();
  EXPECT_EQ(census.at("repository").as_string(), id);
  EXPECT_TRUE(census.at("complete").as_bool());
  EXPECT_EQ(census.at("short").to_number<int64_t>(), 0);
  std::set<std::string> listed;
  for (const auto& object : census.at("objects").as_array()) {
    listed.insert(std::string(object.at("id").as_string()));
    const std::string kind(object.at("kind").as_string());
    EXPECT_EQ(kind, "pack_piece");
    EXPECT_GT(object.at("wanted").to_number<int64_t>(), 0);
    EXPECT_EQ(object.at("held").to_number<int64_t>(), object.at("wanted").to_number<int64_t>());
    EXPECT_EQ(static_cast<int64_t>(object.at("holders").as_array().size()), object.at("held").to_number<int64_t>());
    EXPECT_TRUE(object.at("unanswered").as_array().empty());
    EXPECT_TRUE(object.at("absent").is_array());
    EXPECT_TRUE(object.at("owed").is_bool());
  }
  EXPECT_EQ(listed, named);
  const auto& uncounted = census.at("uncounted").as_array();
  ASSERT_EQ(uncounted.size(), 1u);
  EXPECT_EQ(uncounted.front().at("id").as_string(), dagda::store::to_string(pack->pack));
  EXPECT_EQ(uncounted.front().at("kind").as_string(), "pack_index");

  EXPECT_EQ(get("/api/v1/repos/" + id + "/copies", ada_write).status, 404u);
  EXPECT_EQ(get("/api/v1/repos/" + id + "/copies", root_write).status, 404u);
  EXPECT_EQ(get("/api/v1/repos/" + id + "/copies").status, 401u);
  EXPECT_EQ(get("/api/v1/repos/" + std::string(32, 'f') + "/copies", root_admin).status, 404u);
  EXPECT_EQ(get("/api/v1/repos/not-an-id/copies", root_admin).status, 404u);
}

TEST_F(ApiServiceTest, ACopyCensusComesInPagesEachNamingTheNext) {
  // docs/api.md, the copy census: a page holds at most the census's bound;
  // its body names the next page's cursor (`next`, null at the end), the
  // head it read and the counts left unknown, and a Link field of rel
  // "next" carries the cursor; asked with ?after= that cursor, the route
  // answers the following page, so following `next` lists every object
  // once. A cursor that does not parse, or is given twice, is 422.
  census_limits.max_objects = 2;
  serve();
  const auto ada = api_user("ada");
  const auto ada_write = api_token(ada, R"(["repo:write"])");
  const auto made = post("/api/v1/repos", ada_write, R"({"owner":"ada","name":"paged"})");
  ASSERT_EQ(made.status, 201u) << made.body;
  const std::string id(made.value().at("id").as_string());
  const auto repo = directory::RepoId::parse(id);
  ASSERT_TRUE(repo);
  repo::testing::StoredRepository r;
  const auto pack = store_pack(0, *repo, r.pack);
  ASSERT_TRUE(pack);
  const auto pushed = commit(0, {*pack, repo::UpdateRef{*repo, "refs/heads/main", git::ObjectId::null(git::ObjectFormat::sha1), r.c3}}, true);
  ASSERT_TRUE(pushed.done()) << pushed.why;
  std::multiset<std::string> want;
  for (const auto& extent : pack->extents) want.insert(dagda::store::to_string(extent));
  want.insert(dagda::store::to_string(pack->pack));
  ASSERT_GT(want.size(), 2u) << "the pack must need more than one page";

  const std::string path = "/api/v1/repos/" + id + "/copies";
  std::multiset<std::string> listed;
  std::optional<std::string> after;
  size_t pages = 0;
  for (; pages < 100; ++pages) {
    const auto answer = get(after ? path + "?after=" + *after : path, root_admin);
    ASSERT_EQ(answer.status, 200u) << answer.body;
    const auto body = answer.value();
    const auto& page = body.as_object();
    ASSERT_TRUE(page.contains("next") && page.contains("head") && page.contains("unknown")) << answer.body;
    EXPECT_TRUE(page.at("head").at("generation").is_number()) << answer.body;
    EXPECT_FALSE(page.at("head").at("hash").as_string().empty()) << answer.body;
    EXPECT_TRUE(page.at("unknown").as_array().empty()) << answer.body;
    const auto& objects = page.at("objects").as_array();
    const auto& uncounted = page.at("uncounted").as_array();
    EXPECT_LE(objects.size() + uncounted.size(), 2u) << answer.body;
    for (const auto& object : objects) listed.insert(std::string(object.at("id").as_string()));
    for (const auto& object : uncounted) listed.insert(std::string(object.at("id").as_string()));
    if (page.at("next").is_null()) {
      EXPECT_EQ(answer.header("Link"), "") << "the last page names no next";
      break;
    }
    const std::string next(page.at("next").as_string());
    ASSERT_NE(after, next) << "a page named itself as the next";
    EXPECT_EQ(answer.header("Link"), "<https://git.example.org" + path + "?after=" + next + ">; rel=\"next\"") << "absolute, as a list's is";
    after = next;
  }
  EXPECT_GT(pages, 0u) << "one page held what the bound does not allow";
  EXPECT_EQ(listed, want) << "an object missed, or listed on two pages";

  EXPECT_EQ(get(path + "?after=not-a-cursor", root_admin).status, 422u);
  EXPECT_EQ(get(path + "?after=", root_admin).status, 422u);
  const std::string wrong_stage = "1.m." + std::string(64, 'a') + "." + std::string(64, 'b') + ".0";
  EXPECT_EQ(get(path + "?after=" + wrong_stage, root_admin).status, 422u) << "a multi-pack cursor names no source";
  ASSERT_TRUE(after) << "the census never paged";
  EXPECT_EQ(get(path + "?after=" + *after + "&after=" + *after, root_admin).status, 422u);
}

TEST_F(ApiServiceTest, UntilTheShardSpacesAreOpenACopyCensusIs503) {
  serve(false);
  const auto answer = get("/api/v1/repos/" + std::string(32, 'f') + "/copies", root_admin);
  EXPECT_EQ(answer.status, 503u) << answer.body;
  EXPECT_EQ(answer.header("Retry-After"), "1");
  EXPECT_EQ(answer.code(), "unavailable");
}

TEST_F(ApiServiceTest, ThisNodesPeersAreCheckedForAnAdministratorOnly) {
  serve();
  owed = {3, 5};
  repo::RepoId parked;
  parked.bytes.fill(0x77);
  maintenance = {2, {{parked, "no room"}}};
  figures.requests_in_flight = 1;
  figures.requests_limit = 256;
  figures.history_truncations = 0;
  figures.spaces = {{"shard 0", 7, 8, 9, 10, 11, 12, 13, 14, std::nullopt}};
  const auto answer = get("/api/v1/node/peers?expect=2", root_admin);
  ASSERT_EQ(answer.status, 200u) << answer.body;
  const auto passed = answer.value();
  EXPECT_EQ(passed.at("node").as_string(), dannan::identity::to_string(nodes.id(0)));
  EXPECT_TRUE(passed.at("caught_up").as_bool()) << answer.body;
  EXPECT_EQ(passed.at("expected").to_number<int64_t>(), 2);
  EXPECT_EQ(passed.at("owed").at("data").to_number<int64_t>(), 3);
  EXPECT_EQ(passed.at("owed").at("control").to_number<int64_t>(), 5);
  ASSERT_EQ(passed.at("spaces").as_array().size(), shards);
  for (const auto& space : passed.at("spaces").as_array()) {
    EXPECT_TRUE(space.at("caught_up").as_bool());
    EXPECT_EQ(space.at("compared").to_number<int64_t>(), 2);
    EXPECT_TRUE(space.at("behind").as_array().empty());
    EXPECT_TRUE(space.at("unheard").as_array().empty());
    EXPECT_EQ(space.at("head").at("hash").as_string().size(), 64u);
  }
  EXPECT_EQ(passed.at("maintenance"), json::parse(R"({"retrying":2,"parked":[{"repository":")" + std::string(32, '7') + R"(","why":"no room"}]})").value());
  const auto shown = passed.at("figures");
  EXPECT_EQ(shown.at("requests"), json::parse(R"({"in_flight":1,"limit":256})").value());
  EXPECT_EQ(shown.at("history_truncations").to_number<uint64_t>(), 0u);
  EXPECT_EQ(shown.at("spaces"), json::parse(R"([{"name":"shard 0","history_records":7,"history_file_bytes":8,"history_resident_payload_bytes":9,
    "head_holders":10,"head_holders_present":11,"heads_set_aside":12,"claims_owed_commits":13,"claims_owed_bytes":14,"claims_owed_dropped":null}])")
                                    .value());

  // One more than there are: the same evidence, and it does not pass.
  const auto missing = get("/api/v1/node/peers?expect=3", root_admin);
  ASSERT_EQ(missing.status, 200u) << missing.body;
  EXPECT_FALSE(missing.value().at("caught_up").as_bool());
  EXPECT_FALSE(missing.value().at("spaces").as_array().front().at("caught_up").as_bool());

  for (const std::string query : {"", "?expect=0", "?expect=-1", "?expect=two", "?expect=2x", "?expect=1001", "?expect=", "?expect=2&expect=3"}) {
    const auto refused = get("/api/v1/node/peers" + query, root_admin);
    EXPECT_EQ(refused.status, 422u) << query << ": " << refused.body;
    EXPECT_EQ(refused.code(), "invalid");
  }
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  EXPECT_EQ(get("/api/v1/node/peers?expect=2", ada_write).status, 404u);
  EXPECT_EQ(get("/api/v1/node/peers?expect=2", root_write).status, 404u);
  EXPECT_EQ(get("/api/v1/node/peers?expect=2").status, 401u);
}

TEST_F(ApiServiceTest, ThisNodesClaimsAreReadAndMadeAgainForAnAdministratorOnly) {
  serve();
  const auto made = post("/api/v1/repos", root_admin, R"({"owner":"root","name":"claimed"})");
  ASSERT_EQ(made.status, 201u) << made.body;
  const auto standing = get("/api/v1/node/claims", root_admin);
  ASSERT_EQ(standing.status, 200u) << standing.body;
  EXPECT_EQ(standing.value().at("node").as_string(), dannan::identity::to_string(nodes.id(0)));
  EXPECT_TRUE(standing.value().at("complete").as_bool()) << standing.body;
  const auto named = standing.value().at("named").to_number<int64_t>();
  EXPECT_GE(named, 1) << "the shard's tree";
  EXPECT_EQ(standing.value().at("spaces").as_array().size(), shards);

  // Gone as if never made: released, and the release forgotten.
  auto& held = stores.node(0).claims();
  for (const auto& id : held.retained_ids(dagda::contract::RetentionClass::control)) {
    dagda::contract::RetentionClock all;
    for (const auto& [origin, sequence] : held.claims(dagda::contract::RetentionClass::control, id).adds) all[origin] = std::max(all[origin], sequence);
    (void)held.release_observed(dagda::contract::RetentionClass::control, {id}, all);
  }
  (void)held.prune_unclaimed(dagda::contract::RetentionClass::control, [](const dagda::store::ObjectId&) { return false; }, 1 << 20);

  const auto lost = get("/api/v1/node/claims", root_admin);
  ASSERT_EQ(lost.status, 200u) << lost.body;
  EXPECT_FALSE(lost.value().at("complete").as_bool());
  EXPECT_EQ(lost.value().at("unclaimed").to_number<int64_t>(), named);
  size_t listed = 0;
  const boost::json::array lost_spaces = lost.value().at("spaces").as_array();
  for (const auto& space : lost_spaces) {
    EXPECT_TRUE(space.at("finished").as_bool());
    listed += space.at("unclaimed_ids").as_array().size();
  }
  EXPECT_EQ(static_cast<int64_t>(listed), std::min<int64_t>(named, unclaimed_listed_max));

  // Nobody else makes them.
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  for (const auto method : {bhttp::verb::get, bhttp::verb::post}) {
    EXPECT_EQ(exchange(method, "/api/v1/node/claims", ada_write).status, 404u);
    EXPECT_EQ(exchange(method, "/api/v1/node/claims", root_write).status, 404u);
    EXPECT_EQ(exchange(method, "/api/v1/node/claims").status, 401u);
  }
  EXPECT_FALSE(get("/api/v1/node/claims", root_admin).value().at("complete").as_bool());

  const auto again = exchange(bhttp::verb::post, "/api/v1/node/claims", root_admin);
  ASSERT_EQ(again.status, 200u) << again.body;
  EXPECT_TRUE(again.value().at("complete").as_bool()) << again.body;
  EXPECT_EQ(again.value().at("named").to_number<int64_t>(), named);
  EXPECT_TRUE(get("/api/v1/node/claims", root_admin).value().at("complete").as_bool());
}

TEST_F(ApiServiceTest, ThisNodesStoresAreFilledAgainForAnAdministratorOnly) {
  serve();
  const std::string path = "/api/v1/node/refill";
  const auto made = post("/api/v1/repos", root_admin, R"({"owner":"root","name":"emptied"})");
  ASSERT_EQ(made.status, 201u) << made.body;
  const std::string id(made.value().at("id").as_string());
  const auto repo = directory::RepoId::parse(id);
  ASSERT_TRUE(repo);
  repo::testing::StoredRepository r;
  const auto pack = store_pack(0, *repo, r.pack);
  ASSERT_TRUE(pack);
  const auto pushed = commit(0, {*pack, repo::UpdateRef{*repo, "refs/heads/main", git::ObjectId::null(git::ObjectFormat::sha1), r.c3}}, true);
  ASSERT_TRUE(pushed.done()) << pushed.why;
  for (size_t i = 0; i < nodes.size(); ++i) converge(i, *repo);

  ASSERT_NO_FATAL_FAILURE(landed({pack->pack}, pack->extents));

  // Node 0 without the pack; its peers hold it.
  const auto empty = [&](size_t i) {
    (void)stores.node(i).control().remove(pack->pack);
    for (const auto& piece : pack->extents) (void)stores.node(i).data().remove(piece);
  };
  const auto held = [&] {
    size_t out = stores.api(0).control().has(pack->pack) ? 1 : 0;
    for (const auto& piece : pack->extents) out += stores.api(0).objects().has(piece) ? 1 : 0;
    return out;
  };
  empty(0);
  ASSERT_EQ(held(), 0u);

  // Nobody else fills it.
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  EXPECT_EQ(exchange(bhttp::verb::post, path, ada_write).status, 404u);
  EXPECT_EQ(exchange(bhttp::verb::post, path, root_write).status, 404u);
  EXPECT_EQ(exchange(bhttp::verb::post, path).status, 401u);
  EXPECT_EQ(held(), 0u);

  const auto filled = exchange(bhttp::verb::post, path, root_admin);
  ASSERT_EQ(filled.status, 200u) << filled.body;
  EXPECT_EQ(filled.value().at("node").as_string(), dannan::identity::to_string(nodes.id(0)));
  EXPECT_TRUE(filled.value().at("complete").as_bool()) << filled.body;
  EXPECT_EQ(filled.value().at("spaces").as_array().size(), shards);
  EXPECT_GE(filled.value().at("fetched").to_number<int64_t>(), static_cast<int64_t>(1 + pack->extents.size()));
  EXPECT_EQ(held(), 1 + pack->extents.size());

  for (size_t i = 0; i < nodes.size(); ++i) empty(i);
  const auto lost = exchange(bhttp::verb::post, path, root_admin);
  ASSERT_EQ(lost.status, 200u) << lost.body;
  EXPECT_FALSE(lost.value().at("complete").as_bool());
  EXPECT_GE(lost.value().at("missing").to_number<int64_t>(), 1) << lost.body;
  bool named = false;
  const boost::json::array lost_spaces = lost.value().at("spaces").as_array();
  for (const auto& space : lost_spaces)
    for (const auto& object : space.at("missing_objects").as_array()) named = named || object.at("id").as_string() == dagda::store::to_string(pack->pack);
  EXPECT_TRUE(named) << lost.body;
}

TEST_F(ApiServiceTest, UntilTheShardSpacesAreOpenThisNodesChecksAre503) {
  serve(false);
  for (const std::string path : {"/api/v1/node/peers?expect=2", "/api/v1/node/claims"}) {
    const auto answer = get(path, root_admin);
    EXPECT_EQ(answer.status, 503u) << answer.body;
    EXPECT_EQ(answer.header("Retry-After"), "1");
  }
  EXPECT_EQ(exchange(bhttp::verb::post, "/api/v1/node/claims", root_admin).status, 503u);
  EXPECT_EQ(exchange(bhttp::verb::post, "/api/v1/node/refill", root_admin).status, 503u);
}

TEST_F(ApiServiceTest, UntilTheShardSpacesAreOpenMakingARepositoryIs503) {
  serve(false);
  const auto answer = post("/api/v1/repos", root_admin, R"({"owner":"root","name":"r"})");
  EXPECT_EQ(answer.status, 503u) << answer.body;
  EXPECT_EQ(answer.header("Retry-After"), "1");
  EXPECT_EQ(answer.code(), "unavailable");
}

TEST_F(ApiServiceTest, AHandlerThatThrowsEndsItsRequestAloneOnAFault) {
  serve(true, [this](dannan::http::Router& router) {
    router.add(dannan::http::Verb::get, "/api/v1/throws",
               api->guard([](std::shared_ptr<dannan::http::Exchange>) -> void { throw std::logic_error("a handler's own defect"); }));
  });
  const auto answered = get("/api/v1/throws");
  EXPECT_EQ(answered.status, 500u) << answered.body;
  EXPECT_EQ(faults.load(), 1u);
  EXPECT_EQ(log_sink->count(dannan::status::LogLevel::error, "GET /api/v1/throws ended on a fault: a handler's own defect"), 1u) << log_sink->text();
  EXPECT_EQ(get("/api/v1/openapi.json").status, 200u);
  EXPECT_EQ(faults.load(), 1u);
}

// Waits on the Dannan 0.16.0 pin: until then an unrouted path gets the core's own 404, not JSON.
TEST_F(ApiServiceTest, DISABLED_APathNoRouteServesIsAJsonNotFound) {
  serve();
  for (const std::string path : {"/api/v1/nothing-here", "/api/v1/user/nothing", "/api/v1/repos/root/r/nothing/here"}) {
    for (const auto& authorization : {std::optional<std::string>(), std::optional<std::string>(root_admin)}) {
      const auto answer = get(path, authorization);
      EXPECT_EQ(answer.status, 404u) << path << ": " << answer.body;
      EXPECT_EQ(answer.header("Content-Type"), "application/json") << path;
      EXPECT_EQ(answer.code(), "not_found") << path;
    }
  }
}

// Waits on the Dannan 0.16.0 pin: until then the core's own 405, not JSON.
TEST_F(ApiServiceTest, DISABLED_APathServedUnderAnotherMethodIsAJson405NamingThem) {
  serve();
  const std::vector<std::tuple<bhttp::verb, std::string, std::string>> cases = {
      {bhttp::verb::delete_, "/api/v1/openapi.json", "GET"},
      {bhttp::verb::delete_, "/api/v1/users", "GET, POST"},
      {bhttp::verb::get, "/api/v1/repos", "POST"},
  };
  for (const auto& [method, path, allowed] : cases) {
    for (const auto& authorization : {std::optional<std::string>(), std::optional<std::string>(root_admin)}) {
      const auto answer = exchange(method, path, authorization);
      EXPECT_EQ(answer.status, 405u) << path << ": " << answer.body;
      EXPECT_EQ(answer.header("Allow"), allowed) << path;
      EXPECT_EQ(answer.header("Content-Type"), "application/json") << path;
      EXPECT_EQ(answer.code(), "method_not_allowed") << path;
    }
  }
}

// Lists (TODO/2026-12-14-ilm.md, "The server's new calls").
TEST_F(ApiServiceTest, AUsersRepositoriesAreListedByNameAsTheAskerMayReadThem) {
  serve();
  using directory::Visibility;
  const auto ada = make_user("Ada");
  const auto bob = make_user("bob");
  const auto owner = directory::Owner::of(ada.id);
  make_repo(owner, "zinc", Visibility::public_);
  make_repo(owner, "Anvil", Visibility::public_);
  make_repo(owner, "hidden", Visibility::private_);
  const auto shared = make_repo(owner, "shared", Visibility::private_);
  write([&](auto executor, auto done) { names->set_access(shared.id, bob.id, directory::Access{directory::AccessLevel::read}, deadline, executor, done); });
  const auto ada_reads = token_for(ada, {"repo:read"});
  const auto bob_reads = token_for(bob, {"repo:read"});

  const std::vector<std::string> all{"Anvil", "hidden", "shared", "zinc"}, open{"Anvil", "zinc"}, given{"Anvil", "shared", "zinc"};
  for (const size_t per_page : {1u, 2u, 3u, 100u}) {
    EXPECT_EQ(listed("/api/v1/user/repos", "name", ada_reads, per_page), all) << per_page;
    EXPECT_EQ(listed("/api/v1/users/ada/repos", "name", ada_reads, per_page), all) << per_page;
    EXPECT_EQ(listed("/api/v1/users/ADA/repos", "name", root_admin, per_page), all) << per_page;
    EXPECT_EQ(listed("/api/v1/users/ada/repos", "name", bob_reads, per_page), given) << per_page;
    EXPECT_EQ(listed("/api/v1/users/ada/repos", "name", std::nullopt, per_page), open) << per_page;
  }
  // Each as the repository itself is read.
  EXPECT_EQ(get("/api/v1/users/ada/repos").value().at(0), get("/api/v1/repos/ada/anvil").value());
  EXPECT_EQ(listed("/api/v1/user/repos", "name", bob_reads), std::vector<std::string>{}) << "bob owns none";
  EXPECT_EQ(get("/api/v1/user/repos").status, 401u);
}

// What the asker may not read leaves no trace: no short page, no link to one
// it would be the only item of, no name of an owner with nothing to show.
TEST_F(ApiServiceTest, AListShowsNothingOfWhatItHides) {
  serve();
  using directory::Visibility;
  const auto ada = make_user("ada");
  const auto eve = make_user("eve");
  const auto bob = token_for(make_user("bob"), {"repo:write"});
  make_repo(directory::Owner::of(ada.id), "anvil", Visibility::public_);
  make_repo(directory::Owner::of(ada.id), "bellows", Visibility::private_);
  make_repo(directory::Owner::of(eve.id), "secret", Visibility::private_);

  const auto page = get("/api/v1/users/ada/repos?per_page=1", bob);
  ASSERT_EQ(page.status, 200u) << page.body;
  EXPECT_EQ(page.value().as_array().size(), 1u);
  EXPECT_EQ(page.header("Link"), "") << "the only other repository is not bob's to see";

  const auto hidden = get("/api/v1/users/eve/repos", bob);
  const auto unknown = get("/api/v1/users/nobody/repos", bob);
  EXPECT_EQ(hidden.status, 404u);
  EXPECT_EQ(hidden.body, unknown.body);
  // Nor does the query tell them apart, wrong or with a cursor past everything.
  for (const auto* query : {"?after=zz", "?after=a%2Fb", "?per_page=0"}) {
    const auto of_eve = get(std::string("/api/v1/users/eve/repos") + query, bob);
    const auto of_nobody = get(std::string("/api/v1/users/nobody/repos") + query, bob);
    EXPECT_EQ(of_eve.status, of_nobody.status) << query;
    EXPECT_EQ(of_eve.body, of_nobody.body) << query;
  }
  EXPECT_EQ(get("/api/v1/users/ada/repos?after=zz", bob).body, "[]") << "ada has one bob may read";
  const auto hidden_to_all = get("/api/v1/users/eve/repos");
  EXPECT_EQ(hidden_to_all.status, 401u);
  EXPECT_EQ(hidden_to_all.body, get("/api/v1/users/nobody/repos").body);
  EXPECT_EQ(listed("/api/v1/users/eve/repos", "name", token_for(eve, {"repo:read"})), std::vector<std::string>{"secret"});
}

TEST_F(ApiServiceTest, AnOrganisationsRepositoriesAreListedToItsMembers) {
  serve();
  using directory::Visibility;
  const auto ada = make_user("ada");
  const auto bob = make_user("bob");
  const auto cleo = make_user("cleo");
  const directory::Org org{directory::OrgId::random(), "forge", "Smiths", 0};
  write([&](auto executor, auto done) { names->create_org(org, ada.id, deadline, executor, done); });
  write([&](auto executor, auto done) { names->set_member(org.id, bob.id, directory::Member{}, deadline, executor, done); });
  make_repo(directory::Owner::of(org.id), "anvil", Visibility::private_);

  for (const auto& member : {ada, bob})
    EXPECT_EQ(listed("/api/v1/users/forge/repos", "name", token_for(member, {"repo:read"})), std::vector<std::string>{"anvil"}) << member.name;
  EXPECT_EQ(get("/api/v1/users/forge/repos", token_for(cleo, {"repo:read"})).status, 404u);
}

TEST_F(ApiServiceTest, EveryUserAndRepositoryIsListedToAnAdministratorOnly) {
  serve();
  const auto ada = make_user("ada");
  const auto bob = make_user("bob");
  std::vector<std::string> users, repos;
  for (const auto& user : {root, ada, bob}) users.push_back(dannan::identity::to_string(user.id));
  repos.push_back(dannan::identity::to_string(make_repo(directory::Owner::of(ada.id), "anvil", directory::Visibility::private_).id));
  repos.push_back(dannan::identity::to_string(make_repo(directory::Owner::of(bob.id), "anvil", directory::Visibility::public_).id));
  std::sort(users.begin(), users.end());
  std::sort(repos.begin(), repos.end());
  for (const size_t per_page : {1u, 2u, 100u}) {
    EXPECT_EQ(listed("/api/v1/users", "id", root_admin, per_page), users) << per_page;
    EXPECT_EQ(listed("/api/v1/repositories", "id", root_admin, per_page), repos) << per_page;
  }
  // Each under its own owner's name.
  auto full_names = listed("/api/v1/repositories", "full_name", root_admin);
  std::sort(full_names.begin(), full_names.end());
  EXPECT_EQ(full_names, (std::vector<std::string>{"ada/anvil", "bob/anvil"}));
  const auto ada_writes = token_for(ada, {"repo:write"});
  for (const auto* target : {"/api/v1/users", "/api/v1/repositories"}) {
    EXPECT_EQ(get(target, ada_writes).status, 403u) << target;
    EXPECT_EQ(get(target, root_write).status, 403u) << target << ": an administrator's token without admin";
    EXPECT_EQ(get(target).status, 401u) << target;
  }
}

TEST_F(ApiServiceTest, AUserIsFoundByNameInAListOfOneOrNone) {
  serve();
  const auto ada = make_user("ada");
  const directory::Org org{directory::OrgId::random(), "forge", "Smiths", 0};
  write([&](auto executor, auto done) { names->create_org(org, ada.id, deadline, executor, done); });
  // 32 hex digits are a name as well as the shape of an id.
  const auto digits = make_user(std::string(32, 'a'));

  const auto expect_one = [&](const std::string& name, const directory::User& user) {
    const auto answer = get("/api/v1/users?name=" + name, root_admin);
    ASSERT_EQ(answer.status, 200u) << answer.body;
    const auto value = answer.value();
    ASSERT_TRUE(value.is_array() && value.as_array().size() == 1) << answer.body;
    EXPECT_EQ(value.as_array().front().at("id").as_string(), dannan::identity::to_string(user.id));
    EXPECT_EQ(value.as_array().front().at("name").as_string(), user.name);
    EXPECT_EQ(answer.header("Link"), "");
  };
  expect_one("ada", ada);
  // In any case, as in a path.
  expect_one("ADA", ada);
  expect_one(digits.name, digits);
  for (const std::string name : {"nobody", "forge", "ad", "a%2Fb"}) {
    const auto none = get("/api/v1/users?name=" + name, root_admin);
    EXPECT_EQ(none.status, 200u) << name;
    EXPECT_EQ(none.body, "[]") << name;
  }
  for (const auto* wrong : {"?name=", "?name=ada&name=root"}) EXPECT_EQ(get(std::string("/api/v1/users") + wrong, root_admin).status, 422u) << wrong;

  EXPECT_EQ(get("/api/v1/users?name=ada", token_for(ada, {"repo:write"})).status, 403u);
  EXPECT_EQ(get("/api/v1/users?name=ada", root_write).status, 403u);
  EXPECT_EQ(get("/api/v1/users?name=ada").status, 401u);
}

TEST_F(ApiServiceTest, AListsQueryIsRefusedAsItIsWrong) {
  serve();
  for (const auto* target : {"/api/v1/users", "/api/v1/repositories", "/api/v1/user/repos", "/api/v1/users/root/repos"}) {
    for (const auto* query : {"?per_page=0", "?per_page=x", "?after=", "?after=a%2Fb"}) {
      const auto refused = get(std::string(target) + query, root_admin);
      EXPECT_EQ(refused.status, 422u) << target << query;
      EXPECT_EQ(refused.code(), "invalid") << target << query;
    }
  }
}

TEST_F(ApiServiceTest, TheReadsOfARequestHaveOneLimitTogether) {
  expect_one_limit(200, {{"get user/"}, {"get owner-name/"}}, [&] { return get("/api/v1/users/" + dannan::identity::to_string(root.id), root_admin); });
}

TEST_F(ApiServiceTest, TheReadsOfARequestInsideTheirLimitAreAnswered) {
  // The last of the five begins with a fifth of the limit left.
  const auto answer = ask_within(std::chrono::minutes(10), std::chrono::minutes(2), signed_in({{"get user/"}, {"get owner-name/"}}),
                                 [&] { return get("/api/v1/users/" + dannan::identity::to_string(root.id), root_admin); });
  EXPECT_EQ(answer.status, 200u) << answer.body;
}

TEST_F(ApiServiceTest, AUsersTokensAreListedInOneLimit) {
  expect_one_limit(200, {{"get user/"}, {"get owner-name/"}, {"list user-token/"}, {"get token/"}},
                   [&] { return get("/api/v1/users/" + dannan::identity::to_string(root.id) + "/tokens", root_admin); });
}

TEST_F(ApiServiceTest, UsersAreListedInOneLimit) {
  make_user("ada");
  expect_one_limit(200, {{"list user/"}, {"get owner-name/"}}, [&] { return get("/api/v1/users", root_admin); });
}

TEST_F(ApiServiceTest, TheUserOfANameIsFoundInOneLimit) {
  expect_one_limit(200, {{"get owner-name/"}, {"get user/"}, {"get owner-name/"}}, [&] { return get("/api/v1/users?name=root", root_admin); });
}

TEST_F(ApiServiceTest, EveryRepositoryAndItsOwnerIsListedInOneLimit) {
  make_repo(directory::Owner::of(root.id), "engine", directory::Visibility::private_);
  expect_one_limit(200, {{"list repo/"}, {"get deleted-repo/"}, {"get user/"}, {"get owner-name/"}}, [&] { return get("/api/v1/repositories", root_admin); });
}

TEST_F(ApiServiceTest, AUsersOwnRepositoriesAreListedInOneLimit) {
  make_repo(directory::Owner::of(root.id), "engine", directory::Visibility::private_);
  expect_one_limit(200, {{"list repo-name/"}, {"get repo/", "get deleted-repo/"}}, [&] { return get("/api/v1/user/repos", root_write); });
}

// The owner, its name, two readings of its list, and a grant read for each
// repository the asker may not see.
TEST_F(ApiServiceTest, AnOwnersRepositoriesAreListedInOneLimit) {
  const auto ada = make_user("ada");
  for (const auto* hidden : {"a", "b", "c"}) make_repo(directory::Owner::of(ada.id), hidden, directory::Visibility::private_);
  make_repo(directory::Owner::of(ada.id), "d", directory::Visibility::public_);
  const auto asks = token_for(make_user("bob"), {"repo:read"});
  expect_one_limit(200,
                   {{"get owner-name/"},
                    {"get user/"},
                    {"get owner-name/"},
                    {"list repo-name/"},
                    {"get repo/", "get deleted-repo/"},
                    {"get access/"},
                    {"list repo-name/"},
                    {"get repo/", "get deleted-repo/"},
                    {"get access/"}},
                   [&] {
                     const auto answer = get("/api/v1/users/ada/repos?per_page=1", asks);
                     if (answer.status == 200) {
                       EXPECT_EQ(answer.value().as_array().size(), 1u) << answer.body;
                     }
                     return answer;
                   });
}

TEST_F(ApiServiceTest, ARepositoryIsReadByItsNameInOneLimit) {
  make_repo(directory::Owner::of(root.id), "engine", directory::Visibility::private_);
  expect_one_limit(200, {{"get owner-name/"}, {"get repo-name/"}, {"get repo/", "get deleted-repo/"}, {"get access/"}, {"get user/"}, {"get owner-name/"}},
                   [&] { return get("/api/v1/repos/root/engine", root_write); });
}

// No commit, so no README: what comes before one is read is the request's limit, the search has its own.
// The last step reads the refs in the shard.
TEST_F(ApiServiceTest, AReadmesRepositoryIsReadInOneLimit) {
  serve();
  api_repo(root_write, "root", "engine");
  expect_one_limit(
      404, {{"get owner-name/"}, {"get repo-name/"}, {"get repo/", "get deleted-repo/"}, {"get access/"}},
      [&] { return get("/api/v1/repos/root/engine/readme", root_write); }, true);
}

// A body of another type is refused once the asker is known to administer
// what the path names, and before anything more is read.
TEST_F(ApiServiceTest, WhoAdministersIsReadInOneLimit) {
  make_repo(directory::Owner::of(root.id), "engine", directory::Visibility::private_);
  const auto ada = make_user("ada");
  // What the token may see, what its user holds, then the record to change.
  expect_one_limit(415,
                   {{"get owner-name/"},
                    {"get repo-name/"},
                    {"get repo/", "get deleted-repo/"},
                    {"get access/"},
                    {"get repo/"},
                    {"get deleted-repo/"},
                    {"get access/"},
                    {"get repo/"},
                    {"get repo-name/", "get deleted-repo/"}},
                   [&] { return exchange(bhttp::verb::patch, "/api/v1/repos/root/engine", root_write, "{}", "text/plain"); });
  expect_one_limit(415, {{"get user/"}, {"get owner-name/"}},
                   [&] { return exchange(bhttp::verb::patch, "/api/v1/users/" + dannan::identity::to_string(ada.id), root_admin, "{}", "text/plain"); });
}

// The directory's record, HEAD in the shard, and the owner's name to show, by
// its two reads: each of the directory's takes 20 s.
TEST_F(ApiServiceTest, ARepositorysChangeHasOneLimit) {
  serve();
  const auto id = api_repo(root_write, "root", "engine");
  const auto change = [&](std::chrono::seconds write, const std::string& name, const std::vector<std::string>& writes) {
    stop_serving();
    serve_with(recorded(std::chrono::seconds(20)), limits(std::chrono::hours(1), write));
    const auto answer = patch(path_of(id), root_write, R"({"name":")" + name + R"(","default_branch":"trunk"})");
    // From the first write on, every step ends where the first does.
    std::vector<std::string> made;
    std::optional<dannan::contract::TimePoint> ends;
    for (const auto& step : recorders.back()->steps()) {
      if (!ends && step.what != "commit") continue;
      if (!ends) ends = step.began + write;
      made.push_back(step.what);
      EXPECT_EQ(step.ends(), *ends) << step.what << " was given " << step.given.count() << " ms";
    }
    EXPECT_EQ(made, writes);
    return answer;
  };
  const auto headless = change(std::chrono::seconds(20), "motor", {"commit"});
  EXPECT_EQ(headless.status, 503u) << headless.body;
  EXPECT_NE(head_of(id), "refs/heads/trunk");
  const auto unshown = change(std::chrono::seconds(40), "turbine", {"commit", "get user/"});
  EXPECT_EQ(unshown.status, 503u) << unshown.body;
  EXPECT_EQ(head_of(id), "refs/heads/trunk");
  const auto whole = change(std::chrono::seconds(150), "rotor", {"commit", "get user/", "get owner-name/"});
  EXPECT_EQ(whole.status, 200u) << whole.body;
}

// Each look at the time takes 20 s: the shard's commit has 10 s left of 30, and
// the directory's, with none, is never begun.
TEST_F(ApiServiceTest, TheWritesOfARequestHaveOneLimitTogether) {
  times.push_back(std::make_unique<ilmarinen::testing::PassingTime>(std::chrono::seconds(20)));
  recorders.push_back(std::make_unique<ilmarinen::testing::RecordedRegisters>(registers(0), std::chrono::milliseconds(0)));
  const auto& recorder = *recorders.back();
  serve_with(std::make_shared<const directory::Directory>(*recorders.back(), *times.back(), names->space()),
             limits(std::chrono::hours(1), std::chrono::seconds(30)));
  const auto answer = post("/api/v1/repos", root_write, R"({"owner":"root","name":"engine"})");
  EXPECT_EQ(answer.status, 503u) << answer.body;
  for (const auto& step : recorder.steps()) EXPECT_NE(step.what, "commit") << "the directory's write was begun past the limit";
}

// Both writes are made, the directory's using up their limit: nothing is left to read the owner's name.
// The owner is asked for in another case than its own: the clone URL made of it is fetched from.
TEST_F(ApiServiceTest, ARepositoryMadeIsAnsweredMadeWhenItsOwnersNameCannotBeRead) {
  with_git();
  serve_with(recorded(std::chrono::seconds(20)), limits(std::chrono::hours(1), std::chrono::seconds(20)));
  const auto answer = post("/api/v1/repos", root_write, R"({"owner":"ROOT","name":"engine","visibility":"public"})");
  ASSERT_EQ(answer.status, 201u) << answer.body;
  const auto steps = recorders.back()->steps();
  ASSERT_FALSE(steps.empty());
  EXPECT_EQ(steps.back().what, "commit") << "a read was begun past the limit";
  EXPECT_EQ(steps.back().given, std::chrono::seconds(20));
  const auto made = answer.value();
  EXPECT_EQ(answer.header("Location"), "/api/v1/repos/" + std::string(made.at("id").as_string()));
  EXPECT_EQ(made.at("name").as_string(), "engine");
  // From the name the request gave: no field a client reads as text is null.
  EXPECT_EQ(made.at("owner").at("name").as_string(), "ROOT");
  EXPECT_EQ(made.at("full_name").as_string(), "ROOT/engine");
  ASSERT_TRUE(made.at("clone_url").is_string()) << answer.body;
  const std::string url(made.at("clone_url").as_string());
  ASSERT_EQ(url, "https://git.example.org/ROOT/engine.git");

  const auto id = directory::RepoId::parse(std::string(made.at("id").as_string()));
  ASSERT_TRUE(id);
  repo::testing::StoredRepository r;
  const auto pack = store_pack(0, *id, r.pack);
  ASSERT_TRUE(pack);
  const auto pushed = commit(0, {*pack, repo::UpdateRef{*id, "refs/heads/main", git::ObjectId::null(git::ObjectFormat::sha1), r.c3}}, true);
  ASSERT_TRUE(pushed.done()) << pushed.why;
  const auto path = url.substr(std::string("https://git.example.org").size());
  const auto refs = get(path + "/info/refs?service=git-upload-pack");
  ASSERT_EQ(refs.status, 200u) << refs.body;
  EXPECT_NE(refs.body.find(r.c3.hex() + " refs/heads/main"), std::string::npos) << refs.body;
  const auto fetched = exchange(bhttp::verb::post, path + "/git-upload-pack", std::nullopt,
                                protocol::encode_data("want " + r.c3.hex() + "\n") + protocol::encode_flush() + protocol::encode_data("done\n"),
                                "application/x-git-upload-pack-request");
  ASSERT_EQ(fetched.status, 200u) << fetched.body;
  EXPECT_TRUE(fetched.body.starts_with("0008NAK\nPACK")) << fetched.body.substr(0, 80);
  const auto held = call<directory::Found<directory::Entry<directory::Repo>>>(
      world, [&](auto executor, auto done) { names->repo_at_path("root", "engine", deadline, executor, done); });
  ASSERT_TRUE(held && held->value);
  EXPECT_EQ(dannan::identity::to_string(held->value->record.id), std::string(made.at("id").as_string()));
}

// Red 2 (TODO/2027-01-01-cluster-settings.md), on one node: this fixture opens
// the directory on node 0 alone, and across nodes is red 1's. A PUT is taken
// by the node's snapshot as the directory's head moves, with no restart, and
// the next ls-refs is served by it: past the lowered prefix bound, by git's
// rule, the prefixes are dropped and every ref is listed.
TEST_F(ApiServiceTest, ASettingPutIsServedByTheNextRequestWithNoRestart) {
  auto& context = stores.api(0);
  node::DagdaGateHeads heads(context);
  size_t read = 0;
  const auto settings = std::make_shared<node::ClusterSettings>();
  settings->start(
      heads, names->space(),
      [this](std::chrono::milliseconds wait, boost::asio::any_io_executor executor, std::function<void(directory::Found<node::ClusterSettings::Set>)> done) {
        names->settings(wait, std::move(executor), std::move(done));
      },
      time, deadline, [this](std::chrono::milliseconds delay, std::function<void()> fn) { world.after(static_cast<uint64_t>(delay.count()), std::move(fn)); },
      node::DirectoryWatch::Retry{std::chrono::milliseconds(1000), std::chrono::milliseconds(60000)}, world.io.get_executor(), [](std::string) {},
      [&read] { ++read; });
  struct Stopped {
    std::shared_ptr<node::ClusterSettings> settings;
    ~Stopped() { settings->stop(); }
  } stopped{settings};
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return read > 0; })) << "the settings were never read";
  git_settings = [settings] { return settings->current(); };
  with_git();
  serve();

  const auto made = api_repo(root_write, "root", "engine", "public");
  repo::testing::StoredRepository r;
  const auto pack = store_pack(0, made, r.pack);
  ASSERT_TRUE(pack);
  const auto none = git::ObjectId::null(git::ObjectFormat::sha1);
  const auto pushed = commit(0,
                             {*pack, repo::UpdateRef{made, "refs/heads/main", none, r.c3}, repo::UpdateRef{made, "refs/heads/topic", none, r.c3},
                              repo::UpdateRef{made, "refs/tags/v1", none, r.c3}},
                             true);
  ASSERT_TRUE(pushed.done()) << pushed.why;
  const auto ls_refs = [&] {
    const auto answer = exchange(bhttp::verb::post, "/root/engine.git/git-upload-pack", std::nullopt,
                                 protocol::encode_data("command=ls-refs\n") + protocol::encode_data("object-format=sha1\n") + protocol::encode_delim() +
                                     protocol::encode_data("ref-prefix refs/heads/main\n") + protocol::encode_data("ref-prefix refs/x/\n") +
                                     protocol::encode_data("ref-prefix refs/y/\n") + protocol::encode_flush(),
                                 "application/x-git-upload-pack-request", {{"Git-Protocol", "version=2"}});
    EXPECT_EQ(answer.status, 200u) << answer.body;
    return answer.body;
  };
  const auto before = ls_refs();
  EXPECT_NE(before.find(" refs/heads/main"), std::string::npos) << before;
  EXPECT_EQ(before.find(" refs/heads/topic"), std::string::npos) << "three prefixes are under git's bound: " << before;

  ASSERT_EQ(put("/api/v1/settings/ls_refs.max_prefixes", root_admin, R"({"value":2})").status, 200u);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return settings->current()->ls_refs_max_prefixes == 2; })) << "the snapshot never took the PUT";
  const auto after = ls_refs();
  for (const auto* ref : {" refs/heads/main", " refs/heads/topic", " refs/tags/v1"}) EXPECT_NE(after.find(ref), std::string::npos) << ref << ": " << after;
}

// A byte every 8 s is progress to the server's idle limit, and would hold its place for ever.
TEST_F(ApiServiceTest, ABodySentAByteAtATimeIsRefusedAfterItsLimit) {
  serve();
  auto client = std::shared_ptr<dannan::listen::Carrier>(listener->inject(world.io.get_executor()).client);
  const auto send = [&](std::string bytes) {
    auto held = std::make_shared<std::string>(std::move(bytes));
    boost::asio::async_write(*client, boost::asio::buffer(*held), [client, held](boost::system::error_code, size_t) {});
  };
  auto buffer = std::make_shared<boost::beast::flat_buffer>();
  auto parser = std::make_shared<bhttp::response_parser<bhttp::string_body>>();
  auto ended = std::make_shared<std::optional<std::string>>();
  send("POST /api/v1/users HTTP/1.1\r\nHost: git.example.org\r\nAuthorization: " + root_admin +
       "\r\nContent-Type: application/json\r\nContent-Length: 64\r\n\r\n{");
  bhttp::async_read(*client, *buffer, *parser,
                    [client, buffer, parser, ended](boost::system::error_code error, size_t) { *ended = error ? error.message() : std::string(); });
  for (int sent = 0; sent < 6 && !ended->has_value(); ++sent) {
    const auto next = time.now() + std::chrono::seconds(8);
    dagda::test::run_paced(world, [&] { return ended->has_value() || time.now() >= next; });
    if (!ended->has_value()) send(" ");
  }
  ASSERT_TRUE(ended->has_value()) << "still waiting for the body after 48 s";
  EXPECT_EQ(**ended, "");
  EXPECT_EQ(parser->get().result_int(), 408u);
}

// One setting as the API shows it, checked against its spec: unset, its value is its default.
void expect_setting(const json::value& shown, const directory::SettingSpec& spec, const json::value& value, bool set) {
  EXPECT_EQ(shown.at("name").as_string(), spec.name);
  EXPECT_EQ(shown.at("value"), value) << spec.name;
  EXPECT_EQ(shown.at("set").as_bool(), set) << spec.name;
  EXPECT_EQ(shown.at("bounds").as_string(), spec.bounds);
  if (spec.form == directory::SettingForm::number)
    EXPECT_EQ(shown.at("default"), json::value(spec.number_default)) << spec.name;
  else
    EXPECT_TRUE(shown.at("default").is_null()) << spec.name;
}

json::value default_of(const directory::SettingSpec& spec) {
  return spec.form == directory::SettingForm::number ? json::value(spec.number_default) : json::value(nullptr);
}

TEST_F(ApiServiceTest, TheClusterSettingsAreListedReadPutAndDeletedByAnAdministrator) {
  serve();
  const auto listed = get("/api/v1/settings", root_admin);
  ASSERT_EQ(listed.status, 200u) << listed.body;
  const auto shown = listed.value();
  const auto& all = shown.at("settings").as_array();
  ASSERT_EQ(all.size(), directory::cluster_settings.size());
  for (size_t i = 0; i < all.size(); ++i) expect_setting(all[i], directory::cluster_settings[i], default_of(directory::cluster_settings[i]), false);

  const auto* prefixes = directory::find_setting("ls_refs.max_prefixes");
  ASSERT_TRUE(prefixes);
  const auto put_answer = put("/api/v1/settings/ls_refs.max_prefixes", root_admin, R"({"value":100})");
  ASSERT_EQ(put_answer.status, 200u) << put_answer.body;
  expect_setting(put_answer.value(), *prefixes, json::value(100), true);
  EXPECT_EQ(settings_held(), (std::map<std::string, directory::SettingValue>{{"ls_refs.max_prefixes", uint64_t{100}}}));
  const auto read = get("/api/v1/settings/ls_refs.max_prefixes", root_admin);
  ASSERT_EQ(read.status, 200u) << read.body;
  expect_setting(read.value(), *prefixes, json::value(100), true);

  const auto* url = directory::find_setting("https.public_url");
  ASSERT_TRUE(url);
  const auto url_put = put("/api/v1/settings/https.public_url", root_admin, R"({"value":"https://git.example.org:8443"})");
  ASSERT_EQ(url_put.status, 200u) << url_put.body;
  expect_setting(url_put.value(), *url, json::value("https://git.example.org:8443"), true);

  // Red 5: a DELETE returns it to its default, and so says.
  const auto deleted = remove("/api/v1/settings/ls_refs.max_prefixes", root_admin);
  ASSERT_EQ(deleted.status, 200u) << deleted.body;
  expect_setting(deleted.value(), *prefixes, json::value(prefixes->number_default), false);
  EXPECT_EQ(settings_held(), (std::map<std::string, directory::SettingValue>{{"https.public_url", std::string("https://git.example.org:8443")}}));
  const auto after = get("/api/v1/settings/ls_refs.max_prefixes", root_admin);
  ASSERT_EQ(after.status, 200u) << after.body;
  expect_setting(after.value(), *prefixes, json::value(prefixes->number_default), false);
  // Deleting one that holds its default already is the same answer.
  EXPECT_EQ(remove("/api/v1/settings/ls_refs.max_prefixes", root_admin).status, 200u);

  for (const auto& path : {std::string("/api/v1/settings/no.such"), std::string("/api/v1/settings/shards")}) {
    EXPECT_EQ(get(path, root_admin).status, 404u) << path;
    EXPECT_EQ(put(path, root_admin, R"({"value":1})").status, 404u) << path;
    EXPECT_EQ(remove(path, root_admin).status, 404u) << path;
  }

  // Anyone else is told there is no such path; anonymous is asked for a token.
  const auto ada_write = api_token(api_user("ada"), R"(["repo:write"])");
  for (const auto& token : {ada_write, root_write}) {
    EXPECT_EQ(get("/api/v1/settings", token).status, 404u);
    EXPECT_EQ(get("/api/v1/settings/ls_refs.max_prefixes", token).status, 404u);
    EXPECT_EQ(put("/api/v1/settings/ls_refs.max_prefixes", token, R"({"value":5})").status, 404u);
    EXPECT_EQ(remove("/api/v1/settings/https.public_url", token).status, 404u);
  }
  EXPECT_EQ(get("/api/v1/settings").status, 401u);
  EXPECT_EQ(put("/api/v1/settings/ls_refs.max_prefixes", std::nullopt, R"({"value":5})").status, 401u);
  EXPECT_EQ(remove("/api/v1/settings/https.public_url", std::nullopt).status, 401u);
  EXPECT_EQ(settings_held(), (std::map<std::string, directory::SettingValue>{{"https.public_url", std::string("https://git.example.org:8443")}}));
}

// Red 4.
TEST_F(ApiServiceTest, ASettingOfTheWrongFormOrOutOfItsBoundsIs422AndNothingIsWritten) {
  serve();
  struct Refused {
    std::string name;
    std::string body;
    // A value refused names the bounds; a body of the wrong shape names what is wrong with it.
    bool bounds = true;
  };
  const std::vector<Refused> refused{
      {"ls_refs.max_prefixes", R"({"value":0})"},
      {"ls_refs.max_prefixes", R"({"value":1048577})"},
      {"ls_refs.max_prefixes", R"({"value":-1})"},
      {"ls_refs.max_prefixes", R"({"value":1.5})"},
      {"ls_refs.max_prefixes", R"({"value":"100"})"},
      {"ls_refs.max_prefixes", R"({"value":null})"},
      {"ls_refs.max_prefixes", R"({"value":true})"},
      {"ls_refs.max_prefixes", R"({"value":18446744073709551615})"},
      {"ls_refs.max_prefixes", R"({})", false},
      {"ls_refs.max_prefixes", R"({"value":100,"other":1})", false},
      {"lfs.max_object_bytes", R"({"value":68719476737})"},
      {"https.idle_ms", R"({"value":999})"},
      {"https.public_url", R"({"value":"http://leak.example.org"})"},
      {"https.public_url", R"({"value":"https://leak.example.org/a/path"})"},
      {"https.public_url", R"({"value":5})"},
  };
  for (const auto& each : refused) {
    const auto answer = put("/api/v1/settings/" + each.name, root_admin, each.body);
    EXPECT_EQ(answer.status, 422u) << each.name << " " << each.body << ": " << answer.body;
    EXPECT_EQ(answer.code(), "invalid") << each.body;
    const auto message = std::string(answer.value().at("error").at("message").as_string());
    if (each.bounds) {
      EXPECT_NE(message.find(std::string(directory::find_setting(each.name)->bounds)), std::string::npos) << each.body << ": " << message;
    }
    EXPECT_EQ(message.find("leak"), std::string::npos) << message;
    EXPECT_EQ(message.find("1048577"), std::string::npos) << message;
  }
  EXPECT_EQ(put("/api/v1/settings/ls_refs.max_prefixes", root_admin, "not json").status, 400u);
  EXPECT_EQ(exchange(bhttp::verb::put, "/api/v1/settings/ls_refs.max_prefixes", root_admin, R"({"value":5})", "text/plain").status, 415u);
  EXPECT_TRUE(settings_held().empty());
  const auto listed = get("/api/v1/settings", root_admin);
  ASSERT_EQ(listed.status, 200u) << listed.body;
  const auto held = listed.value();
  for (const auto& shown : held.at("settings").as_array()) EXPECT_FALSE(shown.at("set").as_bool()) << shown;
}

// Until the git routes take a live idle (Dannan's Exchange::set_idle), every
// node's routes keep 120000 ms: a PUT of https.idle_ms inside its bounds is
// refused, naming why and the value in force, and nothing is written, so no
// answer lists a value that changes nothing (LDC, 2027-01-01). Outside its
// bounds it is refused for them, as red 4 has it.
TEST_F(ApiServiceTest, AnIdleInsideItsBoundsIs422UntilTheGitRoutesTakeALiveIdle) {
  serve();
  const auto answer = put("/api/v1/settings/https.idle_ms", root_admin, R"({"value":5000})");
  EXPECT_EQ(answer.status, 422u) << answer.body;
  EXPECT_EQ(answer.code(), "invalid") << answer.body;
  const auto message = std::string(answer.value().at("error").at("message").as_string());
  EXPECT_NE(message.find("held at 120000 until the git routes take a live idle"), std::string::npos) << message;
  EXPECT_TRUE(settings_held().empty());
  const auto read = get("/api/v1/settings/https.idle_ms", root_admin);
  ASSERT_EQ(read.status, 200u) << read.body;
  const auto shown = read.value();
  EXPECT_EQ(shown.at("value"), json::value(120000));
  EXPECT_FALSE(shown.at("set").as_bool());
}

}  // namespace
}  // namespace ilmarinen::api
