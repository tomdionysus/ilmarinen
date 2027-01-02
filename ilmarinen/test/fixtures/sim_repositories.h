//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Three of Dagda's simulated nodes, each with a DATA backend, the
// repositories' shard spaces open and a pack store, for the store driver's
// tests: a pack stored as a push stores it (its pieces, its index), commits
// made and read, and a node brought up to its peers' heads.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/thread_pool.hpp>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "ilmarinen/directory/registers.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/node/caught_up_gate.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/repo/shard.h"
#include "ilmarinen/repo/spool.h"
#include "ilmarinen/test/fixtures/memory_spool.h"
#include "ilmarinen/test/fixtures/sim_store.h"

namespace ilmarinen::repo::testing {

class SimRepositories : public ::testing::Test {
 protected:
  static constexpr std::chrono::milliseconds deadline{20000};
  static constexpr uint32_t shards = 2;
  static constexpr uint64_t piece_bytes = 1000;
  // How long landed() gives the copies, in the world's time.
  static constexpr uint64_t landing_ms = 60000;

  SimRepositories() : SimRepositories(store_options()) {}
  // `configure` changes each Dannan node's settings before it starts.
  explicit SimRepositories(const dagda::test::SimStoreOptions& options, size_t count = 3, std::function<void(size_t, dannan::NodeConfig&)> configure = {})
      : world(23), blocking(2), nodes(world, count, faults(), 0, 0, false), stores(nodes, options) {
    if (configure)
      nodes.configure = [configure = std::move(configure), then = nodes.configure](size_t i, dannan::NodeConfig& config) {
        configure(i, config);
        if (then) then(i, config);
      };
    nodes.start_all();
    if (!dagda::test::run_paced(world, [&] { return everyone_knows_everyone(nodes); })) ADD_FAILURE() << "the nodes never met";
    repositories.resize(nodes.size());
    packs.resize(nodes.size());
    for (size_t i = 0; i < nodes.size(); ++i) open_on(i);
    spool = std::filesystem::path("spool") / ::testing::UnitTest::GetInstance()->current_test_info()->name();
  }
  // The daemon's order (tools/ilmarinend.cpp, on_stop): what calls the store
  // stopped, then the stores, which answer what is out on the executor each
  // call named, then the pool joined. The pools and contexts those answers go
  // to are declared before the nodes, so they go only after the stores.
  ~SimRepositories() override {
    for (const auto& pack : packs)
      if (pack) pack->stop();
    for (const auto& opened : repositories)
      if (opened) opened->stop();
    packs.clear();
    repositories.clear();
    gate_heads.clear();
    for (size_t i = 0; i < nodes.size(); ++i) nodes.stop(i);
    blocking.join();
  }

  // Keeps `kept` until the stores have stopped: an executor a test hands the
  // store, and what lives on it, made by a derived fixture or a case.
  template <class T>
  std::shared_ptr<T> outlive_stores(std::shared_ptr<T> kept) {
    outliving.push_back(kept);
    return kept;
  }

  // Node `i`'s repositories and pack store, opened on the store it runs now:
  // at the start, and again after a restart (the store is then a new object,
  // so its control store's port is made afresh, beside the old one, which a
  // call still out may hold). control_stores.at(i) and data_stores.at(i) are node i's until then.
  void open_on(size_t i) {
    auto opened = std::make_shared<std::optional<std::shared_ptr<const Repositories>>>();
    auto why = std::make_shared<std::string>();
    Repositories::open(stores.api(i), shards, deadline, world.io.get_executor(), [opened, why](std::shared_ptr<const Repositories> got, std::string reason) {
      *opened = std::move(got);
      *why = std::move(reason);
    });
    if (!dagda::test::run_paced(world, [&] { return opened->has_value(); }) || !**opened) ADD_FAILURE() << "node " << i << ": " << *why;
    repositories.at(i) = opened->value_or(nullptr);
    PackStoreOptions pack_options;
    pack_options.piece_bytes = piece_bytes;
    auto& control = *control_stores.emplace_back(std::make_unique<DagdaControlStore>(stores.api(i)));
    auto& data = *data_stores.emplace_back(std::make_unique<DagdaDataStore>(stores.api(i)));
    packs.at(i) = std::make_shared<PackStore>(
        data, control, nodes.node(i).memory(), time, blocking.get_executor(), [this, i] { return nodes.node(i).context().nodes().active().size(); },
        pack_options);
  }

  // Every node's pack store made again to cut pieces of `bytes`, before
  // anything holds the old ones: each old one stopped and kept until the
  // stores stop, as a call still out may hold it.
  void recut(uint64_t bytes) {
    for (size_t i = 0; i < packs.size(); ++i) {
      packs.at(i)->stop();
      (void)outlive_stores(packs.at(i));
      PackStoreOptions pack_options;
      pack_options.piece_bytes = bytes;
      auto& control = *control_stores.emplace_back(std::make_unique<DagdaControlStore>(stores.api(i)));
      auto& data = *data_stores.emplace_back(std::make_unique<DagdaDataStore>(stores.api(i)));
      packs.at(i) = std::make_shared<PackStore>(
          data, control, nodes.node(i).memory(), time, blocking.get_executor(), [this, i] { return nodes.node(i).context().nodes().active().size(); },
          pack_options);
    }
  }

