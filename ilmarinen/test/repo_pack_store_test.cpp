//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A repository's packs in Dagda (design, section 4.1) on three of Dagda's
// simulated nodes: a pack's bytes are cut at the piece size, each piece a
// DATA object named by its SHA-256, and any range of the pack is read back
// on another node, across pieces and in the last, shorter one; its index is a
// CONTROL object put on one node and read on another, two readers at once
// sharing one load; an index fewer nodes hold than asked is not taken, nor
// one larger than a peer takes, which is not put at all; an index no node holds, and a piece not the length its place takes, fail the
// read; a range past the pack is refused before anything starts. An index
// put as its write's deadline passes is answered unfinished and still
// offered to every node (design 4.4). The caches
// keep at least the newest value whole, dropping the least recent past their
// bound (discipline 5).
//
// Readers of one piece at once share one load of the store; a load that ends
// past its deadline is asked again for the readers it left with time, once,
// with the most time any of them has, on that reader's executor; a reader
// whose own time has passed, an end other than timed_out, or a stopping node
// asks nothing more.
//
// A stop (law 4) ends every operation out, long before its deadline, and lets
// the executor it was to complete on be joined; work still waiting for a
// blocking thread then writes nothing and asks no peer. Every call after the
// stop ends unfinished, saying the node is stopping.

#include <gtest/gtest.h>

#include <atomic>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/thread_pool.hpp>
#include <chrono>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/repo/byte_cache.h"
#include "ilmarinen/repo/control_store.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/step_budget.h"
#include "ilmarinen/test/fixtures/memory_spool.h"
#include "ilmarinen/test/fixtures/sim_store.h"

namespace ilmarinen::repo {
namespace {

using dannan::test::sim::NetworkFaults;
using dannan::test::sim::SimNodes;
using dannan::test::sim::World;
using testing::call;

constexpr std::chrono::milliseconds deadline{20000};
// What a write that cannot be met is given: the world runs at real time.
constexpr std::chrono::milliseconds cut_off{3000};
constexpr uint64_t piece_bytes = 1000;

git::PackName named(uint8_t n) {
  git::PackName out{};
  out.fill(n);
  return out;
}

TEST(ByteCache, KeepsTheNewestWholeAndDropsTheLeastRecentPastItsBound) {
  ByteCache<int, std::string> cache(10);
  cache.put(1, std::make_shared<const std::string>("a"), 4);
  cache.put(2, std::make_shared<const std::string>("b"), 4);
  ASSERT_TRUE(cache.find(1));  // 1 is now the more recent
  cache.put(3, std::make_shared<const std::string>("c"), 4);
  EXPECT_EQ(cache.size(), 2u);
  EXPECT_TRUE(cache.find(1));
  EXPECT_FALSE(cache.find(2));
  EXPECT_TRUE(cache.find(3));
  // One past the bound alone is kept whole.
  auto large = std::make_shared<const std::string>("large");
  cache.put(4, large, 100);
  EXPECT_EQ(cache.size(), 1u);
  EXPECT_EQ(cache.bytes(), 100u);
  EXPECT_EQ(cache.find(4), large);
  // Put again under its key, it is counted once.
  cache.put(4, large, 8);
  EXPECT_EQ(cache.bytes(), 8u);
}

TEST(ByteCache, ErasesAKeyOnlyWhileItHoldsTheValueNamed) {
  ByteCache<int, std::string> cache(100);
  auto first = std::make_shared<const std::string>("a");
  auto second = std::make_shared<const std::string>("b");
  cache.put(1, first, 4);
  cache.put(2, second, 4);
  // A value no longer under its key is not erased in its place.
  EXPECT_FALSE(cache.erase(1, second.get()));
  EXPECT_EQ(cache.size(), 2u);
  EXPECT_EQ(cache.erase(1, first.get()), first);
  EXPECT_EQ(cache.size(), 1u);
  EXPECT_EQ(cache.bytes(), 4u);
  EXPECT_FALSE(cache.find(1));
  EXPECT_FALSE(cache.erase(1, first.get()));
}

std::vector<uint8_t> pack_bytes(size_t length) {
  std::vector<uint8_t> out(length);
  uint32_t state = 7;
  for (auto& byte : out) {
    state = state * 1103515245 + 12345;
    byte = static_cast<uint8_t>(state >> 16);
  }
  return out;
}

class PackStoreTest : public ::testing::Test {
 protected:
  PackStoreTest() : world(17), blocking(2), nodes(world, 3, faults(), 0, 0, false), stores(nodes, store_options()) {
    nodes.start_all();
    if (!dagda::test::run_paced(world, [&] { return testing::everyone_knows_everyone(nodes); })) ADD_FAILURE() << "the nodes never met";
    for (size_t i = 0; i < nodes.size(); ++i) packs.push_back(make(i));
    spool = std::filesystem::path("spool") / ::testing::UnitTest::GetInstance()->current_test_info()->name();
  }
  // The daemon's order (tools/ilmarinend.cpp, on_stop): the pack stores
  // stopped, then the stores, which answer what is out on the executor each
  // call named, then the pool joined. The pools those answers go to are
  // declared before the nodes, so they go only after the stores.
  ~PackStoreTest() override {
    for (const auto& pack : packs)
      if (pack) pack->stop();
    packs.clear();
    for (size_t i = 0; i < nodes.size(); ++i) nodes.stop(i);
    blocking.join();
  }

  // Keeps `kept`, a pool a case hands the store, until the stores have stopped.
  template <class T>
  std::shared_ptr<T> outlive_stores(std::shared_ptr<T> kept) {
    outliving.push_back(kept);
    return kept;
  }

  static NetworkFaults faults() {
    NetworkFaults out;
    out.max_delay_ms = 10;
    return out;
  }
  static dagda::test::SimStoreOptions store_options() {
    dagda::test::SimStoreOptions out;
    out.keeps_backend = true;
    return out;
  }

