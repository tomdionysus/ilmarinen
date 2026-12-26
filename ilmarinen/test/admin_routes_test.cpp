//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The kit's routes on a node's listener, beside git's
// (TODO/2026-12-24-plugin-api.md, "The trial's wiring", tests 3 to 8), put
// together as the composition root puts them:
// - 3: a personal access token that administers reads who it is, one that does
//   not is 403 and none 401; it goes to our verifier alone, so it is answered
//   while Lugh's keys are missing. Lugh's token for this service is taken, one
//   for another audience is 401, and one before the keys are read is 503;
// - 4: the console's origin is allowed on every answer it must read, a 401, the
//   manifest and the module among them, and another origin is not; a preflight
//   needs no credential;
// - 5: the manifest is asked for again each time, and the module at its `entry`
//   is kept for good;
// - 6: git's routes still answer for an owner named `admin`, and a path no
//   route matches is the kit's 404;
// - 7: a node that is not ready answers 503 on /health and /ready alike, and
//   what is wrong is said only behind a credential;
// - 8: built without Lugh, all of these but Lugh's own hold.

#include <gtest/gtest.h>

#include <atomic>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http.hpp>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dannan/admin/api.h"
#include "dannan/admin/common.h"
#include "dannan/admin/sign_on.h"
#include "dannan/http/server.h"
#include "dannan/http/static_site.h"
#include "dannan/json/json.h"
#include "dannan/listen/listener.h"
#include "dannan/status/log.h"
#include "dannan/status/readiness.h"
#include "dannan/storage/file_system.h"
#include "dannan/test/fixtures/temp_dir.h"
#include "ilmarinen/admin/node_health.h"
#include "ilmarinen/admin/plugin_manifest.h"
#include "ilmarinen/admin/token_verifier.h"
#include "ilmarinen/auth/token.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/http/git_service.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#ifdef ILMARINEN_LUGH
#include "dannan/identity/signing.h"
#include "lugh/client/admin_verifier.h"
#include "lugh/client/testing.h"
#include "lugh/client/verifier.h"
#endif

