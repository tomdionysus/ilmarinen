//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// ilmarinend: one node of Ilmarinen, a Dannan node with its Dagda store. Every node is the same;
// there is no node of any other kind. Its main is Dannan's node-program helper: the settings
// (cluster.*, log.*, node.* and Ilmarinen's own, ilmarinen/node/settings.h; `ilmarinend --help`
// lists them), the node, signals and the drain. This is the composition root (design, section 3):
// every component is made here and given its collaborators.
//
// Serving, it opens the directory and waits for the cluster's shard count (node/await_shards.h),
// then opens the K shard spaces; until they are open its readiness check `ilmarinen.repos` is not
// ready, saying why, and it stays not ready until every shard space and the directory's has caught
// up with its peers and taken their heads (node/caught_up_gate.h). Smart HTTP (http/git_service.h) is served on the HTTPS listener from the
// directory's opening, every git route answering 503 until the shard spaces are open, beside the
// REST API (api/service.h), which makes repositories only once they are; Dannan's
// GET /health on the same listener says the node's readiness to the load balancer. A reload
// signal reloads the listener's certificate. The drain (node/service_drain.h) says not ready, serves
// on for https.drain_grace_ms while the load balancers mark the node down, then stops the server,
// waiting for the exchanges in flight; a refill of the node's stores (repo/refill.h), which may run
// for minutes, is ended first. Once the shard spaces are open, the purge (repo/purge.h) removes what
// deleted repositories held: those marked before the start, and each one the API deletes. Once the
// node is ready, the index walk (directory/index_walk.h) indexes the tokens and keys of older builds.
//
// `ilmarinend init` makes the cluster once (node/init.h): run on one node, with its own daemon
// stopped (the store's lock is one process's), it joins as that node, writes the shard count
// (init.shards), makes the administrator (init.admin) and prints its token on standard output,
// once, then exits: 0 once both stand, 1 otherwise, saying why.
//
// The blocking pool is an Asio thread pool of storage.blocking_threads: the pack store takes an
// executor whose threads may block (repo/pack_store.h), each of its calls bounded by Dagda's control
// call bound and by its pieces in flight. Dannan's WorkerPool, whose class gates order background
// work against foreground, is for repack when it comes.

#include <algorithm>
#include <boost/asio/thread_pool.hpp>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "dagda/context.h"
#include "dagda/domain/storage_key.h"
#include "dagda/domain/wrap.h"
#include "dagda/node.h"
#include "dagda/store/local_store_files.h"
#include "dannan/admin/api.h"
#include "dannan/admin/common.h"
#include "dannan/admin/dannan_routes.h"
#include "dannan/admin/lists.h"
#include "dannan/admin/sign_on.h"
#include "dannan/config/environment.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/crypto/algorithm.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/encoding/base.h"
#include "dannan/http/server.h"
#include "dannan/http/static_site.h"
#include "dannan/json/json.h"
#include "dannan/listen/certificates.h"
#include "dannan/listen/listener.h"
#include "dannan/storage/file_system.h"
#include "dannan/supervise/node_program.h"
#include "ilmarinen/admin/cluster_members.h"
#include "ilmarinen/admin/node_health.h"
#include "ilmarinen/admin/plugin_manifest.h"
#include "ilmarinen/admin/token_verifier.h"
#include "ilmarinen/api/service.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/directory/index_walk.h"
#include "ilmarinen/http/git_service.h"
#include "ilmarinen/http/tls.h"
#include "ilmarinen/node/await_shards.h"
#include "ilmarinen/node/caught_up_gate.h"
#include "ilmarinen/node/counters.h"
#include "ilmarinen/node/figures.h"
#include "ilmarinen/node/init.h"
#include "ilmarinen/node/peer_check.h"
#include "ilmarinen/node/refusals_log.h"
#include "ilmarinen/node/service_drain.h"
#include "ilmarinen/node/settings.h"
#include "ilmarinen/node/shard_opening.h"
#include "ilmarinen/repo/control_claims.h"
#include "ilmarinen/repo/copy_census.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/purge.h"
#include "ilmarinen/repo/refill.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/repo/shard.h"
#include "ilmarinen/repo/spool_files.h"
#include "ilmarinen/version.h"
#ifdef ILMARINEN_LUGH
#include "lugh/client/admin_verifier.h"
#include "lugh/client/relying_party.h"
#endif