  std::shared_ptr<PackStore> make(size_t i, PackStoreOptions options = small()) {
    return std::make_shared<PackStore>(
        data(i), control(i), nodes.node(i).memory(), time, blocking.get_executor(), [this, i] { return nodes.node(i).context().nodes().active().size(); },
        options);
  }
  // Node `i`'s port onto its CONTROL objects, made once and kept as long as the stores.
  ControlStore& control(size_t i) {
    while (control_stores.size() <= i) control_stores.push_back(std::make_unique<DagdaControlStore>(stores.api(control_stores.size())));
    return *control_stores.at(i);
  }
  // Its port onto its DATA objects, the same way.
  DataStore& data(size_t i) {
    while (data_stores.size() <= i) data_stores.push_back(std::make_unique<DagdaDataStore>(stores.api(data_stores.size())));
    return *data_stores.at(i);
  }
  // What `owner` holds of node `i`'s retained memory.
  uint64_t held(size_t i, dannan::sched::MemoryOwner owner) {
    const auto stats = nodes.node(i).memory().stats();
    const auto at = stats.owner_bytes.find(owner);
    return at == stats.owner_bytes.end() ? 0 : at->second;
  }
  static PackStoreOptions small() {
    PackStoreOptions out;
    out.piece_bytes = piece_bytes;
    out.pieces_in_flight = 2;
    return out;
  }

  std::optional<PiecesWritten> write(size_t i, const std::vector<uint8_t>& bytes) {
    files.put(spool, bytes);
    return call<PiecesWritten>(world, [&](auto executor, auto done) { packs.at(i)->write_pieces(files.open(spool), bytes.size(), deadline, executor, done); });
  }
  std::optional<RangeRead> read(size_t i, const git::PackBytes& where, uint64_t offset, uint64_t length) {
    return call<RangeRead>(world, [&](auto executor, auto done) { packs.at(i)->read(where, offset, length, deadline, executor, done); });
  }
  std::optional<IndexRead> index(size_t i, const PackId& id) {
    return call<IndexRead>(world, [&](auto executor, auto done) { packs.at(i)->index(id, deadline, executor, done); });
  }