namespace ilmarinen::admin {
namespace {

namespace bhttp = boost::beast::http;
namespace json = dannan::json;
using repo::testing::call;
using Fields = std::map<std::string, std::string>;
using Answer = bhttp::response<bhttp::string_body>;

constexpr uint64_t now_ms = 1'800'000'000'000;
constexpr const char* console = "https://console.example.org";
constexpr const char* elsewhere = "https://elsewhere.example.org";
constexpr const char* module_text = "export default 1;\n";

class FixedWall final : public dannan::contract::WallClock {
 public:
  uint64_t unix_ms() const noexcept override { return now_ms; }
};

dannan::status::ScopedLogger quiet(const char* scope) { return dannan::status::ScopedLogger(std::make_shared<dannan::status::NullSink>(), scope); }

json::value value_of(const Answer& answer) {
  auto parsed = json::parse(answer.body());
  EXPECT_TRUE(parsed) << "not JSON: " << answer.body();
  return parsed ? *parsed : json::value();
}

std::string code_of(const Answer& answer) {
  const auto parsed = json::parse(answer.body());
  if (!parsed || !parsed->is_object() || !parsed->as_object().contains("error")) return "(no error body: " + answer.body() + ")";
  return std::string(parsed->at("error").at("code").as_string());
}

std::string allowed_origin(const Answer& answer) { return std::string(answer[bhttp::field::access_control_allow_origin]); }

class AdminRoutesTest : public repo::testing::SimRepositories {
 protected:
  AdminRoutesTest() {
    auto opened = call<std::pair<std::shared_ptr<const directory::Directory>, std::string>>(world, [&](auto executor, auto done) {
      directory::Directory::open(stores.api(0), deadline, executor,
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
    std::ofstream(plugin.path() / "plugin-3f9c.js", std::ios::binary) << module_text;
    std::ofstream(plugin.path() / plugin_manifest_file, std::ios::binary) << R"({"contract":1,"version":"0.2.0","entry":"/admin/plugin-3f9c.js"})";
    const auto root = make_user("root", true);
    administers = token_for(root, {"admin"});
    only_writes = token_for(root, {"repo:write"});
    serve();
  }

  // Whoever the server's routes hold ends after it.
  void TearDown() override {
    if (server) {
      bool stopped = false;
      server->stop([&] { stopped = true; });
      EXPECT_TRUE(dagda::test::run_paced(world, [&] { return stopped; }, std::chrono::seconds(10)));
    }
    if (listener) listener->stop();
    server.reset();
    listener.reset();
    common.reset();
    api.reset();
  }

  template <class Start>
  void write(Start&& start) {
    const auto written = call<directory::Written>(world, start);
    if (!written || !written->done()) ADD_FAILURE() << "a directory write: " << (written ? written->why + written->conflict : "never answered");
  }

  directory::User make_user(const std::string& name, bool admin) {
    directory::User user;
    user.id = directory::UserId::random();
    user.name = name;
    user.admin = admin;
    write([&](auto executor, auto done) { names->create_user(user, deadline, executor, done); });
    return user;
  }

  std::string token_for(const directory::User& user, std::vector<std::string> scopes) {
    auto made = auth::make_token(user.id, "test", std::move(scopes), std::nullopt, 0);
    write([&](auto executor, auto done) { names->add_token(made.record, deadline, executor, done); });
    const auto text = made.text.reveal();
    return "Bearer " + std::string(reinterpret_cast<const char*>(text.data()), text.size());
  }

  // Node 0's listener, as the composition root has it: git's routes, then the
  // kit's, over our verifier and Lugh's.
  void serve() {
    http::GitServiceOptions git_options;
    git_options.agent = "ilmarinen/test";
    git_options.spool = spool;
    git_options.lookup = deadline;
    git = http::GitService::make(names, packs.at(0), world.io.get_executor(), blocking.get_executor(), git_options, quiet("http"), faults, damaged, files,
                                 entropy, &wall);
    git->serve_repositories(repositories.at(0));

    ours.emplace(names, wall, deadline);
    std::vector<dannan::admin::FirstOf::Entry> entries{{*ours, "ilm_"}};
#ifdef ILMARINEN_LUGH
    entries.push_back({lughs, {}});
#endif
    verifier.emplace(std::move(entries));

    dannan::admin::ApiOptions api_options;
    api_options.service = "ilmarinen";
    api_options.version = "0.2.0";
    api_options.cors_origins = {console};
    api = std::make_unique<dannan::admin::Api>(api_options, *verifier, time, wall, world.io.get_executor(), quiet("admin"));

    dannan::http::StaticSiteOptions site_options;
    site_options.root = plugin.path();
    site_options.immutable_prefix = "/plugin-";
    site_options.blocking = blocking.get_executor();
    site.emplace(std::move(site_options), disk);

    dannan::admin::CommonOptions common_options;
    common_options.cluster_id = "test";
    common_options.node_id = "node-0";
    common_options.version = "0.2.0";
    common_options.manifest = read_plugin_manifest(disk, plugin.path()).document();
    common_options.module_prefix = plugin_prefix;
    common = std::make_unique<dannan::admin::Common>(
        common_options, *api, time, [this] { return node_ready(readiness); }, [this] { return node_checks(readiness); }, members, &*site);

    dannan::http::Router router;
    git->route(router);
    common->install(router);
    api->install(router);
    dannan::http::ServerOptions server_options;
    server_options.time = &time;
    readiness.control_plane(true);
    server = std::make_unique<dannan::http::Server>(world.io.get_executor(), std::move(server_options), std::move(router), &readiness, quiet("http"));
    dannan::listen::ListenerConfig config;
    config.name = "https";
    config.host = "127.0.0.1";
    listener = std::make_unique<dannan::listen::StreamListener>(world.io, config, &time);
    server->serve(*listener);
  }

  // One exchange over a connection of its own.
  Answer exchange(bhttp::verb method, const std::string& target, const Fields& fields = {}) {
    auto injected = listener->inject(world.io.get_executor());
    auto client = std::shared_ptr<dannan::listen::Carrier>(std::move(injected.client));
    auto request = std::make_shared<bhttp::request<bhttp::string_body>>(method, target, 11);
    request->set(bhttp::field::host, "git.example.org");
    for (const auto& [name, value] : fields) request->set(name, value);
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
    return parser->release();
  }
  Answer get(const std::string& target, const Fields& fields = {}) { return exchange(bhttp::verb::get, target, fields); }
  Answer whoami(const std::string& authorization) { return get("/api/v1/whoami", {{"Authorization", authorization}}); }

  FixedWall wall;
  dannan::test::TempDir plugin;
  dannan::storage::PosixFileSystem disk;
  dannan::status::Readiness readiness{&wall};
  std::atomic<uint64_t> faults{0};
  std::atomic<uint64_t> damaged{0};
  std::shared_ptr<const directory::Directory> names;
  std::string administers;
  std::string only_writes;
  const dannan::admin::ListSpec<dannan::admin::ClusterMember> spec = dannan::admin::cluster_spec();
  dannan::admin::VectorSource<dannan::admin::ClusterMember> members{
      spec, [] { return std::vector<dannan::admin::ClusterMember>{{"node-0", "192.0.2.1:7447", "up", "0.2.0"}}; }};
  std::optional<TokenVerifier> ours;
#ifdef ILMARINEN_LUGH
  static constexpr const char* issuer = "https://lugh.example.org";
  void keys_are_read() { ASSERT_EQ(tokens.set_keys(issuer, lugh::client::testing::jwks(key, "k1")), 1u); }
  std::string lugh_token(const std::string& audience, const std::string& scope) {
    return "Bearer " +
           lugh::client::testing::sign_access_token(
               key, "k1",
               {{"iss", issuer}, {"sub", "u1"}, {"aud", audience}, {"client_id", "console"}, {"exp", now_ms / 1000 + 60}, {"jti", "j1"}, {"scope", scope}});
  }
  const dannan::identity::SigningKey key = dannan::identity::SigningKey::generate(dannan::identity::SigningAlgorithm::ed25519);
  lugh::client::Verifier tokens{{issuer}, wall};
  lugh::client::AdminVerifier lughs{tokens, "ilmarinen"};
#endif
  std::optional<dannan::admin::FirstOf> verifier;
  std::optional<dannan::http::StaticSite> site;
  std::shared_ptr<http::GitService> git;
  std::unique_ptr<dannan::admin::Api> api;
  std::unique_ptr<dannan::admin::Common> common;
  std::unique_ptr<dannan::listen::StreamListener> listener;
  std::unique_ptr<dannan::http::Server> server;
};

// --- 3: who is asking -------------------------------------------------------

TEST_F(AdminRoutesTest, AnAdministratorsTokenReadsWhoItIs) {
  const auto answer = whoami(administers);
  EXPECT_EQ(answer.result_int(), 200u) << answer.body();
  EXPECT_EQ(value_of(answer).at("scopes"), json::value(json::array{"ilmarinen:admin"}));
}

TEST_F(AdminRoutesTest, ATokenThatDoesNotAdministerIsForbiddenAndNoneIsUnauthorized) {
  const auto other = whoami(only_writes);
  EXPECT_EQ(other.result_int(), 403u);
  EXPECT_EQ(code_of(other), "forbidden");
  const auto none = get("/api/v1/whoami");
  EXPECT_EQ(none.result_int(), 401u);
  EXPECT_EQ(code_of(none), "unauthorized");
  EXPECT_EQ(whoami("Bearer ilm_nobody").result_int(), 401u);
}

#ifdef ILMARINEN_LUGH
TEST_F(AdminRoutesTest, LughsTokenForThisServiceIsTaken) {
  keys_are_read();
  const auto answer = whoami(lugh_token("ilmarinen", "ilmarinen:read other:admin"));
  EXPECT_EQ(answer.result_int(), 200u) << answer.body();
  EXPECT_EQ(value_of(answer).at("subject"), json::value("u1"));
  EXPECT_EQ(value_of(answer).at("scopes"), json::value(json::array{"ilmarinen:read"}));
}

TEST_F(AdminRoutesTest, LughsTokenForAnotherServiceIsUnauthorized) {
  keys_are_read();
  const auto answer = whoami(lugh_token("elsewhere", "ilmarinen:read"));
  EXPECT_EQ(answer.result_int(), 401u);
  EXPECT_EQ(code_of(answer), "unauthorized");
}

TEST_F(AdminRoutesTest, BeforeLughsKeysAreReadItsTokenIsUnavailableAndOursAreAnswered) {
  const auto answer = whoami(lugh_token("ilmarinen", "ilmarinen:read"));
  EXPECT_EQ(answer.result_int(), 503u);
  EXPECT_EQ(code_of(answer), "unavailable");
  EXPECT_EQ(whoami(administers).result_int(), 200u);
  // Ours to refuse too: a token of our kind that names nobody is not "ask again".
  EXPECT_EQ(whoami("Bearer ilm_nobody").result_int(), 401u);
}
#endif

// --- 4: the console's origin ------------------------------------------------

TEST_F(AdminRoutesTest, TheConsolesOriginIsAllowedOnEveryAnswerItReads) {
  const Fields from_console{{"Origin", console}};
  const auto read = get("/api/v1/whoami", {{"Origin", console}, {"Authorization", administers}});
  EXPECT_EQ(read.result_int(), 200u);
  EXPECT_EQ(allowed_origin(read), console);
  const auto refused = get("/api/v1/whoami", from_console);
  EXPECT_EQ(refused.result_int(), 401u);
  EXPECT_EQ(allowed_origin(refused), console);
  for (const std::string path : {"/.well-known/tir-admin.json", "/admin/plugin-3f9c.js"}) {
    const auto answer = get(path, from_console);
    EXPECT_EQ(answer.result_int(), 200u) << path;
    EXPECT_EQ(allowed_origin(answer), console) << path;
    EXPECT_EQ(answer[bhttp::field::vary], "Origin") << path;
  }
}

TEST_F(AdminRoutesTest, AnotherOriginIsNotAllowed) {
  for (const std::string path : {"/api/v1/whoami", "/.well-known/tir-admin.json", "/admin/plugin-3f9c.js"})
    EXPECT_EQ(allowed_origin(get(path, {{"Origin", elsewhere}, {"Authorization", administers}})), "") << path;
}

TEST_F(AdminRoutesTest, APreflightNeedsNoCredential) {
  const auto answer = exchange(bhttp::verb::options, "/api/v1/whoami",
                               {{"Origin", console}, {"Access-Control-Request-Method", "GET"}, {"Access-Control-Request-Headers", "authorization"}});
  EXPECT_EQ(answer.result_int() / 100, 2u) << answer.result_int();
  EXPECT_EQ(allowed_origin(answer), console);
}

// --- 5: the plugin ----------------------------------------------------------

TEST_F(AdminRoutesTest, TheManifestIsAskedForEachTimeAndItsModuleIsKept) {
  const auto manifest = get("/.well-known/tir-admin.json");
  ASSERT_EQ(manifest.result_int(), 200u) << manifest.body();
  EXPECT_EQ(manifest[bhttp::field::cache_control], "no-cache");
  const auto module = get(std::string(value_of(manifest).at("entry").as_string()));
  EXPECT_EQ(module.result_int(), 200u);
  EXPECT_EQ(module.body(), module_text);
  EXPECT_EQ(module[bhttp::field::content_type], "text/javascript; charset=utf-8");
  EXPECT_NE(std::string(module[bhttp::field::cache_control]).find("immutable"), std::string::npos) << module[bhttp::field::cache_control];
}

// --- 6: git beside it -------------------------------------------------------

TEST_F(AdminRoutesTest, AnOwnerNamedAdminIsStillGits) {
  const auto answer = get("/admin/project.git/info/refs?service=git-upload-pack");
  EXPECT_EQ(answer.result_int(), 401u);
  EXPECT_EQ(std::string(answer[bhttp::field::www_authenticate]).substr(0, 5), "Basic");
}

TEST_F(AdminRoutesTest, APathNoRouteMatchesIsTheKitsNotFound) {
  const auto answer = get("/api/v1/nothing-here");
  EXPECT_EQ(answer.result_int(), 404u);
  EXPECT_EQ(code_of(answer), "not_found");
}

// --- 7: ready or not --------------------------------------------------------

TEST_F(AdminRoutesTest, ANodeThatIsNotReadySaysSoOnBothAndWhyOnlyBehindACredential) {
  EXPECT_EQ(get("/health").result_int(), 200u);
  EXPECT_EQ(get("/ready").result_int(), 200u);
  readiness.set("ilmarinen.shards", dannan::status::Health::not_ready, "shard 7 is behind");
  EXPECT_EQ(get("/health").result_int(), 503u);
  const auto ready = get("/ready");
  EXPECT_EQ(ready.result_int(), 503u);
  EXPECT_NE(ready.body().find("ilmarinen.shards"), std::string::npos) << ready.body();
  EXPECT_EQ(ready.body().find("shard 7"), std::string::npos) << ready.body();
  const auto node = get("/api/v1/node", {{"Authorization", administers}});
  EXPECT_EQ(node.result_int(), 200u);
  EXPECT_NE(node.body().find("shard 7 is behind"), std::string::npos) << node.body();
}

}  // namespace
}  // namespace ilmarinen::admin