namespace {

using namespace ilmarinen;

// Each open and read at start; init's write may be the directory's first commit, which surveys
// the peers.
constexpr std::chrono::milliseconds open_deadline{60000};
constexpr std::chrono::milliseconds init_deadline{120000};
// The registers the index walk (directory/index_walk.h) reads at a time.
constexpr size_t index_page = 256;
constexpr const char* readiness_check = "ilmarinen.repos";
// The administration API's service (dannan/admin/api.h): its scopes' prefix, and the audience a
// Lugh's access token must name.
constexpr const char* admin_service = "ilmarinen";
// The node's counters line (node/counters.h), once a minute.
constexpr std::chrono::milliseconds counters_period{60000};
// What the HTTP server refuses by itself is logged at most once in this (node/refusals_log.h).
constexpr std::chrono::milliseconds refusals_period{60000};

// What the node serves from, once the shard spaces are open: written once, from the io context.
struct Serving {
  dannan::contract::Mutex mutex;
  std::shared_ptr<const repo::Repositories> repositories DANNAN_GUARDED_BY(mutex);
  // The gate into service, from the spaces' opening until it is ready or the node stops.
  std::shared_ptr<node::CaughtUpGate> gate DANNAN_GUARDED_BY(mutex);
  // The gate's port onto the store's heads; stopped, the gate asks it nothing more.
  std::unique_ptr<node::DagdaGateHeads> gate_heads DANNAN_GUARDED_BY(mutex);
  std::shared_ptr<repo::Refill> refill DANNAN_GUARDED_BY(mutex);
  // Removes what deleted repositories held.
  std::shared_ptr<repo::Purge> purge DANNAN_GUARDED_BY(mutex);
  // Indexes the tokens and keys a build before 0.1.2 wrote.
  std::shared_ptr<ilmarinen::directory::IndexWalk> index_walk DANNAN_GUARDED_BY(mutex);

  // Ends a refill under way between two objects.
  void stop_refill() {
    dannan::contract::Lock lock(mutex);
    if (refill) refill->stop();
  }
};

template <class T, class Start>
T wait_for(Start&& start) {
  auto promise = std::make_shared<std::promise<T>>();
  auto future = promise->get_future();
  start([promise](T value) { promise->set_value(std::move(value)); });
  return future.get();
}

// The directory's space opened on this node, waited for: the host runs on the main thread.
std::shared_ptr<const ilmarinen::directory::Directory> open_directory(dagda::Context& context, boost::asio::any_io_executor executor) {
  using Opened = std::pair<std::shared_ptr<const ilmarinen::directory::Directory>, std::string>;
  auto opened = wait_for<Opened>([&](auto done) {
    ilmarinen::directory::Directory::open(
        context, open_deadline, executor,
        [done](std::shared_ptr<const ilmarinen::directory::Directory> got, std::string why) { done({std::move(got), std::move(why)}); });
  });
  if (!opened.first) throw std::runtime_error(opened.second);
  return std::move(opened.first);
}

// Every object the spaces name, fetched to this node's own stores when an operator asks.
std::shared_ptr<repo::Refill> make_refill(dagda::Node& store, std::shared_ptr<repo::PackStore> packs, const std::vector<dagda::heads::SpaceId>& shards,
                                          const dannan::contract::TimeSource& time, boost::asio::any_io_executor blocking) {
  auto& context = store.context();
  const repo::LocalStore control{[&context](const dagda::store::ObjectId& id) { return context.control().has(id); },
                                 [&context](const dagda::store::ObjectId& id) { return context.control().ensure_local(id); }};
  const repo::LocalStore data{[&context](const dagda::store::ObjectId& id) { return context.objects().has(id); },
                              [&context](const dagda::store::ObjectId& id) { return context.objects().ensure_local(id); }};
  return std::make_shared<repo::Refill>(*store.spaces(), std::make_shared<const repo::ShardOwner>(), shards, std::move(packs), control, data, time,
                                        std::move(blocking));
}

// This node's figures: the store's as Dagda last published them, and the server's now. The
// server may have stopped before the last request is answered: then its count is not known.
std::function<node::Figures()> node_figures(dagda::Node& store, const dannan::status::Surface& surface, const std::vector<node::NamedSpace>& spaces,
                                            std::weak_ptr<const dannan::http::Server> server, size_t requests_limit) {
  std::vector<node::PublishedSpace> published;
  for (const auto& space : spaces) {
    // Every space here is open, so it has an exchange; one without is shown with nothing known.
    const auto* exchange = store.spaces()->exchange(space.id);
    published.push_back({space.name, exchange ? exchange->name() : std::string()});
  }
  return [&surface, published = std::move(published), server = std::move(server), requests_limit] {
    auto figures = node::store_figures(surface.snapshot(), published);
    if (const auto serving = server.lock()) figures.requests_in_flight = serving->in_flight();
    figures.requests_limit = requests_limit;
    return figures;
  };
}

// What an operator asks of this node over the REST API, in every space it serves.
std::shared_ptr<const api::NodeChecks> node_checks(dagda::Node& store, dannan::Context& host, const std::vector<dagda::heads::SpaceId>& shards,
                                                   const dagda::heads::SpaceId& directory, std::shared_ptr<const repo::Refill> refill,
                                                   std::weak_ptr<const dannan::http::Server> server, size_t requests_limit,
                                                   const dannan::contract::TimeSource& time, boost::asio::any_io_executor blocking) {
  std::vector<node::NamedSpace> spaces{{"directory", directory}};
  for (size_t i = 0; i < shards.size(); ++i) spaces.push_back({"shard " + std::to_string(i), shards[i]});
  auto& context = store.context();
  auto peers = std::make_shared<const node::PeerCheck>(
      spaces,
      [&context](const dagda::heads::SpaceId& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                 std::function<void(dagda::CaughtUp)> done) {
        context.heads().caught_up(space, dagda::heads::Freshness::fresh, deadline, std::move(executor), std::move(done));
      },
      time);
  auto claims = std::make_shared<const repo::ControlClaims>(
      *store.spaces(), std::make_shared<const repo::ShardOwner>(), shards,
      [&context](std::vector<dagda::store::ObjectId> ids, dagda::contract::RetentionDot dot, std::chrono::milliseconds deadline,
                 boost::asio::any_io_executor executor, std::function<void(dagda::ClaimEvidence)> done) {
        context.claims().retain(dagda::contract::RetentionClass::control, std::move(ids), dot, {}, deadline, std::move(executor), std::move(done),
                                dagda::Context::Claims::Scope::every_node);
      },
      [&context](const dagda::store::ObjectId& id) { return context.claims().retained(dagda::contract::RetentionClass::control, id); }, time,
      std::move(blocking));
  auto figures = node_figures(store, host.status(), spaces, std::move(server), requests_limit);
  return std::make_shared<const api::NodeChecks>(
      api::NodeChecks{host.identity().id(), std::move(spaces), std::move(peers),
                      [&store] { return api::OwedCopies{store.store().owed_count(), store.store().control_owed_count()}; }, std::move(figures),
                      std::move(claims), std::move(refill), time});
}

}  // namespace