  World world;
  dannan::test::sim::Time time{world};
  // The spool, in memory; it outlives the blocking pool that reads it.
  testing::MemorySpool files;
  // The ports onto each node's CONTROL objects; they outlive the blocking pool that calls them.
  std::vector<std::unique_ptr<ControlStore>> control_stores;
  // The ports onto each node's DATA objects, as long-lived.
  std::vector<std::unique_ptr<DataStore>> data_stores;
  // Declared before the nodes, so that each outlives the stores, which post to
  // them as they stop.
  std::vector<std::shared_ptr<void>> outliving;
  boost::asio::thread_pool blocking;
  SimNodes nodes;
  dagda::test::SimStore stores;
  std::vector<std::shared_ptr<PackStore>> packs;
  std::filesystem::path spool;
};

TEST_F(PackStoreTest, APackWrittenOnOneNodeIsReadOnAnother) {
  const auto bytes = pack_bytes(2500);
  const auto written = write(0, bytes);
  ASSERT_TRUE(written && written->finished) << (written ? written->why : "never answered");
  EXPECT_EQ(written->bytes.length, 2500u);
  EXPECT_EQ(written->bytes.piece_bytes, piece_bytes);
  ASSERT_EQ(written->bytes.pieces.size(), 3u);
  // Each piece is a DATA object named by the SHA-256 of its bytes.
  for (size_t at = 0; at < 3; ++at) {
    const auto from = bytes.begin() + static_cast<std::ptrdiff_t>(at * piece_bytes);
    const auto to = at == 2 ? bytes.end() : from + static_cast<std::ptrdiff_t>(piece_bytes);
    EXPECT_EQ(written->bytes.pieces[at], name_of(dagda::store::object_id(std::vector<uint8_t>(from, to)))) << "piece " << at;
  }
  // Read on node 1: the whole, a range across two pieces, one in the last.
  for (const auto& [offset, length] : std::vector<std::pair<uint64_t, uint64_t>>{{0, 2500}, {900, 200}, {2400, 100}, {1000, 1000}}) {
    const auto got = read(1, written->bytes, offset, length);
    ASSERT_TRUE(got && got->finished) << offset << "+" << length << ": " << (got ? got->why : "never answered");
    EXPECT_EQ(got->bytes,
              std::vector<uint8_t>(bytes.begin() + static_cast<std::ptrdiff_t>(offset), bytes.begin() + static_cast<std::ptrdiff_t>(offset + length)))
        << offset << "+" << length;
  }
  const auto none = read(1, written->bytes, 2500, 0);
  ASSERT_TRUE(none && none->finished);
  EXPECT_TRUE(none->bytes.empty());
}

// The piece cache is charged to the node's retained memory at the pieces' own
// size, as speculative work that sheds (discipline 5, law 4): a cached piece
// keeps no store read's lease, which is sized to a whole extent, and a
// foreground holder that would otherwise wait takes the cache's bytes.
TEST_F(PackStoreTest, CachedPiecesAreChargedAtTheirSizeAndShedForForeground) {
  using dannan::sched::WorkClass;
  const auto bytes = pack_bytes(2500);
  const auto written = write(0, bytes);
  ASSERT_TRUE(written && written->finished) << (written ? written->why : "never answered");
  const auto got = read(1, written->bytes, 0, 2500);
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  EXPECT_EQ(held(1, piece_cache_owner), 2500u);
  auto& memory = nodes.node(1).memory();
  const auto before = memory.stats();
  EXPECT_GE(before.reclaimable_bytes, 2500u);

  // All foreground may hold once what sheds is shed: it waits only after
  // asking the cache to let go, which it does.
  const uint64_t room = before.capacity_bytes - before.control_reserve_bytes - (before.used_bytes - before.reclaimable_bytes);
  auto lease = memory.acquire(WorkClass::foreground, dannan::sched::MemoryOwner::hosted_first, room, dannan::contract::Clock::now() + std::chrono::seconds(10));
  ASSERT_TRUE(lease) << "foreground waited out its deadline behind the piece cache";
  EXPECT_EQ(held(1, piece_cache_owner), 0u);
  EXPECT_GT(memory.stats().shed_requests, before.shed_requests);
  lease.reset();

  // Read again, the pieces are cached and charged again.
  const auto again = read(1, written->bytes, 900, 200);
  ASSERT_TRUE(again && again->finished) << (again ? again->why : "never answered");
  EXPECT_EQ(again->bytes, std::vector<uint8_t>(bytes.begin() + 900, bytes.begin() + 1100));
  EXPECT_EQ(held(1, piece_cache_owner), 2000u);
}

TEST_F(PackStoreTest, AStopEndsWhatIsOutAndItsWorkNotBegunReachesNoStore) {
  // One blocking thread, held: every call below waits for it.
  auto& one = *outlive_stores(std::make_shared<boost::asio::thread_pool>(1));
  std::promise<void> let_go;
  boost::asio::post(one, [held = let_go.get_future().share()] { held.wait(); });
  const auto store = std::make_shared<PackStore>(
      data(0), control(0), nodes.node(0).memory(), time, one.get_executor(), [this] { return nodes.node(0).context().nodes().active().size(); }, small());
  // Held by node 1 alone: node 0 has it only if it asks for it.
  const auto elsewhere = pack_bytes(300);
  const auto there = dagda::store::object_id(elsewhere);
  ASSERT_TRUE(stores.api(1).control().put(there, elsewhere));
  const auto fresh = pack_bytes(400);
  files.put(spool, pack_bytes(6));

  auto& asking = *outlive_stores(std::make_shared<boost::asio::thread_pool>(1));
  std::mutex mutex;
  std::vector<std::string> whys;
  const auto answered = [&](auto out) {
    std::lock_guard lock(mutex);
    whys.push_back(out.finished ? "finished" : out.why);
  };
  store->write_index(fresh, deadline, asking.get_executor(), answered);
  store->index(there, deadline, asking.get_executor(), answered);
  store->reach(there, {}, deadline, asking.get_executor(), answered);
  store->write_pieces(files.open(spool), 6, deadline, asking.get_executor(), answered);

  const auto joined_in = [&](boost::asio::thread_pool& pool) {
    const auto from = time.now();
    std::atomic<bool> joined{false};
    std::thread joiner([&] {
      pool.join();
      joined = true;
    });
    EXPECT_TRUE(dagda::test::run_paced(world, [&] { return joined.load(); })) << "never joined";
    const auto took = time.now() - from;
    joiner.join();
    return took;
  };
  store->stop();
  EXPECT_LT(joined_in(asking), deadline / 2) << "a deadline's timer held the executor";
  EXPECT_EQ(whys, std::vector<std::string>(4, "the node is stopping"));

  let_go.set_value();
  joined_in(one);
  EXPECT_FALSE(stores.api(0).control().get(dagda::store::object_id(fresh))) << "an index was written after the stop";
  EXPECT_FALSE(stores.api(0).control().get(there)) << "a peer was asked after the stop";
}

// A budget on each piece bounds the store's progress, not the node's own
// queue: while every piece waits for a blocking thread, no write is out and
// no time counts. Held three times the budget, then let go, the pieces are
// all written.
TEST_F(PackStoreTest, PiecesWaitingForABlockingThreadSpendNoneOfTheirBudget) {
  auto& one = *outlive_stores(std::make_shared<boost::asio::thread_pool>(1));
  std::promise<void> let_go;
  boost::asio::post(one, [held = let_go.get_future().share()] { held.wait(); });
  const auto store = std::make_shared<PackStore>(
      data(0), control(0), nodes.node(0).memory(), time, one.get_executor(), [this] { return nodes.node(0).context().nodes().active().size(); }, small());
  const auto bytes = pack_bytes(3 * piece_bytes);
  files.put(spool, bytes);
  const std::chrono::milliseconds budget(500);

  auto& asking = *outlive_stores(std::make_shared<boost::asio::thread_pool>(1));
  std::mutex mutex;
  std::optional<PiecesWritten> written;
  store->write_pieces(files.open(spool), bytes.size(), PackStore::EachPiece{budget}, asking.get_executor(), [&](PiecesWritten out) {
    std::lock_guard lock(mutex);
    written = std::move(out);
  });
  const auto answered = [&] {
    std::lock_guard lock(mutex);
    return written.has_value();
  };
  const auto from = time.now();
  EXPECT_TRUE(dagda::test::run_paced(world, [&] { return answered() || time.now() - from >= 3 * budget; }));
  // Let go before any assertion, so a red never leaves the thread held.
  const bool early = answered();
  let_go.set_value();
  ASSERT_FALSE(early) << "answered while every piece waited for the blocking thread: " << written->why;
  ASSERT_TRUE(dagda::test::run_paced(world, answered)) << "never answered";
  EXPECT_TRUE(written->finished) << written->why;
  EXPECT_EQ(written->bytes.pieces.size(), 3u);
  EXPECT_EQ(written->bytes.length, bytes.size());
  store->stop();
}

// A push's index budget bounds its offer, not the node's own queue: while
// the index waits for a blocking thread, no time counts. Held three times the
// budget, then let go, it is put and offered, and every node holds it.
TEST_F(PackStoreTest, AnIndexWaitingForABlockingThreadSpendsNoneOfItsBudget) {
  auto& one = *outlive_stores(std::make_shared<boost::asio::thread_pool>(1));
  std::promise<void> let_go;
  boost::asio::post(one, [held = let_go.get_future().share()] { held.wait(); });
  const auto store = std::make_shared<PackStore>(
      data(0), control(0), nodes.node(0).memory(), time, one.get_executor(), [this] { return nodes.node(0).context().nodes().active().size(); }, small());
  const git::PackBytes where{2500, piece_bytes, {named(1), named(2), named(3)}};
  const auto bytes = git::encode_pack_index(git::ObjectFormat::sha1, where, {});
  const std::chrono::milliseconds budget(500);

  auto& asking = *outlive_stores(std::make_shared<boost::asio::thread_pool>(1));
  std::mutex mutex;
  std::optional<IndexWritten> written;
  store->write_index(bytes, PackStore::FromOffer{budget}, asking.get_executor(), [&](IndexWritten out) {
    std::lock_guard lock(mutex);
    written = std::move(out);
  });
  const auto answered = [&] {
    std::lock_guard lock(mutex);
    return written.has_value();
  };
  const auto from = time.now();
  EXPECT_TRUE(dagda::test::run_paced(world, [&] { return answered() || time.now() - from >= 3 * budget; }));
  // Let go before any assertion, so a red never leaves the thread held.
  const bool early = answered();
  let_go.set_value();
  ASSERT_FALSE(early) << "answered while the index waited for the blocking thread: " << written->why;
  ASSERT_TRUE(dagda::test::run_paced(world, answered)) << "never answered";
  EXPECT_TRUE(written->finished) << written->why;
  EXPECT_EQ(written->held_by, 3u);
  store->stop();
}

// Should a stop let queued work go on to Dagda, a call can block in
// Context::Control::ensure_local, which at Dagda 0.8.6 takes no deadline of
// its caller's: it asks the active peers in turn, each for 30 s at most, and
// a stop of the store ends it at once (dagda/store/control_objects.h:49-62).
// Each call here is bounded by run_paced's 60 s, so such a fault fails a
// named check rather than hanging. Read from the source at the tag, not
// traced.
TEST_F(PackStoreTest, EveryCallAfterAStopIsAnsweredThatTheNodeIsStopping) {
  const auto written = write(0, pack_bytes(2500));
  ASSERT_TRUE(written && written->finished) << (written ? written->why : "never answered");
  const auto why = [](const auto& got) { return !got ? std::string("never answered") : got->finished ? std::string("finished") : got->why; };
  const std::string stopping = "the node is stopping";
  packs.at(0)->stop();
  packs.at(0)->stop();
  EXPECT_EQ(why(read(0, written->bytes, 0, 2500)), stopping);
  EXPECT_EQ(why(write(0, pack_bytes(1200))), stopping);
  const PackId id = dagda::store::object_id(pack_bytes(300));
  EXPECT_EQ(why(index(0, id)), stopping);
  EXPECT_EQ(why(call<ReachRead>(world, [&](auto executor, auto done) { packs.at(0)->reach(id, {}, deadline, executor, done); })), stopping);
  EXPECT_EQ(why(call<IndexWritten>(world, [&](auto executor, auto done) { packs.at(0)->write_index(pack_bytes(300), deadline, executor, done); })), stopping);
}

TEST_F(PackStoreTest, ARangePastThePackIsRefusedBeforeAnythingStarts) {
  const git::PackBytes where{2500, piece_bytes, {named(1), named(2), named(3)}};
  auto& store = *packs.at(0);
  const auto ignore = [](RangeRead) {};
  EXPECT_THROW(store.read(where, 2400, 101, deadline, world.io.get_executor(), ignore), std::invalid_argument);
  EXPECT_THROW(store.read(where, 2501, 0, deadline, world.io.get_executor(), ignore), std::invalid_argument);
  EXPECT_THROW(store.read(where, UINT64_MAX, 2, deadline, world.io.get_executor(), ignore), std::invalid_argument);
  // Pieces other than the length takes.
  EXPECT_THROW(store.read({2500, piece_bytes, {named(1)}}, 0, 1, deadline, world.io.get_executor(), ignore), std::invalid_argument);
  EXPECT_THROW(store.read({2500, 0, {}}, 0, 1, deadline, world.io.get_executor(), ignore), std::invalid_argument);
  files.put(spool, {1});
  EXPECT_THROW(store.write_pieces(files.open(spool), 0, deadline, world.io.get_executor(), [](PiecesWritten) {}), std::invalid_argument);
  EXPECT_THROW(store.write_pieces(nullptr, 1, deadline, world.io.get_executor(), [](PiecesWritten) {}), std::invalid_argument);
  EXPECT_THROW(store.write_index({}, deadline, world.io.get_executor(), [](IndexWritten) {}), std::invalid_argument);
  const std::function<size_t()> one = [] { return size_t{1}; };
  EXPECT_THROW(PackStore(data(0), control(0), nodes.node(0).memory(), time, blocking.get_executor(), one, PackStoreOptions{0}), std::invalid_argument);
  EXPECT_THROW(PackStore(data(0), control(0), nodes.node(0).memory(), time, blocking.get_executor(), nullptr, small()), std::invalid_argument);
}

TEST_F(PackStoreTest, AnIndexPutOnOneNodeIsReadOnAnother) {
  const auto format = git::ObjectFormat::sha1;
  const git::PackBytes where{2500, piece_bytes, {named(1), named(2), named(3)}};
  std::array<uint8_t, 20> raw{};
  raw.fill(0x42);
  const git::IndexEntry entry{*git::ObjectId::from_raw(format, raw), git::ObjectType::blob, 300, 0, 12};
  const auto bytes = git::encode_pack_index(format, where, {entry});
  const auto put = call<IndexWritten>(world, [&](auto executor, auto done) { packs.at(0)->write_index(bytes, deadline, executor, done); });
  ASSERT_TRUE(put && put->finished) << (put ? put->why : "never answered");
  EXPECT_EQ(put->id, dagda::store::object_id(bytes));
  EXPECT_GE(put->held_by, 2u);

  // Two readers on node 2 at once share one load, and get one index.
  auto first = std::make_shared<std::optional<IndexRead>>();
  auto second = std::make_shared<std::optional<IndexRead>>();
  packs.at(2)->index(put->id, deadline, world.io.get_executor(), [first](IndexRead got) { *first = std::move(got); });
  packs.at(2)->index(put->id, deadline, world.io.get_executor(), [second](IndexRead got) { *second = std::move(got); });
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return first->has_value() && second->has_value(); }));
  ASSERT_TRUE((*first)->finished) << (*first)->why;
  ASSERT_TRUE((*second)->finished) << (*second)->why;
  EXPECT_EQ((*first)->index, (*second)->index);
  const auto& index = *(*first)->index;
  EXPECT_FALSE(index.multi());
  EXPECT_EQ(index.pack_bytes(), where);
  ASSERT_EQ(index.size(), 1u);
  EXPECT_EQ(index.entry(0), entry);
  // Then from the cache.
  const auto again = this->index(2, put->id);
  ASSERT_TRUE(again && again->finished);
  EXPECT_EQ(again->index, (*first)->index);
}

