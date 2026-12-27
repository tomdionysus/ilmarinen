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
// one larger than a peer takes, which is not put at all; an index no node
// holds, and a piece not the length its place takes, fail the read; a write
// short of its spread is enough for a push and not for a repack, and a piece's
// answer reaches its reader (cluster design, 3.4 and 5, over the object port);
// a range past the pack is refused before anything starts. The caches keep at
// least the newest value whole, dropping the least recent past their bound
// (discipline 5).
//
// Readers of one piece share its load, and each keeps its own limit: one that
// runs out ends its own wait alone, a load that ran out is made again with the
// longest time left among those still waiting, and one nobody waits for is
// cancelled.
//
// A stop (law 4) ends every operation out, long before its deadline, and lets
// the executor it was to complete on be joined; work still waiting for a
// blocking thread then writes nothing and asks no peer. Every call after the
// stop ends unfinished, saying the node is stopping.

#include <gtest/gtest.h>

#include <atomic>
#include <boost/asio/post.hpp>
#include <boost/asio/thread_pool.hpp>
#include <chrono>
#include <deque>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "ilmarinen/repo/byte_cache.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/test/fixtures/memory_spool.h"
#include "ilmarinen/test/fixtures/scripted_pack_objects.h"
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
  PackStoreTest() : world(17), nodes(world, 3, faults(), 0, 0, false), stores(nodes, store_options()), blocking(2) {
    nodes.start_all();
    if (!dagda::test::run_paced(world, [&] { return testing::everyone_knows_everyone(nodes); })) ADD_FAILURE() << "the nodes never met";
    for (size_t i = 0; i < nodes.size(); ++i) {
      objects.push_back(std::make_shared<testing::ScriptedPackObjects>(std::make_shared<DagdaPackObjects>(stores.api(i))));
      packs.push_back(make(i));
    }
    spool = std::filesystem::path("spool") / ::testing::UnitTest::GetInstance()->current_test_info()->name();
  }
  ~PackStoreTest() override { blocking.join(); }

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
    return std::make_shared<PackStore>(objects.at(i), std::make_shared<DagdaControlReads>(stores.api(i)), nodes.node(i).memory(), time, blocking.get_executor(),
                                       options);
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
  SimNodes nodes;
  dagda::test::SimStore stores;
  boost::asio::thread_pool blocking;
  // What each node's pack store keeps its objects through.
  std::vector<std::shared_ptr<testing::ScriptedPackObjects>> objects;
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
  auto lease = memory.acquire(WorkClass::foreground, dannan::sched::MemoryOwner::hosted, room, dannan::contract::Clock::now() + std::chrono::seconds(10));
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

// Status names who holds a node's memory: the cache's figure is given by name,
// not by a bare number.
TEST_F(PackStoreTest, ThePieceCachesMemoryIsGivenByName) {
  const auto written = write(0, pack_bytes(2500));
  ASSERT_TRUE(written && written->finished) << (written ? written->why : "never answered");
  const auto got = read(1, written->bytes, 0, 2500);
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  const auto stats = nodes.node(1).memory().stats();
  ASSERT_EQ(stats.owner_bytes.count(piece_cache_owner), 1u);
  const auto name = stats.owner_names.find(piece_cache_owner);
  ASSERT_NE(name, stats.owner_names.end()) << "the piece cache's figure has no name";
  EXPECT_EQ(name->second, "ilmarinen/piece_cache");
}

// One load of a piece serves all who want it, and each reader's limit ends that
// reader's wait alone.
class SharedPieceTest : public PackStoreTest {
 protected:
  void SetUp() override {
    const auto written = write(0, bytes);
    ASSERT_TRUE(written && written->finished) << (written ? written->why : "never answered");
    where = written->bytes;
    objects.at(1)->hold_reads();
  }
  // Reads the piece whole on node 1; its answer is got.at() of what this gives.
  size_t reader(std::chrono::milliseconds limit) {
    const size_t at = got.size();
    got.emplace_back();
    packs.at(1)->read(where, 0, bytes.size(), limit, world.io.get_executor(), [answers = answers, at](RangeRead read) { answers->at(at) = std::move(read); });
    return at;
  }
  bool answered(size_t at) {
    return dagda::test::run_paced(world, [&] { return got.at(at).has_value(); });
  }
  std::vector<testing::ScriptedPackObjects::HeldRead> loads() { return objects.at(1)->held_reads(); }
  static bool cancelled(const testing::ScriptedPackObjects::HeldRead& load) { return load.cancelled && load.cancelled->load(); }
  void expect_whole(size_t at) {
    ASSERT_TRUE(answered(at));
    EXPECT_TRUE(got.at(at)->finished) << got.at(at)->why;
    EXPECT_EQ(got.at(at)->bytes, bytes);
  }

  const std::vector<uint8_t> bytes = pack_bytes(700);
  git::PackBytes where;
  // Shared with the reads: one still out may outlive the test.
  const std::shared_ptr<std::deque<std::optional<RangeRead>>> answers = std::make_shared<std::deque<std::optional<RangeRead>>>();
  std::deque<std::optional<RangeRead>>& got = *answers;
};