  static dannan::test::sim::NetworkFaults faults() {
    dannan::test::sim::NetworkFaults out;
    out.max_delay_ms = 10;
    return out;
  }
  static dagda::test::SimStoreOptions store_options() {
    dagda::test::SimStoreOptions out;
    out.keeps_backend = true;
    return out;
  }

  // How many nodes node `i`'s agreed roster holds.
  size_t members(size_t i) { return nodes.node(i).context().nodes().members().size(); }

  // The port a directory reaches node `i`'s store by, as the node now runs.
  directory::DirectoryRegisters& registers(size_t i) {
    return *directory_registers.emplace_back(std::make_unique<directory::DagdaDirectoryRegisters>(stores.api(i)));
  }

  Committed commit(size_t i, std::vector<Operation> operations, bool atomic = false) {
    const auto done = call<Committed>(world, [&](auto executor, auto finish) { repositories.at(i)->commit(operations, atomic, deadline, executor, finish); });
    if (done) return *done;
    Committed never;
    never.why = "never answered";
    return never;
  }

  // Waits until node `i` would serve again (design 4.5): the composition
  // root's gate into service, on every shard space, comes ready. What it said
  // while short is in `why`.
  bool caught_up(size_t i, std::string* why = nullptr) {
    if (!dagda::test::run_paced(world, [&] { return everyone_knows_everyone(nodes); })) return false;
    const auto spaces = repositories.at(i)->spaces();
    std::vector<std::string> names;
    for (uint32_t shard = 0; shard < spaces.size(); ++shard) names.push_back(shard_name(shard));
    auto heads = gate_heads.emplace_back(std::make_shared<node::DagdaGateHeads>(stores.api(i)));
    auto ready = std::make_shared<bool>(false);
    auto said = std::make_shared<std::string>();
    const auto gate = node::CaughtUpGate::start(
        *heads, spaces, std::move(names), deadline,
        [this](std::chrono::milliseconds delay, std::function<void()> fn) { world.after(static_cast<uint64_t>(delay.count()), std::move(fn)); },
        [this] { return dannan::contract::TimePoint(std::chrono::milliseconds(world.now_ms())); }, deadline, std::chrono::milliseconds(30000),
        world.io.get_executor(), [said](std::string wait) { *said = std::move(wait); }, [](node::CaughtUpGate::Level, std::string) {},
        [ready] { *ready = true; });
    const bool came = dagda::test::run_paced(world, [&] { return *ready; });
    gate->stop();
    (void)dagda::test::run_paced(world, [] { return true; });
    if (why) *why = *said;
    if (!came) return false;
    // Once the gate is open, Dagda's own answer agrees: every space reads
    // caught up afresh (Dagda 0.8.5 left it false after a heal; 0.8.6 mends
    // it). One that does not is Dagda's finding, said in `why`.
    for (size_t shard = 0; shard < spaces.size(); ++shard) {
      const auto answer = call<dagda::CaughtUp>(
          world, [&](auto executor, auto done) { heads->caught_up(spaces[shard], dagda::heads::Freshness::fresh, deadline, executor, done); });
      if (!answer || !answer->finished || !answer->caught_up) {
        if (why)
          *why = "the gate opened but " + shard_name(static_cast<uint32_t>(shard)) + " does not read caught up afresh" +
                 (answer ? (answer->finished ? std::string() : ": " + answer->why) : std::string(": never answered"));
        return false;
      }
    }
    return true;
  }

  // Lets node `i` take its peers' heads of `repo`'s shard: a converged read.
  void converge(size_t i, const RepoId& repo) {
    (void)call<dagda::HeadReadEvidence>(world, [&](auto executor, auto done) {
      stores.api(i).heads().read(repositories.at(i)->space_of(repo), dagda::HeadRead::converged, deadline, executor, done);
    });
  }

  // Waits until every node holds all of `control` and `data`, no node owes a copy
  // and no claim of a commit is still being made. A write answers once one node
  // holds it, and the node that took it pays the rest later: it puts the object
  // wherever a replica lacks it, its own store included. A commit's claims are made
  // behind its answer too, and a node asked to claim an object its store lacks
  // fetches it first. So a test that removes objects waits here first, or what it
  // removed may be put back behind it.
  void landed(const std::vector<dagda::store::ObjectId>& control, const std::vector<dagda::store::ObjectId>& data) {
    // What node `i` is short of; empty once nothing is.
    const auto short_of = [&](size_t i) {
      const auto& store = stores.node(i).store();
      std::string out;
      const auto add = [&](const char* what, size_t count) {
        if (count) out += " " + std::to_string(count) + " " + what;
      };
      add("DATA owed", store.owed_count());
      add("CONTROL owed", store.control_owed_count());
      add("prompt copies queued", store.prompt_replication_stats().queued);
      add("CONTROL absent",
          static_cast<size_t>(std::count_if(control.begin(), control.end(), [&](const auto& id) { return !stores.api(i).control().has(id); })));
      add("DATA absent", static_cast<size_t>(std::count_if(data.begin(), data.end(), [&](const auto& id) { return !stores.api(i).objects().has(id); })));
      size_t commits = 0;
      for (const auto* exchange : stores.node(i).spaces()->exchanges()) commits += exchange->replication_pending();
      add("commits to replicate", commits);
      return out;
    };
    std::string left;
    const auto look = [&] {
      left.clear();
      for (size_t i = 0; i < nodes.size(); ++i)
        if (const auto out = short_of(i); !out.empty()) left += " node " + std::to_string(i) + ":" + out + ";";
      return left.empty();
    };
    // Bounded by the world's time: a loaded machine slows the world, and must
    // not end the wait early. Real time bounds only a world that stands still.
    const auto until = world.now_ms() + landing_ms;
    (void)dagda::test::run_paced(world, [&] { return look() || world.now_ms() >= until; }, std::chrono::minutes(10));
    ASSERT_TRUE(look()) << "the copies of what was written had not all landed in " << landing_ms << " ms of the world's time:" << left;
  }