TEST_F(PackStoreTest, AnIndexFewerNodesHoldThanAskedIsNotTaken) {
  PackStoreOptions options = small();
  options.index_holders = 4;
  auto store = make(0, options);
  const git::PackBytes where{2500, piece_bytes, {named(1), named(2), named(3)}};
  const auto bytes = git::encode_pack_index(git::ObjectFormat::sha1, where, {});
  const auto put = call<IndexWritten>(world, [&](auto executor, auto done) { store->write_index(bytes, deadline, executor, done); });
  ASSERT_TRUE(put);
  EXPECT_FALSE(put->finished);
  EXPECT_EQ(put->held_by, 3u);
  EXPECT_NE(put->why.find("short of 4"), std::string::npos) << put->why;
}

// An index past what a peer takes in one object would be held by its writer
// alone for good, whatever its commit said: it is not put. One of exactly the
// bound is.
TEST_F(PackStoreTest, AnIndexLargerThanAPeerTakesIsNotPut) {
  const git::PackBytes where{2500, piece_bytes, {named(1), named(2), named(3)}};
  const auto bytes = git::encode_pack_index(git::ObjectFormat::sha1, where, {});
  PackStoreOptions options = small();
  options.max_index_bytes = bytes.size() - 1;
  auto store = make(0, options);
  const auto refused = call<IndexWritten>(world, [&](auto executor, auto done) { store->write_index(bytes, deadline, executor, done); });
  ASSERT_TRUE(refused) << "never answered";
  EXPECT_FALSE(refused->finished) << "an index no peer takes was taken";
  EXPECT_EQ(refused->held_by, 0u);
  EXPECT_NE(refused->why.find(std::to_string(bytes.size()) + " bytes"), std::string::npos) << refused->why;
  EXPECT_FALSE(stores.api(0).control().has(dagda::store::object_id(bytes))) << "it was put all the same";

  options.max_index_bytes = bytes.size();
  store = make(0, options);
  const auto taken = call<IndexWritten>(world, [&](auto executor, auto done) { store->write_index(bytes, deadline, executor, done); });
  ASSERT_TRUE(taken && taken->finished) << (taken ? taken->why : "never answered");
  EXPECT_GE(taken->held_by, 2u);
}