TEST_F(SharedPieceTest, AReadersLimitEndsItsOwnWaitAlone) {
  const auto brief = reader(std::chrono::milliseconds(50));
  const auto other = reader(deadline);
  ASSERT_TRUE(answered(brief));
  EXPECT_FALSE(got.at(brief)->finished);
  EXPECT_FALSE(got.at(other));
  // Out of time by its first reader's limit, it is made again for the other.
  ASSERT_EQ(loads().size(), 1u) << "readers of one piece share its load";
  EXPECT_FALSE(cancelled(loads().at(0))) << "cancelled with a reader still waiting";
  loads().at(0).answer({ObjectAnswer::unfinished, {}, "past its deadline"});
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return loads().size() == 2 || got.at(other); }));
  ASSERT_FALSE(got.at(other)) << "ended by another's limit: " << got.at(other)->why;
  loads().at(1).answer({ObjectAnswer::found, bytes, {}});
  expect_whole(other);
}

TEST_F(SharedPieceTest, ALoadMadeAgainHasTheLongestTimeOfThoseWhoJoinedIt) {
  const auto first = reader(deadline / 4);
  EXPECT_EQ(loads().at(0).given, deadline / 4);
  const auto second = reader(deadline / 2);
  const auto third = reader(deadline);
  ASSERT_EQ(loads().size(), 1u) << "readers of one piece share its load";

  loads().at(0).answer({ObjectAnswer::unfinished, {}, "past its deadline"});
  ASSERT_TRUE(answered(first));
  EXPECT_FALSE(got.at(first)->finished);
  ASSERT_FALSE(got.at(second)) << "ended by another's limit: " << got.at(second)->why;
  ASSERT_FALSE(got.at(third)) << "ended by another's limit: " << got.at(third)->why;
  ASSERT_EQ(loads().size(), 2u);
  EXPECT_GT(loads().at(1).given, deadline / 2);
  EXPECT_LE(loads().at(1).given, deadline);

  loads().at(1).answer({ObjectAnswer::found, bytes, {}});
  expect_whole(second);
  expect_whole(third);
  EXPECT_EQ(loads().size(), 2u);
}

TEST_F(SharedPieceTest, ALoadNoReaderWaitsForIsCancelled) {
  const auto first = reader(std::chrono::milliseconds(50));
  const auto second = reader(std::chrono::milliseconds(100));
  ASSERT_TRUE(answered(first));
  ASSERT_EQ(loads().size(), 1u);
  EXPECT_FALSE(cancelled(loads().at(0))) << "cancelled with a reader still waiting";
  ASSERT_TRUE(answered(second));
  EXPECT_TRUE(cancelled(loads().at(0)));

  // Its end, whenever it comes, is nothing to the load a later reader began.
  const auto later = reader(deadline);
  ASSERT_EQ(loads().size(), 2u) << "joined a load that was cancelled";
  loads().at(0).answer({ObjectAnswer::unfinished, {}, "cancelled"});
  loads().at(1).answer({ObjectAnswer::found, bytes, {}});
  expect_whole(later);
  EXPECT_EQ(loads().size(), 2u);
}

TEST_F(PackStoreTest, AStopEndsWhatIsOutAndItsWorkNotBegunReachesNoStore) {
  // One blocking thread, held: every call below waits for it.
  boost::asio::thread_pool one(1);
  std::promise<void> let_go;
  boost::asio::post(one, [held = let_go.get_future().share()] { held.wait(); });
  const auto store =
      std::make_shared<PackStore>(objects.at(0), std::make_shared<DagdaControlReads>(stores.api(0)), nodes.node(0).memory(), time, one.get_executor(), small());
  // Held by node 1 alone: node 0 has it only if it asks for it.
  const auto elsewhere = pack_bytes(300);
  const auto there = dagda::store::object_id(elsewhere);
  ASSERT_TRUE(stores.api(1).control().put(there, elsewhere));
  const auto fresh = pack_bytes(400);
  files.put(spool, pack_bytes(6));

  boost::asio::thread_pool asking(1);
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
  EXPECT_THROW(
      PackStore(objects.at(0), std::make_shared<DagdaControlReads>(stores.api(0)), nodes.node(0).memory(), time, blocking.get_executor(), PackStoreOptions{0}),
      std::invalid_argument);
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
  const auto joined = call<PiecesWritten>(
      world, [&](auto executor, auto done) { packs.at(0)->write_pieces(files.open(spool), bytes.size(), HeldOn::spread, deadline, executor, done); });
  ASSERT_TRUE(joined && joined->finished) << (joined ? joined->why : "never answered");
  EXPECT_EQ(joined->sought, 2u) << "a majority of the replication set of three";

  nodes.network().block(0, 1);
  nodes.network().block(0, 2);
  const auto other = pack_bytes(2600);
  files.put(spool, other);
  const auto cut = call<PiecesWritten>(
      world, [&](auto executor, auto done) { packs.at(0)->write_pieces(files.open(spool), other.size(), HeldOn::spread, cut_off, executor, done); });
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
  EXPECT_EQ(missing->answer, ObjectAnswer::unreachable) << "a miss among the nodes reached proves no loss";
  EXPECT_NE(missing->why.find("not found on any node this one can reach"), std::string::npos) << missing->why;

  // A piece of 10 bytes where the pack's first piece is 1000.
  const auto written = write(0, pack_bytes(10));
  ASSERT_TRUE(written && written->finished) << (written ? written->why : "never answered");
  const git::PackBytes where{2000, piece_bytes, {written->bytes.pieces[0], written->bytes.pieces[0]}};
  const auto got = read(1, where, 0, 10);
  ASSERT_TRUE(got);
  EXPECT_FALSE(got->finished);
  EXPECT_NE(got->why.find("not the 1000"), std::string::npos) << got->why;
}