int main(int argc, char** argv) {
  // What stands for everything outside the process; all of it outlives the store and the services.
  const dannan::config::ProcessEnvironment environment;
  // The one steady time source every deadline below is measured by.
  const dannan::contract::SteadyTimeSource steady_time;
  const dannan::contract::SystemWallClock wall;
  dannan::storage::PosixFileSystem files;
  dagda::store::PosixLocalStoreFiles store_files;
  const dannan::crypto::openssl::StandardSuite crypto;
  const auto& suite = crypto.suite();
  const dagda::domain::WrapSuite wrap{suite.exchange, suite.kdf, suite.frames, suite.entropy, suite.verifier, suite.hash};

  dannan::supervise::ProgramSpec spec;
  spec.name = "ilmarinend";
  spec.prefix = std::string(node::settings_prefix);
  spec.version = kVersion;
  spec.default_config = node::default_config;
  spec.settings = [](dannan::config::Reader& reader) { node::add_settings(reader); };

  // Read and checked before any node is built, so a setting that cannot be used stops the start
  // (exit 2), naming it.
  node::NodeSettings settings;
  dagda::NodeOptions store_options;
  std::shared_ptr<const dagda::domain::StorageKey> storage_key;
  repo::PackStoreOptions pack_options;
  // The Tir Admin plugin's manifest; empty: the node offers none.
  dannan::json::object plugin_manifest;
  std::string cluster_id;
  std::chrono::milliseconds clock_offset_bound{0};
  spec.configure = [&](const dannan::config::Settings& read, dannan::NodeConfig& config) {
    node::require_node(read, config);
    settings = node::node_settings(read, config);
#ifndef ILMARINEN_LUGH
    if (!settings.lugh.issuers.empty()) throw dannan::config::ConfigError("lugh.issuers: this ilmarinend was built without Lugh's sign-on (ILMARINEN_LUGH)");
#endif
    if (settings.admin.plugin) {
      try {
        plugin_manifest = ilmarinen::admin::read_plugin_manifest(files, *settings.admin.plugin).document();
      } catch (const std::runtime_error& error) {
        throw dannan::config::ConfigError(std::string("admin.plugin_path: ") + error.what());
      }
    }
    if (config.key) cluster_id = dannan::encoding::hex(config.key->cluster_id());
    clock_offset_bound = config.clock_offset_bound;
    store_options = node::store_options(read, config);
    store_options.wall = &wall;
    store_options.files = &files;
    store_options.store_files = &store_files;
    storage_key = node::storage_key(read, files, dannan::crypto::openssl::EvpHash(dannan::crypto::algorithm::sha256),
                                    std::make_shared<const dannan::crypto::openssl::EvpHkdf>(dannan::crypto::algorithm::sha256));
    pack_options = node::pack_options(store_options);
  };
  // The store is made on the Dannan node before it starts, registering Dagda's message types
  // before the routes freeze.
  std::unique_ptr<dagda::Node> store;
  spec.prepare = [&](dannan::Node& built) { store = std::make_unique<dagda::Node>(built.context(), wrap, storage_key, std::move(store_options)); };

  // The requests that ended on a fault: counted by the git service, read by
  // the counters line; declared before both, so it outlives them.
  std::atomic<uint64_t> faults{0};
  // The requests that found damaged stored state, likewise.
  std::atomic<uint64_t> damage{0};
  // The node's spool files, on its disk; it outlives the git service.
  repo::FileSpool spool;
  // What the git service names its spool files from; it outlives the service.
  const repo::Entropy entropy = [&suite](std::span<uint8_t> out) { suite.entropy.fill(out); };
  std::unique_ptr<node::CountersLog> counters;
  std::unique_ptr<boost::asio::thread_pool> blocking;
  std::shared_ptr<repo::PackStore> packs;
  std::shared_ptr<repo::Maintenance> maintenance;
  std::shared_ptr<const ilmarinen::directory::Directory> directory;
  // The wait's port onto the store's heads; stopped, the wait asks it nothing more.
  std::unique_ptr<node::DagdaGateHeads> awaiting_heads;
  std::shared_ptr<node::AwaitShards> awaiting;
  Serving serving;
  std::shared_ptr<node::ShardOpening> opening;
  std::shared_ptr<http::GitService> git;
  std::shared_ptr<api::ApiService> api_service;
  // The administration kit's routes, each part outliving those below it: who a bearer is, the Api,
  // Dannan's routes, the plugin's files and the routes every service answers.
  std::optional<ilmarinen::admin::TokenVerifier> token_verifier;
#ifdef ILMARINEN_LUGH
  std::optional<lugh::client::RelyingParty> relying_party;
  std::optional<lugh::client::AdminVerifier> lugh_verifier;
#endif
  std::optional<dannan::admin::FirstOf> verifier;
  std::optional<dannan::admin::Api> admin_api;
  std::optional<dannan::admin::DannanRoutes> dannan_routes;
  const auto members_spec = dannan::admin::cluster_spec();
  std::optional<dannan::admin::VectorSource<dannan::admin::ClusterMember>> members;
  std::optional<dannan::http::StaticSite> plugin_site;
  std::optional<dannan::admin::Common> common_routes;
  std::shared_ptr<dannan::listen::Certificates> certificates;
  std::unique_ptr<dannan::listen::StreamListener> listener;
  std::shared_ptr<node::RefusalsLog> refusals;
  // Shared only so that what is asked of it late can tell that it is gone.
  std::shared_ptr<dannan::http::Server> server;

  const auto serve = [&](dannan::supervise::Program& program) {
    auto& context = program.context();
    auto log = program.logger("ilmarinen.node");
    // In this order before the node stops: the listener and the server, the wait, then what
    // serves, and maintenance stopped (its runs in flight call the store no more: Dagda's parts
    // are valid only while it runs), so nothing new reaches the store; then the store stopped, which answers every call
    // still in flight on the executor that call named, the blocking pool's among them, so that
    // pool is still alive; then the pool joined, its threads ending on those answers rather than
    // waiting on a store that answers only once stopped (law 4); then the store gone.
    // First of all the shard spaces' opening, whose answer reaches what is reset here.
    program.on_stop([&] {
      if (opening) opening->stop();
      counters.reset();
      serving.stop_refill();
      if (listener) listener->stop();
      server.reset();
      listener.reset();
      refusals.reset();
      git.reset();
      api_service.reset();
      common_routes.reset();
      plugin_site.reset();
      members.reset();
      dannan_routes.reset();
      admin_api.reset();
      verifier.reset();
#ifdef ILMARINEN_LUGH
      if (relying_party) relying_party->stop();
      lugh_verifier.reset();
      relying_party.reset();
#endif
      token_verifier.reset();
      if (awaiting) awaiting->stop();
      awaiting.reset();
      awaiting_heads.reset();
      // Stopped with no lock held: each stop waits for what it has running.
      std::shared_ptr<node::CaughtUpGate> gate;
      std::shared_ptr<repo::Purge> purge;
      std::shared_ptr<ilmarinen::directory::IndexWalk> walk;
      {
        dannan::contract::Lock lock(serving.mutex);
        gate = std::move(serving.gate);
        purge = std::move(serving.purge);
        walk = std::move(serving.index_walk);
      }
      if (gate) gate->stop();
      gate.reset();
      // After the gate, which starts the walk.
      if (purge) purge->stop();
      purge.reset();
      if (walk) walk->stop();
      walk.reset();
      {
        dannan::contract::Lock lock(serving.mutex);
        serving.gate_heads.reset();
        serving.refill.reset();
        serving.repositories.reset();
      }
      opening.reset();
      directory.reset();
      if (maintenance) maintenance->stop();
      maintenance.reset();
      packs.reset();
      if (store) store->stop();
      if (blocking) blocking->join();
      blocking.reset();
      store.reset();
    });
    store->context().require_version(dagda::context_version);

    std::error_code made;
    std::filesystem::create_directories(settings.spool, made);
    if (made) throw std::runtime_error("the spool directory " + settings.spool.string() + " could not be made: " + made.message());
    // A push's or an LFS upload's spool left by a crash or a power loss goes before anything
    // serves; no request is open yet.
    const auto swept = repo::sweep_request_spools(spool, settings.spool);
    if (!swept.finished)
      log.warn(swept.why);
    else if (swept.removed > 0 || swept.left > 0)
      log.info("removed " + std::to_string(swept.removed) + " leftover request spool files from " + settings.spool.string() +
               (swept.left > 0 ? "; " + std::to_string(swept.left) + " could not be removed" : ""));
    blocking = std::make_unique<boost::asio::thread_pool>(settings.blocking_threads);
    auto& dannan_node = program.node();
    packs = std::make_shared<repo::PackStore>(store->context(), dannan_node.memory(), steady_time, blocking->get_executor(), pack_options);
    repo::MaintenanceOptions maintenance_options;
    maintenance_options.repack.spool = settings.spool;
    maintenance = repo::Maintenance::make(
        store->context(), [&context] { return context.nodes().members().size(); }, packs, spool, blocking->get_executor(), program.logger("ilmarinen.maint"),
        maintenance_options);
    counters = std::make_unique<node::CountersLog>(
        [&context](std::chrono::milliseconds delay, std::function<void()> fn) { context.time().after(delay, std::move(fn)); }, counters_period,
        node::CountersLog::Sources{[&context] { return context.budget().stats(); }, [&dannan_node] { return dannan_node.client_stats(); },
                                   [&faults] { return faults.load(std::memory_order_relaxed); }, [&damage] { return damage.load(std::memory_order_relaxed); }},
        [counters_log = program.logger("ilmarinen.counters")](std::string line) { counters_log.info(line); });
    counters->start();

    if (!settings.https.listener.tls) throw dannan::config::ConfigError("https.tls.certificate and https.tls.key are required: ilmarinend serves TLS only");
    directory = open_directory(store->context(), program.io().get_executor());
    context.readiness().set(readiness_check, dannan::status::Health::not_ready, "waiting for the cluster's shard count");

    // Smart HTTP, answering 503 until the shard spaces are open.
    http::GitServiceOptions git_options;
    git_options.agent = std::string("ilmarinen/") + kVersion;
    git_options.spool = settings.spool;
    git_options.idle = settings.https.idle;
    git_options.public_url = settings.https.public_url;
    git_options.lfs_max_object_bytes = settings.lfs_max_object_bytes;
    git_options.v2_request.max_prefixes = settings.ls_refs_max_prefixes;
    if (settings.lfs_max_object_bytes > repo::lfs_pieces_max * pack_options.piece_bytes)
      throw dannan::config::ConfigError("lfs.max_object_bytes is past what " + std::to_string(repo::lfs_pieces_max) + " pieces of this node's extent size, " +
                                        std::to_string(pack_options.piece_bytes) + " bytes, hold");
    git = http::GitService::make(directory, packs, program.io().get_executor(), blocking->get_executor(), git_options, program.logger("ilmarinen.http"), faults,
                                 damage, spool, entropy, &wall, maintenance);
    api::ApiOptions api_options;
    api_options.public_url = settings.https.public_url;
    api_service = api::ApiService::make(directory, program.io().get_executor(), api_options, program.logger("ilmarinen.api"), faults, damage, &wall);

    // The administration API by Dannan's kit (TODO/2026-12-24-plugin-api.md). A token of ours,
    // `ilm_`, is ours alone to judge, so no Lugh sees one nor answers for it.
    token_verifier.emplace(directory, wall, api_options.lookup);
    std::vector<dannan::admin::FirstOf::Entry> verifiers{{*token_verifier, "ilm_"}};
#ifdef ILMARINEN_LUGH
    if (!settings.lugh.issuers.empty()) {
      lugh::client::RelyingParty::Settings trusted;
      trusted.issuers = settings.lugh.issuers;
      trusted.audience = admin_service;
      if (settings.lugh.ca) trusted.ca_path = settings.lugh.ca->string();
      trusted.tls = http::client_tuning(settings.lugh.key_exchange, settings.lugh.certificate, program.logger("ilmarinen.lugh"));
      relying_party.emplace(program.io(), std::move(trusted), steady_time, wall, environment);
      lugh_verifier.emplace(relying_party->verifier(), admin_service);
      verifiers.push_back({*lugh_verifier, {}});
      relying_party->start();
    }
#endif
    verifier.emplace(std::move(verifiers));
    dannan::admin::ApiOptions admin_options;
    admin_options.service = admin_service;
    admin_options.version = kVersion;
    admin_options.cors_origins = settings.admin.cors_origins;
    admin_api.emplace(std::move(admin_options), *verifier, steady_time, wall, program.io().get_executor(), program.logger("ilmarinen.admin"));
    dannan_routes.emplace(
        *admin_api, context.nodes(), context.hlc(), context.time().source(), wall, [&dannan_node] { return dannan_node.votes(); }, clock_offset_bound);
    members.emplace(members_spec, [&] { return ilmarinen::admin::cluster_members(dannan_routes->members(), context.nodes().roster()); });
    const std::string version = kVersion;
    context.nodes().advertise(ilmarinen::admin::version_advert, dannan::net::Bytes(version.begin(), version.end()));
    dannan::admin::CommonOptions common_options;
    common_options.cluster_id = cluster_id;
    common_options.node_id = dannan::identity::to_string(context.identity().id());
    common_options.version = version;
    common_options.manifest = plugin_manifest;
    if (settings.admin.plugin) {
      dannan::http::StaticSiteOptions site;
      site.root = *settings.admin.plugin;
      // A module's name carries its content's hash.
      site.immutable_prefix = "/plugin-";
      site.blocking = blocking->get_executor();
      plugin_site.emplace(std::move(site), files);
      common_options.module_prefix = ilmarinen::admin::plugin_prefix;
    }
    common_routes.emplace(
        std::move(common_options), *admin_api, steady_time, [&context] { return ilmarinen::admin::node_ready(context.readiness()); },
        [&context] { return ilmarinen::admin::node_checks(context.readiness()); }, *members, plugin_site ? &*plugin_site : nullptr);

    // The first route that matches wins, so an owner named `admin` is git's; the kit's Api comes
    // last, as it answers whatever none of them does.
    dannan::http::Router router;
    api_service->route(router);
    git->route(router);
    common_routes->install(router);
    admin_api->install(router);
    dannan::http::ServerOptions server_options;
    server_options.time = &steady_time;
    server_options.trusted_proxies = settings.https.trusted_proxies;
    const auto requests_limit = server_options.in_flight;
    refusals = std::make_shared<node::RefusalsLog>(
        [&context](std::chrono::milliseconds delay, std::function<void()> fn) { context.time().after(delay, std::move(fn)); }, refusals_period,
        [server_log = program.logger("ilmarinen.server")](std::string line) { server_log.warn(line); });
    server_options.error_body = node::RefusalsLog::answerer(refusals);
    // With a logger, Dannan WARNs on each exchange dropped unanswered or before its answer ended.
    server = std::make_shared<dannan::http::Server>(program.io().get_executor(), std::move(server_options), std::move(router), &context.readiness(),
                                                    program.logger("ilmarinen.server"));
    certificates = std::make_shared<dannan::listen::Certificates>(*settings.https.listener.tls);
    dannan::listen::ListenerConfig https;
    https.name = "https";
    if (!settings.https.listener.address.empty()) https.host = settings.https.listener.address;
    https.port = settings.https.listener.port;
    https.certificates = certificates;
    https.tls.alpn = {"http/1.1"};
    https.tls.tuning = http::server_tuning(settings.https.key_exchange, settings.https.certificate, program.logger("ilmarinen.tls"));
    https.proxies = settings.https.trusted_proxies;
    listener = std::make_unique<dannan::listen::StreamListener>(program.io(), std::move(https), &steady_time);
    server->serve(*listener);
    log.info("serving smart HTTP on port " + std::to_string(listener->port()));
    program.on_reload([&, log] {
      try {
        certificates->reload();
        log.info("the HTTPS certificate is reloaded");
      } catch (const std::exception& error) {
        log.error(std::string("the HTTPS certificate could not be reloaded; the old one stays: ") + error.what());
      }
    });
    // Dannan's drain has already said the node is draining; the check says so too, then the
    // server serves on for the grace (https.drain_grace_ms, HAProxy's (fall + 1) x inter).
    auto drain = std::make_shared<node::ServiceDrain>(
        [&context](std::chrono::milliseconds delay, std::function<void()> fn) { context.time().after(delay, std::move(fn)); }, settings.https.drain_grace,
        [&context] { context.readiness().set(readiness_check, dannan::status::Health::not_ready, "stopping"); },
        [&](std::function<void()> done) {
          if (!server) return done();
          server->stop(std::move(done));
        });
    program.on_drain([&serving, drain, log](dannan::contract::Deadline, std::function<void()> done) {
      serving.stop_refill();
      log.info("draining: not ready, serving on for the grace before the listener closes");
      drain->drain(std::move(done));
    });
    // Maintenance's runs call the store no more but to release the leases they hold, while the
    // store still runs, so that another node maintains those repositories at once.
    program.on_drain([&maintenance](dannan::contract::Deadline within, std::function<void()> done) {
      if (!maintenance) return done();
      maintenance->drain(within, std::move(done));
    });
    auto* program_ptr = &program;
    const std::weak_ptr<const dannan::http::Server> serving_server = server;
    opening = std::make_shared<node::ShardOpening>(
        [&, program_ptr](uint32_t shards, node::ShardOpening::Opened done) {
          repo::Repositories::open(store->context(), shards, open_deadline, program_ptr->io().get_executor(), std::move(done));
        },
        [&, program_ptr, log, serving_server, requests_limit](uint32_t shards, std::shared_ptr<const repo::Repositories> repositories, std::string why) {
          if (!repositories) {
            log.error("the shard spaces did not open: " + why);
            context.readiness().set(readiness_check, dannan::status::Health::not_ready, why);
            program_ptr->stop();
            return;
          }
          if (git) git->serve_repositories(repositories);
          auto purge = std::make_shared<repo::Purge>(directory, repositories, wall, blocking->get_executor(), program_ptr->logger("ilmarinen.purge"));
          auto walk = std::make_shared<ilmarinen::directory::IndexWalk>(
              [names = directory](ilmarinen::directory::Owned what, std::optional<std::string> after, boost::asio::any_io_executor executor,
                                  std::function<void(ilmarinen::directory::Indexed)> done) {
                names->index_owned(what, std::move(after), index_page, open_deadline, std::move(executor), std::move(done));
              },
              [&context](std::chrono::milliseconds delay, std::function<void()> fn) { context.time().after(delay, std::move(fn)); },
              program_ptr->io().get_executor(), program_ptr->logger("ilmarinen.index"));
          if (api_service) {
            api_service->serve_owned([walk] { return walk->done(); });
            auto& objects = store->context().objects();
            api_service->serve_repositories(
                repositories, packs,
                std::make_shared<const repo::CopyCensus>(
                    repositories, packs,
                    [&objects](const dagda::store::ObjectId& id, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                               std::function<void(repo::CopyCount)> done) { objects.copies(id, deadline, std::move(executor), std::move(done)); }),
                [purge](const ilmarinen::directory::RepoId& deleted) { purge->ask(deleted); });
          }
          // After the API is given it: a repository deleted until then left its marker, which this reads.
          purge->start();
          auto spaces = repositories->spaces();
          spaces.push_back(directory->space());
          std::vector<std::string> names;
          for (uint32_t shard = 0; shard < shards; ++shard) names.push_back(repo::shard_name(shard));
          names.push_back(ilmarinen::directory::space_name);
          auto refill = make_refill(*store, packs, repositories->spaces(), steady_time, blocking->get_executor());
          if (api_service)
            api_service->serve_node(node_checks(*store, context, repositories->spaces(), directory->space(), refill, serving_server, requests_limit,
                                                steady_time, blocking->get_executor()));
          context.readiness().set(readiness_check, dannan::status::Health::not_ready, "catching up with the peers");
          log.info(std::to_string(shards) + " shard spaces open; catching up with the peers");
          dannan::contract::Lock lock(serving.mutex);
          serving.repositories = std::move(repositories);
          serving.refill = std::move(refill);
          serving.purge = std::move(purge);
          serving.index_walk = walk;
          serving.gate_heads = std::make_unique<node::DagdaGateHeads>(store->context());
          try {
            serving.gate = node::CaughtUpGate::start(
                *serving.gate_heads, std::move(spaces), std::move(names), open_deadline,
                [&context](std::chrono::milliseconds delay, std::function<void()> fn) { context.time().after(delay, std::move(fn)); },
                [&context] { return context.time().now(); }, open_deadline, settings.gate_backoff_most, program_ptr->io().get_executor(),
                [log](std::string waiting) { log.info("not ready yet: " + waiting); },
                [log](node::CaughtUpGate::Level level, std::string what) {
                  if (level == node::CaughtUpGate::Level::warn)
                    log.warn("gate: " + what);
                  else
                    log.info("gate: " + what);
                },
                [&context, log, walk] {
                  context.readiness().set(readiness_check, dannan::status::Health::ready);
                  // Before this it could miss what the peers hold.
                  walk->start();
                  log.info("caught up with the peers in every space; ready");
                });
          } catch (const std::exception& error) {
            log.error(std::string("the caught-up gate could not start: ") + error.what());
            program_ptr->stop();
          }
        });
    awaiting_heads = std::make_unique<node::DagdaGateHeads>(store->context());
    awaiting = node::AwaitShards::start(
        *awaiting_heads, directory->space(),
        [directory](std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                    std::function<void(ilmarinen::directory::Found<ilmarinen::directory::Shards>)> done) {
          directory->shards(deadline, std::move(executor), std::move(done));
        },
        open_deadline, program.io().get_executor(),
        [&context, log](std::string why) {
          log.warn(why);
          context.readiness().set(readiness_check, dannan::status::Health::not_ready, why);
        },
        [opened = opening, log](uint32_t shards) {
          log.info("the cluster has " + std::to_string(shards) + " shards; opening them");
          opened->open(shards);
        });
  };

  // `ilmarinend init`: the helper once more without the word, joining as this node to make the
  // cluster, then stopping.
  spec.commands["init"] = [&](const dannan::config::Settings&) -> int {
    const auto reader = node::program_reader(environment);
    const auto rest = node::arguments_without(reader, std::vector<std::string>(argv + 1, argv + argc), "init");
    if (!rest) throw std::runtime_error("init: the command word could not be told from the flags");
    std::vector<std::string> words{argv[0]};
    words.insert(words.end(), rest->begin(), rest->end());
    std::vector<char*> args;
    for (auto& word : words) args.push_back(word.data());
    args.push_back(nullptr);

    auto init_spec = spec;
    init_spec.commands.clear();
    return dannan::supervise::run_node_program(static_cast<int>(words.size()), args.data(), suite, init_spec, [&](dannan::supervise::Program& program) {
      auto log = program.logger("ilmarinen.init");
      program.on_stop([&] {
        if (store) store->stop();
        store.reset();
      });
      store->context().require_version(dagda::context_version);
      log.info("making the cluster with " + std::to_string(settings.init_shards) + " shards");
      const auto names = open_directory(store->context(), program.io().get_executor());
      const node::Administrator admin{settings.init_admin, static_cast<int64_t>(wall.unix_ms()) * 1'000'000};
      const auto made = wait_for<node::Initialised>(
          [&](auto done) { node::initialise(names, settings.init_shards, admin, init_deadline, program.io().get_executor(), done); });
      if (!made.finished) throw std::runtime_error("init: " + made.why);
      log.info(std::string(made.counted_before ? "the cluster's count was already " : "the cluster is made with ") + std::to_string(made.shards) + " shards");
      if (made.token) {
        // The one time the token's text exists outside the client: on standard output, never in
        // the log.
        const auto text = made.token->reveal();
        std::fwrite(text.data(), 1, text.size(), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
        log.info("the administrator " + made.admin + " is made; its token is printed once, on standard output, and kept nowhere");
      } else {
        log.info("the administrator " + made.admin + " was made before; no token is made");
      }
      program.stop();
    });
  };

  return dannan::supervise::run_node_program(argc, argv, suite, spec, serve);
}