// The repack's writes (TODO/2026-12-13-repack.md, step 4): its pieces at
// `replicated`, which a node that cannot reach the others cannot meet; a
// push's pieces stay at `persisted`, which the writing node's own disk meets.
TEST_F(PackStoreTest, PiecesAtReplicatedNeedTheOthersAndAtPersistedDoNot) {
  const auto bytes = pack_bytes(2500);
  files.put(spool, bytes);
  const auto joined = call<PiecesWritten>(world, [&](auto executor, auto done) {
    packs.at(0)->write_pieces(files.open(spool), bytes.size(), dagda::store::Durability::replicated, deadline, executor, done);
  });
  ASSERT_TRUE(joined && joined->finished) << (joined ? joined->why : "never answered");
  EXPECT_EQ(joined->sought, 2u) << "a majority of the replication set of three";

  nodes.network().block(0, 1);
  nodes.network().block(0, 2);
  const auto other = pack_bytes(2600);
  files.put(spool, other);
  const auto cut = call<PiecesWritten>(world, [&](auto executor, auto done) {
    packs.at(0)->write_pieces(files.open(spool), other.size(), dagda::store::Durability::replicated, cut_off, executor, done);
  });
  ASSERT_TRUE(cut) << "never answered";
  EXPECT_FALSE(cut->finished) << "pieces no other node holds were taken as replicated";
  EXPECT_FALSE(cut->why.empty());

  const auto alone = write(0, other);
  ASSERT_TRUE(alone);
  EXPECT_TRUE(alone->finished) << "a push's pieces are persisted on the writing node: " << alone->why;
  nodes.network().heal();
}

// The repack's index held by the number of nodes its call names, whatever the
// store's own `index_holders`; none is refused before anything starts.
TEST_F(PackStoreTest, AnIndexIsTakenOnlyOnceTheHoldersItsCallNamesHoldIt) {
  const git::PackBytes where{2500, piece_bytes, {named(1), named(2), named(3)}};
  const auto index = git::encode_pack_index(git::ObjectFormat::sha1, where, {});
  const auto short_of = call<IndexWritten>(world, [&](auto executor, auto done) { packs.at(0)->write_index(index, 4, deadline, executor, done); });
  ASSERT_TRUE(short_of) << "never answered";
  EXPECT_FALSE(short_of->finished) << "an index three nodes hold was taken as held by four";
  EXPECT_EQ(short_of->held_by, 3u);
  EXPECT_NE(short_of->why.find("short of 4"), std::string::npos) << short_of->why;
  const auto taken = call<IndexWritten>(world, [&](auto executor, auto done) { packs.at(0)->write_index(index, 3, deadline, executor, done); });
  ASSERT_TRUE(taken && taken->finished) << (taken ? taken->why : "never answered");
  EXPECT_EQ(taken->held_by, 3u);
  EXPECT_THROW(packs.at(0)->write_index(index, 0, deadline, world.io.get_executor(), [](IndexWritten) {}), std::invalid_argument);
}

// A port onto a node's CONTROL objects that moves the stepped clock `by`
// once a put has landed, before the put answers: the deadline then ends
// between the put and the offer, every time. Counts the offers made.
class LateAfterThePut final : public ControlStore {
 public:
  LateAfterThePut(ControlStore& real, dannan::test::SteppedTime& time, std::chrono::milliseconds by) : _real(real), _time(time), _by(by) {}
  bool put(const dagda::store::ObjectId& id, std::span<const uint8_t> data) override {
    const bool took = _real.put(id, data);
    _time.advance(_by);
    return took;
  }
  dagda::store::ControlOffer offer(const std::vector<dagda::store::ObjectId>& ids) override {
    ++offers;
    auto out = _real.offer(ids);
    offered = true;
    return out;
  }
  std::optional<dagda::store::Bytes> get(const dagda::store::ObjectId& id) override { return _real.get(id); }
  bool ensure_local(const dagda::store::ObjectId& id) override { return _real.ensure_local(id); }

  std::atomic<int> offers{0};
  // An offer has returned.
  std::atomic<bool> offered{false};

 private:
  ControlStore& _real;
  dannan::test::SteppedTime& _time;
  std::chrono::milliseconds _by;
};