// A node knows only what the nodes it reaches hold, so a piece none of them
// gives is never told as one no node holds: this text reaches git's client.
TEST_F(PackStoreTest, APieceNotFoundIsToldAsNotFoundOnTheNodesInReach) {
  const git::PackBytes where{1000, piece_bytes, {named(1)}};
  const auto got = read(1, where, 0, 10);
  ASSERT_TRUE(got);
  EXPECT_FALSE(got->finished);
  EXPECT_EQ(got->answer, ObjectAnswer::unreachable);
  EXPECT_EQ(got->why.find("no node"), std::string::npos) << got->why;
  EXPECT_NE(got->why.find("not found on any node this one can reach"), std::string::npos) << got->why;
}

// A write short of its spread is a report, never a refusal (cluster design,
// 3.4), so what is enough is decided here: a repack's pieces replace sources
// every replica holds and need the spread; a push's need one node.
TEST_F(PackStoreTest, AWriteShortOfItsSpreadIsEnoughForAPushAndNotForARepack) {
  objects.at(0)->reach(1, 2);
  const auto bytes = pack_bytes(2500);
  const auto pushed = write(0, bytes);
  ASSERT_TRUE(pushed);
  EXPECT_TRUE(pushed->finished) << pushed->why;
  const auto repacked = call<PiecesWritten>(
      world, [&](auto executor, auto done) { packs.at(0)->write_pieces(files.open(spool), bytes.size(), HeldOn::spread, deadline, executor, done); });
  ASSERT_TRUE(repacked);
  EXPECT_FALSE(repacked->finished) << "pieces short of their spread were taken for a repack";
  EXPECT_NE(repacked->why.find("held by 1 of the 2 nodes sought"), std::string::npos) << repacked->why;
}

TEST_F(PackStoreTest, AWriteNoNodeHoldsIsNotEnoughForAPush) {
  objects.at(0)->reach(0, 2);
  const auto pushed = write(0, pack_bytes(10));
  ASSERT_TRUE(pushed);
  EXPECT_FALSE(pushed->finished) << "a push no node holds was taken";
}

// The object read's answers (cluster design, 5) reach the reader apart, and a
// miss is not remembered: the piece is read once a node that holds it is back.
TEST_F(PackStoreTest, APiecesAnswerIsCarriedAndAMissIsAskedAgain) {
  const auto written = write(0, pack_bytes(10));
  ASSERT_TRUE(written && written->finished) << (written ? written->why : "never answered");
  const auto piece = object_of(written->bytes.pieces.at(0));
  for (const auto answer : {ObjectAnswer::unreachable, ObjectAnswer::not_found, ObjectAnswer::gone, ObjectAnswer::unfinished}) {
    objects.at(1)->answer(piece, answer);
    const auto got = read(1, written->bytes, 0, 10);
    ASSERT_TRUE(got);
    EXPECT_FALSE(got->finished);
    EXPECT_EQ(got->answer, answer);
    EXPECT_NE(got->why.find(answer_text(answer)), std::string::npos) << got->why;
  }
  objects.at(1)->forget(piece);
  const auto back = read(1, written->bytes, 0, 10);
  ASSERT_TRUE(back);
  EXPECT_TRUE(back->finished) << back->why;
}

TEST_F(PackStoreTest, APieceReadThatCouldNotBeginIsToldAndTheNextOneIsMade) {
  const auto written = write(0, pack_bytes(10));
  ASSERT_TRUE(written && written->finished) << (written ? written->why : "never answered");
  objects.at(1)->throw_once("no room for a read");
  const auto failed = read(1, written->bytes, 0, 10);
  ASSERT_TRUE(failed);
  EXPECT_FALSE(failed->finished);
  EXPECT_NE(failed->why.find("no room for a read"), std::string::npos) << failed->why;
  const auto next = read(1, written->bytes, 0, 10);
  ASSERT_TRUE(next);
  EXPECT_TRUE(next->finished) << next->why;
}

TEST_F(PackStoreTest, APackStoreWithNoStoreBeneathItIsRefusedAtStart) {
  const auto control = std::make_shared<DagdaControlReads>(stores.api(0));
  EXPECT_THROW(PackStore(nullptr, control, nodes.node(0).memory(), time, blocking.get_executor(), small()), std::invalid_argument);
  EXPECT_THROW(PackStore(objects.at(0), nullptr, nodes.node(0).memory(), time, blocking.get_executor(), small()), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::repo
