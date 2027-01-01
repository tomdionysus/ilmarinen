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
// Serving, it opens the directory, reads the cluster's settings (node/cluster_settings.h), which it
// keeps reading as they change, then waits for the cluster's shard count (node/await_shards.h),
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
// deleted repositories held: those marked before the start, each one the API deletes, and once a day
// what is still marked. Once the
// node is ready, the index walk (directory/index_walk.h) indexes the tokens and keys of older builds,
// and the maintenance schedule (repo/maintenance_schedule.h) looks for the repositories owed any.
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
#include <atomic>
#include <boost/asio/thread_pool.hpp>
#include <chrono>
#include <cstdio>
#include <cstdlib>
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
#include "dagda/node.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/http/server.h"
#include "dannan/identity/crypto.h"
#include "dannan/listen/certificates.h"
#include "dannan/listen/listener.h"
#include "dannan/supervise/node_program.h"
#include "ilmarinen/api/service.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/directory/index_walk.h"
#include "ilmarinen/http/git_service.h"
#include "ilmarinen/node/await_shards.h"
#include "ilmarinen/node/caught_up_gate.h"
#include "ilmarinen/node/cluster_settings.h"
#include "ilmarinen/node/counters.h"
#include "ilmarinen/node/figures.h"
#include "ilmarinen/node/init.h"
#include "ilmarinen/node/last_holder.h"
#include "ilmarinen/node/peer_check.h"
#include "ilmarinen/node/refusals_log.h"
#include "ilmarinen/node/service_drain.h"
#include "ilmarinen/node/settings.h"
#include "ilmarinen/node/shard_opening.h"
#include "ilmarinen/repo/control_claims.h"
#include "ilmarinen/repo/copy_census.h"
#include "ilmarinen/repo/maintenance.h"
#include "ilmarinen/repo/maintenance_schedule.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/purge.h"
#include "ilmarinen/repo/refill.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/repo/shard.h"
#include "ilmarinen/repo/spool_files.h"
#include "ilmarinen/version.h"

namespace {

using namespace ilmarinen;

// Each open and read at start; init's write may be the directory's first commit, which surveys
// the peers.
constexpr std::chrono::milliseconds open_deadline{60000};
constexpr std::chrono::milliseconds init_deadline{120000};
// The registers the index walk (directory/index_walk.h) reads at a time.
constexpr size_t index_page = 256;
// The repositories a maintenance walk (repo/maintenance_schedule.h) reads at a time.
constexpr size_t maintenance_page = 256;
constexpr const char* readiness_check = "ilmarinen.repos";
// The node's counters line (node/counters.h), once a minute.
constexpr std::chrono::milliseconds counters_period{60000};
// What the HTTP server refuses by itself is logged at most once in this (node/refusals_log.h).
constexpr std::chrono::milliseconds refusals_period{60000};

// How long a stop waits for the requests it has cut to let go of the services, before the store's
// stop and again after it.
constexpr std::chrono::milliseconds requests_end{10000};

std::string joined(const std::vector<std::string>& names) {
  std::string out;
  for (const auto& name : names) out += (out.empty() ? "" : ", ") + name;
  return out;
}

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
  // Indexes the tokens and keys a build before 0.2.0 wrote.
  std::shared_ptr<ilmarinen::directory::IndexWalk> index_walk DANNAN_GUARDED_BY(mutex);
  // When this node maintains which repository.
  std::shared_ptr<repo::MaintenanceSchedule> maintenance DANNAN_GUARDED_BY(mutex);