// An index put is offered whatever the deadline (design 4.4: what a node took
// is owed to the rest until it is on them; Tom, 2026-12-29). The deadline
// ending between the put and the offer answers the write unfinished, and
// the offer is still made: the other nodes hold the index after it. Before
// this, the offer was skipped, and an index put as a push's deadline passed
// stayed on its writer alone, owed to nobody.
TEST_F(PackStoreTest, AnIndexPutAsItsDeadlinePassesIsStillOffered) {
  dannan::test::SteppedTime stepped;
  LateAfterThePut late(control(0), stepped, deadline + std::chrono::milliseconds(1));
  const auto store = std::make_shared<PackStore>(
      data(0), late, nodes.node(0).memory(), stepped, blocking.get_executor(), [this] { return nodes.node(0).context().nodes().active().size(); }, small());
  const git::PackBytes where{2500, piece_bytes, {named(1), named(2), named(3)}};
  const auto bytes = git::encode_pack_index(git::ObjectFormat::sha1, where, {});
  const auto id = dagda::store::object_id(bytes);
  const auto put = call<IndexWritten>(world, [&](auto executor, auto done) { store->write_index(bytes, deadline, executor, done); });
  ASSERT_TRUE(put) << "never answered";
  EXPECT_FALSE(put->finished) << "a write past its deadline was answered as done";
  EXPECT_NE(put->why.find("past its deadline"), std::string::npos) << put->why;
  // The offer runs on the blocking pool after the answer, and needs the world
  // stepped to reach the others. Without it this waits out the bound.
  (void)dagda::test::run_paced(world, [&] { return late.offered.load(); }, std::chrono::seconds(30));
  EXPECT_EQ(late.offers.load(), 1) << "the index put was never offered";
  EXPECT_TRUE(stores.api(0).control().has(id));
  for (size_t i = 1; i < nodes.size(); ++i) EXPECT_TRUE(stores.api(i).control().has(id)) << "node " << i << " was never offered the index";
}

// A port onto a node's CONTROL objects whose offer is held until let go, so
// an offer outlasts any budget.
class HeldOffer final : public ControlStore {
 public:
  HeldOffer(ControlStore& real, std::shared_future<void> held) : _real(real), _held(std::move(held)) {}
  bool put(const dagda::store::ObjectId& id, std::span<const uint8_t> data) override { return _real.put(id, data); }
  dagda::store::ControlOffer offer(const std::vector<dagda::store::ObjectId>& ids) override {
    out = true;
    _held.wait();
    auto answer = _real.offer(ids);
    out = false;
    returned = true;
    return answer;
  }
  std::optional<dagda::store::Bytes> get(const dagda::store::ObjectId& id) override { return _real.get(id); }
  bool ensure_local(const dagda::store::ObjectId& id) override { return _real.ensure_local(id); }

  // An offer has begun and not returned; one has returned.
  std::atomic<bool> out{false};
  std::atomic<bool> returned{false};

 private:
  ControlStore& _real;
  std::shared_future<void> _held;
};

// A push's index budget, started at the offer, still bounds it: an offer
// that outlasts its budget is answered unfinished while it is still out.
TEST_F(PackStoreTest, AnIndexWhoseOfferOutlastsItsBudgetIsAnsweredUnfinished) {
  std::promise<void> let_go;
  HeldOffer held(control(0), let_go.get_future().share());
  const auto store = std::make_shared<PackStore>(
      data(0), held, nodes.node(0).memory(), time, blocking.get_executor(), [this] { return nodes.node(0).context().nodes().active().size(); }, small());
  const git::PackBytes where{2500, piece_bytes, {named(1), named(2), named(3)}};
  const auto bytes = git::encode_pack_index(git::ObjectFormat::sha1, where, {});
  const std::chrono::milliseconds budget(500);

  auto& asking = *outlive_stores(std::make_shared<boost::asio::thread_pool>(1));
  std::mutex mutex;
  std::optional<IndexWritten> written;
  store->write_index(bytes, PackStore::FromOffer{budget}, asking.get_executor(), [&](IndexWritten out) {
    std::lock_guard lock(mutex);
    written = std::move(out);
  });
  const auto answered = [&] {
    std::lock_guard lock(mutex);
    return written.has_value();
  };
  const auto from = time.now();
  (void)dagda::test::run_paced(world, [&] { return answered() || time.now() - from >= 3 * budget; });
  // Read before the offer is let go, so the answer is known to have come
  // while it was out.
  const bool early = answered();
  const bool still_out = held.out.load();
  let_go.set_value();
  // The offer returns before any assertion, so a red never leaves it running
  // on `held`, which this frame owns.
  EXPECT_TRUE(dagda::test::run_paced(world, [&] { return held.returned.load(); })) << "the offer never returned";
  ASSERT_TRUE(early) << "an offer past its budget was not answered";
  EXPECT_TRUE(still_out) << "the offer had returned before the answer was read";
  EXPECT_FALSE(written->finished);
  EXPECT_NE(written->why.find("writing a pack's index: not offered in 500 ms"), std::string::npos) << written->why;
  store->stop();
}

// An index its writer alone holds, the others cut off, is not taken as held
// by a majority, and says how many hold it. Control::offer takes no caller's
// deadline: cut off, it holds the calling thread past any deadline here
// (about 340 s a peer, one after another), so the answer comes only from our
// deadline, with no count. Enabled once Dagda bounds offer by its caller
// (told dagda-ee, 2026-12-14); never deleted.
TEST_F(PackStoreTest, DISABLED_AnIndexOnlyItsWriterHoldsIsNotTakenAsAMajority) {
  const git::PackBytes where{2500, piece_bytes, {named(1), named(2), named(3)}};
  const auto index = git::encode_pack_index(git::ObjectFormat::sha1, where, {});
  nodes.network().block(0, 1);
  nodes.network().block(0, 2);
  const auto put = call<IndexWritten>(world, [&](auto executor, auto done) { packs.at(0)->write_index(index, 2, cut_off, executor, done); });
  ASSERT_TRUE(put) << "never answered";
  EXPECT_FALSE(put->finished) << "an index only its writer holds was taken as held by a majority";
  EXPECT_EQ(put->held_by, 1u);
  EXPECT_NE(put->why.find("short of 2"), std::string::npos) << put->why;
  nodes.network().heal();
}

TEST_F(PackStoreTest, AnIndexNoNodeHoldsAndAPieceNotItsLengthFailTheRead) {
  PackId unknown{};
  unknown.bytes.fill(0x5c);
  const auto missing = index(1, unknown);
  ASSERT_TRUE(missing);
  EXPECT_FALSE(missing->finished);
  EXPECT_FALSE(missing->index);
  EXPECT_NE(missing->why.find("no node could supply it"), std::string::npos) << missing->why;

  // A piece of 10 bytes where the pack's first piece is 1000.
  const auto written = write(0, pack_bytes(10));
  ASSERT_TRUE(written && written->finished) << (written ? written->why : "never answered");
  const git::PackBytes where{2000, piece_bytes, {written->bytes.pieces[0], written->bytes.pieces[0]}};
  const auto got = read(1, where, 0, 10);
  ASSERT_TRUE(got);
  EXPECT_FALSE(got->finished);
  EXPECT_NE(got->why.find("not the 1000"), std::string::npos) << got->why;
}