  // The pack `bytes` stored through node `i` as a push stores it: its pieces,
  // then its index; the AddPack that names them.
  std::optional<AddPack> store_pack(size_t i, const RepoId& repo, const std::vector<uint8_t>& bytes, git::ObjectFormat format = git::ObjectFormat::sha1) {
    const auto file = spool / ("pack-" + std::to_string(stored++));
    files.put(file, bytes);
    const auto pieces =
        call<PiecesWritten>(world, [&](auto executor, auto done) { packs.at(i)->write_pieces(files.open(file), bytes.size(), deadline, executor, done); });
    files.remove(file);
    if (!pieces || !pieces->finished) {
      ADD_FAILURE() << "pieces: " << (pieces ? pieces->why : "never answered");
      return std::nullopt;
    }
    git::PackScanner scanner(format, {});
    std::vector<git::PackEntry> entries;
    scanner.feed(bytes, entries);
    scanner.finish();
    const auto resolved = git::resolve_deltas(format, entries, git::memory_reader(bytes, format, 1 << 20), {}, {});
    const auto index_bytes = git::index_of(format, resolved, pieces->bytes);
    const auto index = call<IndexWritten>(world, [&](auto executor, auto done) { packs.at(i)->write_index(index_bytes, deadline, executor, done); });
    if (!index || !index->finished) {
      ADD_FAILURE() << "index: " << (index ? index->why : "never answered");
      return std::nullopt;
    }
    AddPack out{repo, index->id, {}};
    for (const auto& piece : pieces->bytes.pieces) out.extents.push_back(object_of(piece));
    return out;
  }

  dannan::test::sim::World world;
  // The world's time: every pack store deadline is measured by it, and every
  // listener and server a test makes borrows it. It is declared before the
  // stores, so it outlives the drain in their destructor, where a timer a
  // connection armed may still fire (Dannan: "The TimeSource must outlive the
  // wait"). A test fixture never declares a time of its own.
  dannan::test::sim::Time time{world};
  // The spool's files, in memory; declared before the blocking pool, so it
  // outlives every spool step run there.
  MemorySpool files;
  // What a push or an upload names its spool files from: the same names on
  // every run, and counted, so a test sees the component drew from it.
  size_t drawn() const {
    dannan::contract::Lock lock(_entropy_mutex);
    return _draws;
  }
  const Entropy entropy = [this](std::span<uint8_t> out) {
    dannan::contract::Lock lock(_entropy_mutex);
    ++_draws;
    for (auto& byte : out) byte = static_cast<uint8_t>(_seeded());
  };
  mutable dannan::contract::Mutex _entropy_mutex;
  std::mt19937_64 _seeded DANNAN_GUARDED_BY(_entropy_mutex){23};
  size_t _draws DANNAN_GUARDED_BY(_entropy_mutex) = 0;
  // Declared before the stores: a directory's call that their drain ends goes on by one of these.
  std::vector<std::unique_ptr<directory::DagdaDirectoryRegisters>> directory_registers;
  // The pack stores' ports onto each node's CONTROL objects, one a node; as long-lived as the registers.
  std::vector<std::unique_ptr<DagdaControlStore>> control_stores;
  // Their ports onto each node's DATA objects, made beside them and as long-lived.
  std::vector<std::unique_ptr<DagdaDataStore>> data_stores;
  // Declared before the nodes, so that each outlives the stores, which post to
  // them as they stop: the store's answer on the pool, and a timer made on it,
  // must not outlive the pool's context.
  std::vector<std::shared_ptr<void>> outliving;
  boost::asio::thread_pool blocking;
  dannan::test::sim::SimNodes nodes;
  dagda::test::SimStore stores;
  std::vector<std::shared_ptr<const Repositories>> repositories;
  std::vector<std::shared_ptr<PackStore>> packs;
  // The ports caught_up's gates asked, kept as long as the stores.
  std::vector<std::shared_ptr<node::DagdaGateHeads>> gate_heads;
  std::filesystem::path spool;
  size_t stored = 0;
};

}  // namespace ilmarinen::repo::testing