  // Nothing more is begun by it; called with no lock held, for it waits for what it has running.
  void stop_maintenance() {
    std::shared_ptr<repo::MaintenanceSchedule> stopping;
    {
      dannan::contract::Lock lock(mutex);
      stopping = std::move(maintenance);
    }
    if (stopping) stopping->stop();
  }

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
std::shared_ptr<const ilmarinen::directory::Directory> open_directory(ilmarinen::directory::DirectoryRegisters& registers,
                                                                      const dannan::contract::TimeSource& time, boost::asio::any_io_executor executor) {
  using Opened = std::pair<std::shared_ptr<const ilmarinen::directory::Directory>, std::string>;
  auto opened = wait_for<Opened>([&](auto done) {
    ilmarinen::directory::Directory::open(
        registers, time, open_deadline, executor,
        [done](std::shared_ptr<const ilmarinen::directory::Directory> got, std::string why) { done({std::move(got), std::move(why)}); });
  });
  if (!opened.first) throw std::runtime_error(opened.second);
  return std::move(opened.first);
}

// When this node maintains which repository, over every one the directory names.
std::shared_ptr<repo::MaintenanceSchedule> make_schedule(std::shared_ptr<repo::Maintenance> maintenance,
                                                         std::shared_ptr<const ilmarinen::directory::Directory> directory,
                                                         std::shared_ptr<const repo::Repositories> repositories, repo::MaintenanceSchedule::After after,
                                                         const dannan::identity::NodeId& self, boost::asio::any_io_executor executor,
                                                         dannan::status::ScopedLogger log) {
  // Its own place in the order of ids, as any random id has one.
  repo::RepoId place;
  std::copy_n(self.bytes.begin(), place.bytes.size(), place.bytes.begin());
  return std::make_shared<repo::MaintenanceSchedule>(
      [maintenance, repositories](const repo::RepoId& id, boost::asio::any_io_executor on, std::function<void(repo::Maintained)> done) {
        maintenance->maintain(repositories, id, std::move(on), std::move(done));
      },
      [maintenance, repositories](const repo::RepoId& id, boost::asio::any_io_executor on, std::function<void(repo::MaintenanceOwed)> done) {
        maintenance->owed(repositories, id, std::move(on), std::move(done));
      },
      [directory](std::optional<repo::RepoId> from, boost::asio::any_io_executor on, std::function<void(repo::RepoPage)> done) {
        using Names = ilmarinen::directory::Listed<ilmarinen::directory::Entry<ilmarinen::directory::Repo>>;
        directory->repos(from, maintenance_page, open_deadline, std::move(on), [done = std::move(done)](Names names) {
          repo::RepoPage page{names.finished, {}, names.complete, names.next ? repo::RepoId::parse(*names.next) : std::nullopt, std::move(names.why)};
          for (const auto& each : names.items) page.repos.push_back(each.record.id);
          done(std::move(page));
        });
      },
      std::move(after), place, std::move(executor), std::move(log));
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
                                                   std::shared_ptr<const repo::MaintenanceSchedule> maintenance,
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
                      [maintenance = std::move(maintenance)] { return maintenance->standing(); }, std::move(claims), std::move(refill), time});
}

}  // namespace