// A push's index offer on Dagda 0.8.6 asks each active node in turn, and
// waits on one that never answers for the store's control_call and
// metadata_call: its budget is the index's bytes at the floor for each node
// active when it begins, this one at least, and a silent peer's calls.
TEST_F(PackStoreTest, AnIndexOfferIsBudgetedForTheNodesActiveNowAndASilentPeer) {
  size_t active = 3;
  auto options = small();
  options.silent_peer = std::chrono::seconds(10);
  const auto store =
      std::make_shared<PackStore>(data(0), control(0), nodes.node(0).memory(), time, blocking.get_executor(), [&active] { return active; }, options);
  const uint64_t bytes = 2 * floor_bytes;
  EXPECT_NE(index_offer_budget(bytes, 1, options.silent_peer), floor_period) << "the case cannot tell the budget from the floor";
  EXPECT_EQ(store->offer_budget(bytes), index_offer_budget(bytes, 3, options.silent_peer));
  active = 1;
  EXPECT_EQ(store->offer_budget(bytes), index_offer_budget(bytes, 1, options.silent_peer));
  active = 0;
  EXPECT_EQ(store->offer_budget(bytes), index_offer_budget(bytes, 1, options.silent_peer)) << "this node is active, whatever the roster says";
  store->stop();
}

// A port onto DATA objects whose every read is held until the case ends it,
// on the executor it was given. Writes nothing.
class HeldReads final : public DataStore {
 public:
  void write(dagda::store::Bytes, dagda::store::WriteOptions, std::chrono::milliseconds, boost::asio::any_io_executor, WriteDone) override {
    throw std::logic_error("held reads: a write");
  }
  void read(const dagda::store::ObjectId& id, dagda::store::ReadOptions, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
            ReadDone done) override {
    std::lock_guard lock(_mutex);
    _asks.push_back(Ask{id, deadline, std::move(executor), std::move(done)});
  }
  size_t asks() const {
    std::lock_guard lock(_mutex);
    return _asks.size();
  }
  std::chrono::milliseconds deadline(size_t at) const {
    std::lock_guard lock(_mutex);
    return _asks.at(at).deadline;
  }
  boost::asio::any_io_executor executor(size_t at) const {
    std::lock_guard lock(_mutex);
    return _asks.at(at).executor;
  }
  // Ends ask `at` as `end`, with `bytes` when served, posted to its executor.
  void end(size_t at, dagda::store::ReadEnd end, const std::vector<uint8_t>& bytes = {}) {
    dagda::store::ReadResult result;
    result.end = end;
    if (end == dagda::store::ReadEnd::served) {
      auto buffer = std::make_shared<dagda::store::ObjectBuffer>();
      buffer->bytes.assign(bytes.begin(), bytes.end());
      result.object = std::move(buffer);
    }
    std::lock_guard lock(_mutex);
    auto& ask = _asks.at(at);
    boost::asio::post(ask.executor, [done = ask.done, result = std::move(result)]() mutable { done(std::move(result)); });
  }

 private:
  struct Ask {
    dagda::store::ObjectId id;
    std::chrono::milliseconds deadline;
    boost::asio::any_io_executor executor;
    ReadDone done;
  };
  mutable std::mutex _mutex;
  std::vector<Ask> _asks;
};

// One piece read by several readers, each on its own executor, over held
// reads on stepped time.
class JoinedLoadTest : public PackStoreTest {
 protected:
  JoinedLoadTest()
      : store(std::make_shared<PackStore>(
            held, control(0), nodes.node(0).memory(), stepped, blocking.get_executor(), [this] { return nodes.node(0).context().nodes().active().size(); },
            small())),
        bytes(pack_bytes(piece_bytes)) {}
  ~JoinedLoadTest() override { store->stop(); }

  // A reader of the one piece, answered on `io`.
  std::shared_ptr<std::optional<RangeRead>> reader(boost::asio::io_context& io, std::chrono::milliseconds given, const git::PackBytes& where) {
    auto out = std::make_shared<std::optional<RangeRead>>();
    store->read(where, 0, where.length, given, io.get_executor(), [out](RangeRead read) { *out = std::move(read); });
    return out;
  }
  std::shared_ptr<std::optional<RangeRead>> reader(boost::asio::io_context& io, std::chrono::milliseconds given) { return reader(io, given, one); }
  // Runs what each executor has ready.
  void drain(std::initializer_list<boost::asio::io_context*> ios) {
    for (auto* io : ios) {
      io->restart();
      io->poll();
    }
  }

  dannan::test::SteppedTime stepped;
  HeldReads held;
  boost::asio::io_context io_a, io_b, io_c;
  std::shared_ptr<PackStore> store;
  const std::vector<uint8_t> bytes;
  const git::PackBytes one{piece_bytes, piece_bytes, {named(1)}};
};

// The red: a short first read, then a longer one joining it. The load ends
// past the first's deadline; the second, with time left, is asked for again
// with its own remaining time and gets the bytes. The store is asked twice.
TEST_F(JoinedLoadTest, AJoinerWithMoreTimeIsAskedForAgainWhenTheLoadEndsPastItsDeadline) {
  const auto a = reader(io_a, std::chrono::milliseconds(50));
  const auto b = reader(io_b, std::chrono::seconds(20));
  ASSERT_EQ(held.asks(), 1u) << "two reads of one piece at once are one load";
  stepped.advance(std::chrono::milliseconds(50));
  held.end(0, dagda::store::ReadEnd::timed_out);
  drain({&io_a, &io_b});
  ASSERT_TRUE(*a) << "the first reader was never told";
  EXPECT_FALSE((*a)->finished);
  ASSERT_EQ(held.asks(), 2u) << "a second ask: the joiner with time left was given the first load's end" << (*b ? ", told: " + (*b)->why : std::string());
  EXPECT_EQ(held.deadline(1), std::chrono::milliseconds(19950)) << "the joiner's remaining time";
  EXPECT_FALSE(*b) << "the joiner was answered before its load ended";
  held.end(1, dagda::store::ReadEnd::served, bytes);
  drain({&io_a, &io_b});
  ASSERT_TRUE(*b) << "the joiner was never told";
  ASSERT_TRUE((*b)->finished) << (*b)->why;
  EXPECT_EQ((*b)->bytes, bytes);
  EXPECT_EQ(held.asks(), 2u);
}

// Readers whose ends are the load's are told its timed_out, and it is asked once.
TEST_F(JoinedLoadTest, ReadersWithTheLoadsEndAreToldItsTimeoutAndAskNoMore) {
  const auto a = reader(io_a, std::chrono::milliseconds(50));
  const auto b = reader(io_b, std::chrono::milliseconds(50));
  stepped.advance(std::chrono::milliseconds(50));
  held.end(0, dagda::store::ReadEnd::timed_out);
  drain({&io_a, &io_b});
  ASSERT_TRUE(*a && *b) << "a reader was never told";
  EXPECT_FALSE((*a)->finished);
  EXPECT_FALSE((*b)->finished);
  EXPECT_EQ(held.asks(), 1u);
}

// A joiner whose end is later than the load's, but already past when the load
// ends, is told, not asked for again.
TEST_F(JoinedLoadTest, AJoinerWhoseTimeHasAlsoPassedIsToldNotAskedForAgain) {
  const auto a = reader(io_a, std::chrono::milliseconds(50));
  const auto b = reader(io_b, std::chrono::milliseconds(100));
  stepped.advance(std::chrono::milliseconds(150));
  held.end(0, dagda::store::ReadEnd::timed_out);
  drain({&io_a, &io_b});
  ASSERT_TRUE(*a && *b) << "a reader was never told";
  EXPECT_FALSE((*b)->finished);
  EXPECT_EQ(held.asks(), 1u) << "a reader past its own deadline was asked for again";
}

// Of three readers, the two with time left share one new ask, given the
// larger remaining time, and both get the bytes.
TEST_F(JoinedLoadTest, TheReadersLeftWithTimeShareOneAskGivenTheMostTimeAnyHas) {
  const auto a = reader(io_a, std::chrono::milliseconds(50));
  const auto b = reader(io_b, std::chrono::milliseconds(1000));
  const auto c = reader(io_c, std::chrono::milliseconds(5000));
  stepped.advance(std::chrono::milliseconds(50));
  held.end(0, dagda::store::ReadEnd::timed_out);
  drain({&io_a, &io_b, &io_c});
  ASSERT_EQ(held.asks(), 2u);
  EXPECT_EQ(held.deadline(1), std::chrono::milliseconds(4950));
  held.end(1, dagda::store::ReadEnd::served, bytes);
  drain({&io_a, &io_b, &io_c});
  ASSERT_TRUE(*b && *c) << "a reader was never told";
  EXPECT_TRUE((*b)->finished) << (*b)->why;
  EXPECT_TRUE((*c)->finished) << (*c)->why;
  EXPECT_EQ(held.asks(), 2u);
}

// A reader that comes while the second load is out shares it.
TEST_F(JoinedLoadTest, AReaderComingDuringTheSecondLoadSharesIt) {
  const auto a = reader(io_a, std::chrono::milliseconds(50));
  const auto b = reader(io_b, std::chrono::seconds(20));
  stepped.advance(std::chrono::milliseconds(50));
  held.end(0, dagda::store::ReadEnd::timed_out);
  drain({&io_a, &io_b});
  ASSERT_EQ(held.asks(), 2u);
  const auto c = reader(io_c, std::chrono::seconds(10));
  EXPECT_EQ(held.asks(), 2u) << "a reader during the second load asked again";
  held.end(1, dagda::store::ReadEnd::served, bytes);
  drain({&io_a, &io_b, &io_c});
  ASSERT_TRUE(*b && *c) << "a reader was never told";
  EXPECT_TRUE((*b)->finished) << (*b)->why;
  EXPECT_TRUE((*c)->finished) << (*c)->why;
}

// not_found and unavailable settle the load for every reader: none is asked
// for again, whatever time it has.
TEST_F(JoinedLoadTest, AnEndOtherThanTimedOutIsNeverAskedForAgain) {
  const git::PackBytes two{piece_bytes, piece_bytes, {named(2)}};
  size_t at = 0;
  for (const auto& [end, where] :
       std::vector<std::pair<dagda::store::ReadEnd, git::PackBytes>>{{dagda::store::ReadEnd::not_found, one}, {dagda::store::ReadEnd::unavailable, two}}) {
    const auto a = reader(io_a, std::chrono::milliseconds(50), where);
    const auto b = reader(io_b, std::chrono::seconds(20), where);
    held.end(at, end);
    drain({&io_a, &io_b});
    ASSERT_TRUE(*a && *b) << "a reader was never told, " << "end " << static_cast<int>(end);
    EXPECT_FALSE((*b)->finished);
    EXPECT_EQ(held.asks(), at + 1) << "end " << static_cast<int>(end) << " was asked for again";
    ++at;
  }
}

// A stopping node asks nothing more.
TEST_F(JoinedLoadTest, AStoppingStoreAsksForNothingAgain) {
  const auto a = reader(io_a, std::chrono::milliseconds(50));
  const auto b = reader(io_b, std::chrono::seconds(20));
  store->stop();
  stepped.advance(std::chrono::milliseconds(50));
  held.end(0, dagda::store::ReadEnd::timed_out);
  drain({&io_a, &io_b});
  EXPECT_EQ(held.asks(), 1u) << "a stopping store asked again";
}

// The second ask runs on the executor of the reader whose time it takes, so
// the first reader's executor stopping once it is answered leaves the rest
// served.
TEST_F(JoinedLoadTest, TheSecondAskRunsOnTheExecutorOfTheReaderWhoseTimeItTakes) {
  const auto a = reader(io_a, std::chrono::milliseconds(50));
  const auto b = reader(io_b, std::chrono::seconds(20));
  stepped.advance(std::chrono::milliseconds(50));
  held.end(0, dagda::store::ReadEnd::timed_out);
  drain({&io_a, &io_b});
  ASSERT_TRUE(*a) << "the first reader was never told";
  io_a.stop();
  ASSERT_EQ(held.asks(), 2u);
  EXPECT_TRUE(held.executor(1) == boost::asio::any_io_executor(io_b.get_executor())) << "the second ask is not on the joiner's executor";
  held.end(1, dagda::store::ReadEnd::served, bytes);
  drain({&io_b});
  ASSERT_TRUE(*b) << "the joiner was never told";
  EXPECT_TRUE((*b)->finished) << (*b)->why;
}

}  // namespace
}  // namespace ilmarinen::repo