int main(int argc, char** argv) {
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
  repo::PackStoreOptions pack_options;
  spec.configure = [&](const dannan::config::Settings& read, dannan::NodeConfig& config) {
    node::require_node(read, config);
    settings = node::node_settings(read, config);
    store_options = node::store_options(read, config);
    pack_options = node::pack_options(store_options);
  };
  // The store is made on the Dannan node before it starts, registering Dagda's message types
  // before the routes freeze.
  std::unique_ptr<dagda::Node> store;
  spec.prepare = [&](dannan::Node& built) { store = std::make_unique<dagda::Node>(built.context(), std::move(store_options)); };

  // The one steady time source every deadline below is measured by.
  const dannan::contract::SteadyTimeSource steady_time;
  // The requests that ended on a fault: counted by the git service, read by
  // the counters line; declared before both, so it outlives them.
  std::atomic<uint64_t> faults{0};
  // The requests that found damaged stored state, likewise.
  std::atomic<uint64_t> damage{0};
  // The node's spool files, on its disk; it outlives the git service.
  repo::FileSpool spool;
  // What the git service names its spool files from; it outlives the service.
  const repo::Entropy entropy = [](std::span<uint8_t> out) {
    const auto drawn = dannan::identity::random_bytes(out.size());
    std::copy(drawn.begin(), drawn.end(), out.begin());
  };
  std::unique_ptr<node::CountersLog> counters;
  std::unique_ptr<boost::asio::thread_pool> blocking;
  // The pack store's port onto the store's CONTROL objects; it outlives the pack store.
  std::unique_ptr<repo::DagdaControlStore> control_store;
  std::shared_ptr<repo::PackStore> packs;
  std::shared_ptr<repo::Maintenance> maintenance;
  // The directory's port onto the store; it outlives every call of the directory's.
  std::unique_ptr<ilmarinen::directory::DagdaDirectoryRegisters> directory_registers;
  std::shared_ptr<const ilmarinen::directory::Directory> directory;
  // The wait's port onto the store's heads; stopped, the wait asks it nothing more.
  std::unique_ptr<node::DagdaGateHeads> awaiting_heads;
  std::shared_ptr<node::AwaitShards> awaiting;
  // The cluster's settings, read before the shard count and kept fresh after;
  // its own port onto the heads, as the wait has.
  std::unique_ptr<node::DagdaGateHeads> settings_heads;
  std::shared_ptr<node::ClusterSettings> cluster_settings;
  Serving serving;
  std::shared_ptr<node::ShardOpening> opening;
  // Told when the last request open on a service has let it go.
  node::LastHolder services{steady_time};
  std::shared_ptr<http::GitService> git;
  std::shared_ptr<api::ApiService> api_service;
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
    // are valid only while it runs, and each ends within its own bound), and the shard spaces, the
    // directory and the pack store, each of which ends what is out; so nothing new reaches the store; then the requests that were cut
    // waited for until none holds a service, which needs the store and the pool (a bound, not an
    // expectation: node/last_holder.h); then the store stopped, which
    // answers every call still in flight on the executor that call named, the blocking pool's
    // among them, so that pool is still alive; then the pool joined, its threads ending on those
    // answers rather than waiting on a store that answers only once stopped (law 4); then the
    // store gone.
    // First of all the shard spaces' opening, whose answer reaches what is reset here.
    program.on_stop([&, log] {
      if (opening) opening->stop();
      counters.reset();
      serving.stop_refill();
      if (listener) listener->stop();
      server.reset();
      listener.reset();
      refusals.reset();
      git.reset();
      api_service.reset();
      // First: past its barrier it starts no wait.
      if (cluster_settings) cluster_settings->stop();
      if (awaiting) awaiting->stop();
      awaiting.reset();
      awaiting_heads.reset();
      settings_heads.reset();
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
      serving.stop_maintenance();
      {
        dannan::contract::Lock lock(serving.mutex);
        serving.gate_heads.reset();
        serving.refill.reset();
        if (serving.repositories) serving.repositories->stop();
        serving.repositories.reset();
      }
      opening.reset();
      if (directory) directory->stop();
      directory.reset();
      if (maintenance) maintenance->stop();
      maintenance.reset();
      if (packs) packs->stop();
      packs.reset();
      const auto held = node::end_services(
          services, requests_end, requests_end, program.io().get_executor(),
          [&] {
            if (store) store->stop();
          },
          [&](const std::vector<std::string>& names) { log.error("stopping the store with requests still open on: " + joined(names)); });
      if (!held.empty()) {
        // What they stand on cannot be destroyed under them. The store is stopped, so nothing is lost.
        log.error("requests still open once the store has stopped, on: " + joined(held) + "; ending the process");
        std::_Exit(EXIT_FAILURE);
      }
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
    control_store = std::make_unique<repo::DagdaControlStore>(store->context());
    packs = std::make_shared<repo::PackStore>(store->context(), *control_store, dannan_node.memory(), steady_time, blocking->get_executor(), pack_options);
    repo::MaintenanceOptions maintenance_options;
    maintenance_options.index = settings.index;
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
    directory_registers = std::make_unique<ilmarinen::directory::DagdaDirectoryRegisters>(store->context());
    directory = open_directory(*directory_registers, steady_time, program.io().get_executor());
    context.readiness().set(readiness_check, dannan::status::Health::not_ready, "reading the cluster's settings");

    // Smart HTTP, answering 503 until the shard spaces are open.
    http::GitServiceOptions git_options;
    git_options.agent = std::string("ilmarinen/") + kVersion;
    git_options.spool = settings.spool;
    git_options.idle = settings.https.idle;
    git_options.index = settings.index;
    git_options.public_url = settings.https.public_url;
    git_options.lfs_max_object_bytes = settings.lfs_max_object_bytes;
    git_options.v2_request.max_prefixes = settings.ls_refs_max_prefixes;
    if (settings.lfs_max_object_bytes > repo::lfs_pieces_max * pack_options.piece_bytes)
      throw dannan::config::ConfigError("lfs.max_object_bytes is past what " + std::to_string(repo::lfs_pieces_max) + " pieces of this node's extent size, " +
                                        std::to_string(pack_options.piece_bytes) + " bytes, hold");
    git_options.held = services.hold("the git service");
    git = http::GitService::make(directory, packs, program.io().get_executor(), blocking->get_executor(), git_options, program.logger("ilmarinen.http"), faults,
                                 damage, spool, entropy, &dannan::contract::system_wall_clock());
    api::ApiOptions api_options;
    api_options.public_url = settings.https.public_url;
    api_options.held = services.hold("the REST API");
    api_service = api::ApiService::make(directory, program.io().get_executor(), api_options, program.logger("ilmarinen.api"), faults, damage,
                                        &dannan::contract::system_wall_clock());
    dannan::http::Router router;
    api_service->route(router);
    git->route(router);
    dannan::http::ServerOptions server_options;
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
    https.proxies = settings.https.trusted_proxies;
    listener = std::make_unique<dannan::listen::StreamListener>(program.io(), std::move(https));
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
    program.on_drain([&maintenance, &serving](dannan::contract::Deadline within, std::function<void()> done) {
      // First, so that a run the drain ends is not taken for one that failed.
      serving.stop_maintenance();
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
          const auto one_shot = [&context](std::chrono::milliseconds delay, std::function<void()> fn) { context.time().after(delay, std::move(fn)); };
          auto schedule = make_schedule(maintenance, directory, repositories, one_shot, context.identity().id(), program_ptr->io().get_executor(),
                                        program_ptr->logger("ilmarinen.maint"));
          if (git) git->serve_repositories(repositories, schedule);
          auto purge = std::make_shared<repo::Purge>(directory, repositories, dannan::contract::system_wall_clock(), blocking->get_executor(),
                                                     program_ptr->logger("ilmarinen.purge"), one_shot);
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
            api_service->serve_node(node_checks(*store, context, repositories->spaces(), directory->space(), refill, schedule, serving_server, requests_limit,
                                                steady_time, blocking->get_executor()));
          context.readiness().set(readiness_check, dannan::status::Health::not_ready, "catching up with the peers");
          log.info(std::to_string(shards) + " shard spaces open; catching up with the peers");
          dannan::contract::Lock lock(serving.mutex);
          serving.repositories = std::move(repositories);
          serving.refill = std::move(refill);
          serving.purge = std::move(purge);
          serving.index_walk = walk;
          serving.maintenance = schedule;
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
                [&context, log, walk, schedule] {
                  context.readiness().set(readiness_check, dannan::status::Health::ready);
                  // Before this it could miss what the peers hold.
                  walk->start();
                  schedule->start();
                  log.info("caught up with the peers in every space; ready");
                });
          } catch (const std::exception& error) {
            log.error(std::string("the caught-up gate could not start: ") + error.what());
            program_ptr->stop();
          }
        });
    // The shard count is waited for once the settings are first read, so a node never serves git's
    // defaults over a smaller limit set cluster-wide; every later read replaces them as it lands.
    const auto await_shards = [&, log] {
      context.readiness().set(readiness_check, dannan::status::Health::not_ready, "waiting for the cluster's shard count");
      awaiting_heads = std::make_unique<node::DagdaGateHeads>(store->context());
      awaiting = node::AwaitShards::start(
          *awaiting_heads, directory->space(),
          [directory](std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                      std::function<void(ilmarinen::directory::Found<ilmarinen::directory::Shards>)> done) {
            directory->shards(deadline, std::move(executor), std::move(done));
          },
          steady_time, open_deadline, [&context](std::chrono::milliseconds delay, std::function<void()> fn) { context.time().after(delay, std::move(fn)); },
          node::AwaitShards::Retry{settings.await_retry_first, settings.await_retry_longest}, program.io().get_executor(),
          [&context, log](std::string why) {
            log.warn(why);
            context.readiness().set(readiness_check, dannan::status::Health::not_ready, why);
          },
          [opened = opening, log](uint32_t shards) {
            log.info("the cluster has " + std::to_string(shards) + " shards; opening them");
            opened->open(shards);
          });
    };
    settings_heads = std::make_unique<node::DagdaGateHeads>(store->context());
    auto settings_read = std::make_shared<std::atomic<bool>>(false);
    cluster_settings = node::ClusterSettings::start(
        *settings_heads, directory->space(),
        [directory](std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                    std::function<void(ilmarinen::directory::Found<node::ClusterSettings::Set>)> done) {
          directory->settings(deadline, std::move(executor), std::move(done));
        },
        steady_time, open_deadline, [&context](std::chrono::milliseconds delay, std::function<void()> fn) { context.time().after(delay, std::move(fn)); },
        node::DirectoryWatch::Retry{settings.await_retry_first, settings.await_retry_longest}, program.io().get_executor(),
        // Once read, a node serves on the last good values: a later failure is told, not a reason to stop serving.
        [&context, log, settings_read](std::string why) {
          log.warn(why);
          if (!settings_read->load()) context.readiness().set(readiness_check, dannan::status::Health::not_ready, why);
        },
        [settings_read, await_shards, log] {
          settings_read->store(true);
          log.info("the cluster's settings are read");
          await_shards();
        });
  };

  // `ilmarinend init`: the helper once more without the word, joining as this node to make the
  // cluster, then stopping.
  spec.commands["init"] = [&](const dannan::config::Settings&) -> int {
    const auto reader = node::program_reader(dannan::config::process_environment());
    const auto rest = node::arguments_without(reader, std::vector<std::string>(argv + 1, argv + argc), "init");
    if (!rest) throw std::runtime_error("init: the command word could not be told from the flags");
    std::vector<std::string> words{argv[0]};
    words.insert(words.end(), rest->begin(), rest->end());
    std::vector<char*> args;
    for (auto& word : words) args.push_back(word.data());
    args.push_back(nullptr);

    // It outlives every call made while the cluster is made.
    std::unique_ptr<ilmarinen::directory::DagdaDirectoryRegisters> init_registers;
    auto init_spec = spec;
    init_spec.commands.clear();
    return dannan::supervise::run_node_program(static_cast<int>(words.size()), args.data(), init_spec, [&](dannan::supervise::Program& program) {
      auto log = program.logger("ilmarinen.init");
      program.on_stop([&] {
        if (store) store->stop();
        store.reset();
      });
      store->context().require_version(dagda::context_version);
      log.info("making the cluster with " + std::to_string(settings.init_shards) + " shards");
      init_registers = std::make_unique<ilmarinen::directory::DagdaDirectoryRegisters>(store->context());
      const auto names = open_directory(*init_registers, steady_time, program.io().get_executor());
      const node::Administrator admin{settings.init_admin, static_cast<int64_t>(dannan::contract::system_wall_clock().unix_ms()) * 1'000'000};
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

  return dannan::supervise::run_node_program(argc, argv, spec, serve);
}
