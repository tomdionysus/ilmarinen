//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The copy census (repo/copy_census.h; design 4.4, Dagda's copy count,
// contract 7), on three simulated Dagda nodes:
//
// - a pack pushed through one node is listed by every node, once converged:
//   each piece its index names, once, with Dagda's copy count, every copy
//   held once the store has made them; its index, a CONTROL object Dagda does
//   not count, listed as uncounted and never as held;
// - a repository with no packs is an empty census, finished and complete;
// - no more than `in_flight` copy counts are asked at once, and each answer is
//   reported as Dagda gave it;
// - past `max_objects` the census stops and says it is not complete;
// - pages (Tom, 2027-01-01: cursor pages, each its own head; LDC's
//   conditions that day): an LFS object larger than a page is listed whole
//   over pages of at most `max_objects`, each naming its head; a page that
//   ends inside a pack is resumed there, each object listed once; an LFS
//   object superseded between pages is listed again from its new
//   candidate's start, never at an offset into it; a count not answered by
//   its page's deadline is unknown and the next page goes on; a page its
//   deadline ends before anything is done names where it was and gives no
//   next; a cursor past its source's end is refused; a cursor is read in its
//   one canonical form only, and an LFS candidate's identity differs
//   whenever its value does; a deleted multi-pack or reachability index
//   is no object to count; no count is asked with less than its ask time
//   left, so none is unknown only for where it fell in a page, and a page
//   deadline shorter than the ask time is each count's time;
// - a Git LFS object's pieces (design 4.7: DATA, as a pack's are) are listed
//   with Dagda's copy count, each once: every candidate's when two nodes
//   stored one object apart, once when two objects name the same pieces,
//   through every page of the record's listing, and within `max_objects`;
// - a deadline already passed fails the census, on the caller's executor,
//   never inline;
// - a page ends at its deadline, by a timer of the pack store's time, and
//   no count answered after it is recorded: the counts still being asked are
//   unknown, and the next page starts at the first never asked; the last
//   count answered late leaves the census incomplete; a census no count ever
//   answers is told at its deadline, timed on the pack store's own clock; a
//   census that ended first lets its deadline's wait go, is told once, and
//   its deadline passing changes nothing (review b1);
// - two censuses of one repository run at once, and the end of one, with its
//   late answers, does not touch the other;
// - a census needs its collaborators and limits of at least 1.

#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio/io_context.hpp>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/encoding/base.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/repo/copy_census.h"
#include "ilmarinen/repo/lfs_store.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::repo {
namespace {

using testing::call;
constexpr auto sha1 = git::ObjectFormat::sha1;

class CopyCensusTest : public testing::SimRepositories {
 protected:
  // The stored repository's pack, pushed through node 0; its pieces.
  std::set<dagda::store::ObjectId> push(const RepoId& repo) {
    std::set<dagda::store::ObjectId> out;
    EXPECT_TRUE(commit(0, {CreateRepo{repo, {sha1, "refs/heads/main"}}}).done());
    const auto pack = store_pack(0, repo, r.pack);
    if (!pack) return out;
    const auto pushed = commit(0, {*pack, UpdateRef{repo, "refs/heads/main", git::ObjectId::null(sha1), r.c3}}, true);
    EXPECT_TRUE(pushed.done()) << pushed.why;
    index = pack->pack;
    out.insert(pack->extents.begin(), pack->extents.end());
    return out;
  }

  // Node `i`'s Dagda copy count, as the composition root binds it.
  CopyCounter dagda_counter(size_t i) {
    return [this, i](const dagda::store::ObjectId& id, std::chrono::milliseconds wait, boost::asio::any_io_executor executor,
                     std::function<void(CopyCount)> done) { stores.api(i).objects().copies(id, wait, std::move(executor), std::move(done)); };
  }

  // A one-shot timer of the world's time, which the fixture's pack stores
  // measure by, as the root binds the node's.
  // The handlers ready on the world now, and those they post, run to the
  // last; nothing steps the world or waits. A stepped time's move runs its
  // watches inside the move, so after it everything a due timer starts is
  // here: no bound of any clock is needed, since a timer not due, or never
  // set, leaves nothing ready.
  void run_ready() {
    world.io.restart();
    world.io.poll();
  }

  std::shared_ptr<CopyCensus> census_on(size_t i, CopyCounter counter, CensusLimits limits = {}) {
    return std::make_shared<CopyCensus>(repositories.at(i), packs.at(i), std::move(counter), limits);
  }

  // Node 0's pack store on `stepped`, with pieces small enough that a pack
  // has more than a few; the repository's pieces, pushed through it.
  std::set<dagda::store::ObjectId> push_stepped(dannan::test::SteppedTime& stepped, const RepoId& repo) {
    PackStoreOptions options;
    options.piece_bytes = 100;
    packs.at(0) = std::make_shared<PackStore>(
        *data_stores.at(0), *control_stores.at(0), nodes.node(0).memory(), stepped, blocking.get_executor(),
        [this] { return nodes.node(0).context().nodes().active().size(); }, options);
    return push(repo);
  }

  struct Asked {
    dagda::store::ObjectId id;
    boost::asio::any_io_executor executor;
    std::function<void(CopyCount)> done;
  };
  // A counter that holds every ask in `pending` for the test to answer.
  static CopyCounter held_in(std::vector<Asked>& pending) {
    return [&pending](const dagda::store::ObjectId& id, std::chrono::milliseconds, boost::asio::any_io_executor executor, std::function<void(CopyCount)> done) {
      pending.push_back({id, std::move(executor), std::move(done)});
    };
  }
  // Answers `asked` with every copy held; counts it in `answered` once run.
  static void answer(Asked asked, size_t& answered) {
    CopyCount count;
    count.id = asked.id;
    count.wanted = 3;
    count.held = 3;
    boost::asio::post(asked.executor, [done = std::move(asked.done), count, &answered] {
      done(count);
      ++answered;
    });
  }

  std::optional<Census> count(const std::shared_ptr<CopyCensus>& census, const RepoId& repo, std::chrono::milliseconds wait = deadline,
                              const std::optional<CensusCursor>& after = std::nullopt) {
    return call<Census>(world, [&](auto executor, auto done) { census->count(repo, after, wait, executor, done); });
  }

  // Every page of `repo` from `after` to its end, following `next`; fails on
  // a page not finished, one whose next is its own cursor, or past `most`.
  std::vector<Census> pages(const std::shared_ptr<CopyCensus>& census, const RepoId& repo, std::optional<CensusCursor> after = std::nullopt, size_t most = 64) {
    std::vector<Census> out;
    for (;;) {
      auto got = count(census, repo, deadline, after);
      if (!got) {
        ADD_FAILURE() << "page " << out.size() << " never answered";
        return out;
      }
      if (!got->finished) {
        ADD_FAILURE() << "page " << out.size() << ": " << got->why;
        return out;
      }
      if (got->next && after && *got->next == *after) {
        ADD_FAILURE() << "page " << out.size() << " did not move on from " << to_string(*after);
        return out;
      }
      out.push_back(std::move(*got));
      if (!out.back().next) return out;
      if (out.size() == most) {
        ADD_FAILURE() << "more than " << most << " pages";
        return out;
      }
      after = out.back().next;
    }
  }

  // How many times each object is listed over `got`, counted or not.
  static std::map<dagda::store::ObjectId, size_t> times_listed(const std::vector<Census>& got) {
    std::map<dagda::store::ObjectId, size_t> out;
    for (const auto& page : got) {
      for (const auto& object : page.objects) ++out[object.id];
      for (const auto& object : page.uncounted) ++out[object.id];
    }
    return out;
  }

  // Bytes of `pieces_of` pieces, written through node `i`'s pack store, and
  // the commit that would name them as an LFS object; `seed` makes them
  // unlike any other's.
  std::optional<AddLfsObject> store_lfs(size_t i, const RepoId& repo, uint8_t seed, size_t pieces_of = 3) {
    const auto file = spool / ("lfs-" + std::to_string(seed));
    std::vector<uint8_t> content((pieces_of - 1) * piece_bytes + 500);
    for (size_t at = 0; at < content.size(); ++at) content[at] = static_cast<uint8_t>((at * 131 + seed * 17 + at / 1000) & 0xff);
    // Each piece its own object: its index in its first four bytes.
    for (size_t k = 0; k * piece_bytes < content.size(); ++k)
      for (size_t b = 0; b < 4 && k * piece_bytes + b < content.size(); ++b) content[k * piece_bytes + b] = static_cast<uint8_t>(k >> (8 * b));
    files.put(file, content);
    const auto written = call<PiecesWritten>(world, [&](auto executor, auto done) {
      packs.at(i)->write_pieces(files.open(file), content.size(), PackStore::EachPiece{lfs_piece_budget(piece_bytes)}, executor, done);
    });
    files.remove(file);
    if (!written || !written->finished) {
      ADD_FAILURE() << "lfs pieces: " << (written ? written->why : "never answered");
      return std::nullopt;
    }
    const auto named = call<LfsNamed>(world, [&](auto executor, auto done) { name_lfs(packs.at(i), written->bytes, executor, done); });
    if (!named || !named->finished) {
      ADD_FAILURE() << "lfs named: " << (named ? named->why : "never answered");
      return std::nullopt;
    }
    return AddLfsObject{repo, dannan::identity::sha256(content).bytes, named->value, named->data};
  }

  static std::set<dagda::store::ObjectId> pieces_of(const LfsValue& bytes) {
    std::set<dagda::store::ObjectId> out;
    for (const auto& piece : bytes.pieces) out.insert(object_of(piece));
    return out;
  }
  // Every piece the object's commit claims: its value's and its data's.
  static std::set<dagda::store::ObjectId> pieces_of(const AddLfsObject& op) {
    auto out = pieces_of(op.bytes);
    for (const auto& piece : op.data) out.insert(object_of(piece));
    return out;
  }

  // A counter that answers every copy held, without Dagda.
  static CopyCounter all_held() {
    return [](const dagda::store::ObjectId& id, std::chrono::milliseconds, boost::asio::any_io_executor executor, std::function<void(CopyCount)> done) {
      CopyCount count;
      count.id = id;
      count.wanted = 3;
      count.held = 3;
      boost::asio::post(executor, [done = std::move(done), count] { done(count); });
    };
  }

  // The listed objects of `kind`, failing on one listed twice.
  static std::set<dagda::store::ObjectId> listed_of(const Census& got, StoredKind kind) {
    std::set<dagda::store::ObjectId> all, out;
    for (const auto& object : got.objects) {
      EXPECT_TRUE(all.insert(object.id).second) << "listed twice";
      if (object.kind == kind) out.insert(object.id);
    }
    return out;
  }

  testing::StoredRepository r;
  PackId index{};
};

TEST_F(CopyCensusTest, APushThroughOneNodeIsCountedFromEveryNodeUntilEveryCopyIsHeld) {
  const auto repo = RepoId::random();
  const auto named = push(repo);
  ASSERT_GE(named.size(), 1u);

  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto census = census_on(i, dagda_counter(i));
    std::optional<Census> got;
    bool held = false;
    for (int attempt = 0; attempt < 100 && !held; ++attempt) {
      converge(i, repo);
      got = count(census, repo);
      ASSERT_TRUE(got && got->finished) << "node " << i << ": " << (got ? got->why : "never answered");
      held = !got->objects.empty() && std::all_of(got->objects.begin(), got->objects.end(), [](const StoredCopies& c) {
        return c.count.wanted > 0 && c.count.held == c.count.wanted && c.count.unanswered.empty();
      });
      if (!held) dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
    }
    ASSERT_TRUE(got);
    EXPECT_TRUE(held) << "node " << i << ": the copies were never all held";
    EXPECT_TRUE(got->complete);
    std::set<dagda::store::ObjectId> listed;
    for (const auto& object : got->objects) {
      EXPECT_TRUE(listed.insert(object.id).second) << "listed twice";
      EXPECT_EQ(object.kind, StoredKind::pack_piece);
      EXPECT_EQ(object.count.id, object.id);
      EXPECT_EQ(object.count.holders.size(), object.count.held);
    }
    EXPECT_EQ(listed, named) << "node " << i;
    ASSERT_EQ(got->uncounted.size(), 1u);
    EXPECT_EQ(got->uncounted.front().id, index);
    EXPECT_EQ(got->uncounted.front().kind, StoredKind::pack_index);
  }
}

TEST_F(CopyCensusTest, ARepositoryWithNoPacksIsAnEmptyCompleteCensus) {
  const auto repo = RepoId::random();
  ASSERT_TRUE(commit(0, {CreateRepo{repo, {sha1, "refs/heads/main"}}}).done());
  converge(0, repo);
  const auto census = census_on(0, dagda_counter(0));
  const auto got = count(census, repo);
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  EXPECT_TRUE(got->complete);
  EXPECT_TRUE(got->objects.empty());
  EXPECT_TRUE(got->uncounted.empty());
}

TEST_F(CopyCensusTest, ADeletedMultiPackIndexOrReachabilityIndexIsNoObjectToCount) {
  // The zero id, which no object has, is either index's deletion
  // (records.h), written only by the purge of a deleted repository. The
  // copies route finds the repository live in the directory and then counts
  // its record, so a delete and purge landing between the two, or between
  // two pages, leave the census the deletions. A slot of deletions only
  // reads as none; its census lists neither.
  const auto repo = RepoId::random();
  PackId midx{}, reach{};
  midx.bytes.fill(0x63);
  reach.bytes.fill(0x64);
  ASSERT_TRUE(commit(0, {CreateRepo{repo, {sha1, "refs/heads/main"}}}).done());
  ASSERT_TRUE(commit(0, {SetMultiPackIndex{repo, midx}, SetReachIndex{repo, reach}}, true).done());
  ASSERT_TRUE(commit(0, {DeleteRepo{repo}}).done());
  ASSERT_TRUE(commit(0, {PurgeKeys{repo, {midx_key(repo), reach_key(repo)}}}).done());
  converge(0, repo);
  const auto got = count(census_on(0, dagda_counter(0)), repo);
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  EXPECT_TRUE(got->complete);
  EXPECT_TRUE(got->objects.empty());
  EXPECT_TRUE(got->uncounted.empty());
  EXPECT_TRUE(got->unknown.empty());
  EXPECT_FALSE(got->next);
}

TEST_F(CopyCensusTest, AnIndexDeletedBesideARepackAcrossASplitListsTheRepackAlone) {
  // A repack on one side of a split, a delete and purge on the other: each
  // write supersedes only what it saw, so the healed slot holds the new
  // index beside the deletion, reads as live, and gives the census both
  // candidates. The deletion is no object: the census lists the new indexes
  // and never the zero id. Both slots get a zero candidate; a walk that lists
  // an id once, whatever its kind, shows only the first, the multi-pack one.
  // This guards the walk: the copies route resolves the repository through
  // the directory, which this case never writes, so it would answer 404 here;
  // a caller could meet the zero only through a directory record a split
  // brings back before the next purge (purge.h).
  const auto repo = RepoId::random();
  PackId midx{}, reach{}, repacked{}, rebuilt{};
  midx.bytes.fill(0x63);
  reach.bytes.fill(0x64);
  repacked.bytes.fill(0x65);
  rebuilt.bytes.fill(0x66);
  ASSERT_TRUE(commit(0, {CreateRepo{repo, {sha1, "refs/heads/main"}}}).done());
  ASSERT_TRUE(commit(0, {SetMultiPackIndex{repo, midx}, SetReachIndex{repo, reach}}, true).done());
  converge(1, repo);
  nodes.network().partition({{0}, {1, 2}});
  const auto gone = commit(0, {DeleteRepo{repo}});
  ASSERT_TRUE(gone.done()) << gone.why;
  const auto purged = commit(0, {PurgeKeys{repo, {midx_key(repo), reach_key(repo)}}});
  ASSERT_TRUE(purged.done()) << purged.why;
  // The cause, taken from the maintenance tests' comment and not read in the
  // commit path: a call to a node cut away ends only at its whole deadline,
  // so the repack waits until node 1 counts node 0 as gone, as they do.
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return nodes.node(1).context().nodes().active().size() == 2; })) << "node 1 never saw node 0 gone";
  const auto repack = commit(1, {SetMultiPackIndex{repo, repacked}, SetReachIndex{repo, rebuilt}}, true);
  ASSERT_TRUE(repack.done()) << repack.why;
  nodes.network().heal();
  size_t candidates = 0;
  for (int attempt = 0; attempt < 200 && candidates < 2; ++attempt) {
    converge(0, repo);
    const auto held =
        call<Found<MidxSlot>>(world, [&](auto executor, auto done) { repositories.at(0)->multi_pack_index(repo, std::nullopt, deadline, executor, done); });
    candidates = held && held->finished && held->value ? held->value->candidates.size() : 0;
    if (candidates < 2) dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
  }
  ASSERT_EQ(candidates, 2u) << "node 0 never held the repack beside the deletion";
  const auto got = count(census_on(0, dagda_counter(0)), repo);
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  EXPECT_TRUE(got->complete);
  std::set<std::pair<dagda::store::ObjectId, StoredKind>> uncounted;
  for (const auto& object : got->uncounted) uncounted.insert({object.id, object.kind});
  const std::set<std::pair<dagda::store::ObjectId, StoredKind>> want{{repacked, StoredKind::multi_pack_index}, {rebuilt, StoredKind::reach_index}};
  EXPECT_EQ(uncounted, want) << "a deletion listed as an object, or the repack missed";
  EXPECT_EQ(got->uncounted.size(), 2u);
  EXPECT_TRUE(got->objects.empty());
}

TEST_F(CopyCensusTest, NoMoreThanInFlightCountsAreAskedAtOnceAndEachIsReportedAsGiven) {
  const auto repo = RepoId::random();
  const auto named = push(repo);
  ASSERT_GE(named.size(), 2u) << "too few pieces to see the bound";

  auto pending = std::make_shared<std::vector<Asked>>();
  size_t most = 0;
  CensusLimits limits;
  limits.in_flight = 1;
  const auto census = census_on(
      0,
      [pending, &most](const dagda::store::ObjectId& id, std::chrono::milliseconds, boost::asio::any_io_executor executor,
                       std::function<void(CopyCount)> done) {
        pending->push_back({id, std::move(executor), std::move(done)});
        most = std::max(most, pending->size());
      },
      limits);

  auto result = std::make_shared<std::optional<Census>>();
  census->count(repo, std::nullopt, deadline, world.io.get_executor(), [result](Census got) { *result = std::move(got); });
  size_t answered = 0;
  while (!result->has_value()) {
    ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !pending->empty() || result->has_value(); })) << "the census stalled";
    if (result->has_value()) break;
    auto asked = std::move(pending->front());
    pending->erase(pending->begin());
    CopyCount count;
    count.id = asked.id;
    count.wanted = 3;
    count.held = 2;
    count.holders = {nodes.id(0), nodes.id(1)};
    count.absent = {nodes.id(2)};
    count.owed = true;
    boost::asio::post(asked.executor, [done = std::move(asked.done), count] { done(count); });
    ++answered;
  }
  const auto& got = **result;
  ASSERT_TRUE(got.finished) << got.why;
  EXPECT_TRUE(got.complete);
  EXPECT_EQ(most, 1u);
  EXPECT_EQ(answered, named.size());
  ASSERT_EQ(got.objects.size(), named.size());
  for (const auto& object : got.objects) {
    EXPECT_EQ(object.count.wanted, 3u);
    EXPECT_EQ(object.count.held, 2u);
    EXPECT_EQ(object.count.absent, std::vector<dannan::identity::NodeId>{nodes.id(2)});
    EXPECT_TRUE(object.count.owed);
  }
}

TEST_F(CopyCensusTest, PastMaxObjectsTheCensusSaysItIsNotComplete) {
  const auto repo = RepoId::random();
  ASSERT_GE(push(repo).size(), 1u);
  CensusLimits limits;
  limits.max_objects = 1;
  const auto got = count(census_on(0, dagda_counter(0), limits), repo);
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  EXPECT_FALSE(got->complete);
  EXPECT_TRUE(got->objects.empty());
  ASSERT_EQ(got->uncounted.size(), 1u);
  EXPECT_EQ(got->uncounted.front().kind, StoredKind::pack_index);
  // The next page starts in the pack, after its index.
  ASSERT_TRUE(got->next);
  EXPECT_EQ(got->next->stage, CensusCursor::Stage::pack);
  EXPECT_EQ(got->next->source, dagda::store::to_string(index));
  EXPECT_EQ(got->next->offset, 1u);
}

TEST_F(CopyCensusTest, ADeadlineAlreadyPassedFailsOnTheCallersExecutorNeverInline) {
  const auto repo = RepoId::random();
  ASSERT_GE(push(repo).size(), 1u);
  const auto census = census_on(0, dagda_counter(0));
  // The caller's own executor, apart from the world's, which runs the store.
  boost::asio::io_context caller;
  auto result = std::make_shared<std::optional<Census>>();
  auto on_callers = std::make_shared<bool>(false);
  census->count(repo, std::nullopt, std::chrono::milliseconds(0), caller.get_executor(), [result, on_callers, &caller](Census got) {
    *on_callers = caller.get_executor().running_in_this_thread();
    *result = std::move(got);
  });
  EXPECT_FALSE(result->has_value()) << "answered inline";
  ASSERT_TRUE(dagda::test::run_paced(world, [&] {
    caller.restart();
    caller.poll();
    return result->has_value();
  }));
  EXPECT_TRUE(*on_callers) << "answered off the caller's executor";
  EXPECT_FALSE((*result)->finished);
  EXPECT_FALSE((*result)->why.empty());
}

TEST_F(CopyCensusTest, CountsAnsweredAfterTheDeadlineEndedTheCensusChangeNothing) {
  // Node 0's pack store on a clock the test moves, with pieces small enough
  // that some counts are still to ask when others are being asked.
  dannan::test::SteppedTime stepped;
  PackStoreOptions options;
  options.piece_bytes = 100;
  packs.at(0) = std::make_shared<PackStore>(
      *data_stores.at(0), *control_stores.at(0), nodes.node(0).memory(), stepped, blocking.get_executor(),
      [this] { return nodes.node(0).context().nodes().active().size(); }, options);
  const auto repo = RepoId::random();
  const auto named = push(repo);
  CensusLimits limits;
  limits.in_flight = 3;
  ASSERT_GT(named.size(), limits.in_flight) << "too few pieces to leave one unasked";

  std::vector<Asked> pending;
  std::vector<Census> told;
  {
    const auto census = census_on(
        0,
        [&pending](const dagda::store::ObjectId& id, std::chrono::milliseconds, boost::asio::any_io_executor executor, std::function<void(CopyCount)> done) {
          pending.push_back({id, std::move(executor), std::move(done)});
        },
        limits);
    census->count(repo, std::nullopt, deadline, world.io.get_executor(), [&told](Census got) { told.push_back(std::move(got)); });
  }
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return pending.size() == limits.in_flight || !told.empty(); }));
  ASSERT_TRUE(told.empty()) << told.front().why;

  stepped.advance(deadline + std::chrono::milliseconds(1));
  size_t answered = 0;
  for (auto& asked : std::exchange(pending, {})) {
    CopyCount count;
    count.id = asked.id;
    count.wanted = 3;
    count.held = 3;
    boost::asio::post(asked.executor, [done = std::move(asked.done), count, &answered] {
      done(count);
      ++answered;
    });
  }
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return answered == limits.in_flight && !told.empty(); }));
  EXPECT_TRUE(pending.empty()) << "a count was asked after the deadline";
  ASSERT_EQ(told.size(), 1u);
  // A page ends at its deadline and moves on (LDC, 2027-01-01): the counts
  // asked and not answered are done and unknown, none recorded late, and
  // the next page starts at the first count never asked.
  EXPECT_TRUE(told.front().finished) << told.front().why;
  EXPECT_FALSE(told.front().complete);
  EXPECT_NE(told.front().why.find("deadline"), std::string::npos) << told.front().why;
  EXPECT_TRUE(told.front().objects.empty()) << "a count answered after the deadline was recorded";
  EXPECT_EQ(told.front().unknown.size(), limits.in_flight);
  for (const auto& object : told.front().unknown) {
    EXPECT_EQ(named.count(object.id), 1u) << dagda::store::to_string(object.id);
    EXPECT_EQ(object.kind, StoredKind::pack_piece);
  }
  ASSERT_TRUE(told.front().next);
  EXPECT_EQ(told.front().next->stage, CensusCursor::Stage::pack);
  EXPECT_EQ(told.front().next->offset, 1 + limits.in_flight);
  packs.at(0).reset();
}

TEST_F(CopyCensusTest, TheLastCountAnsweredAfterTheDeadlineLeavesTheCensusIncomplete) {
  dannan::test::SteppedTime stepped;
  const auto repo = RepoId::random();
  const auto named = push_stepped(stepped, repo);
  ASSERT_GE(named.size(), 2u);
  CensusLimits limits;
  limits.in_flight = named.size();
  std::vector<Asked> pending;
  std::vector<Census> told;
  census_on(0, held_in(pending), limits)->count(repo, std::nullopt, deadline, world.io.get_executor(), [&told](Census got) { told.push_back(std::move(got)); });
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return pending.size() == named.size() || !told.empty(); }));
  ASSERT_TRUE(told.empty()) << told.front().why;

  // Every count but the last is answered within the deadline.
  auto last = std::move(pending.back());
  pending.pop_back();
  const auto late = last.id;
  size_t answered = 0;
  for (auto& asked : std::exchange(pending, {})) answer(std::move(asked), answered);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return answered == named.size() - 1 || !told.empty(); }));
  ASSERT_TRUE(told.empty()) << told.front().why;

  stepped.advance(deadline + std::chrono::milliseconds(1));
  answer(std::move(last), answered);
  run_ready();
  ASSERT_EQ(answered, named.size());
  ASSERT_FALSE(told.empty()) << "the deadline passed and the census was never told";
  ASSERT_EQ(told.size(), 1u);
  EXPECT_TRUE(told.front().finished) << told.front().why;
  EXPECT_FALSE(told.front().complete);
  EXPECT_NE(told.front().why.find("deadline"), std::string::npos) << told.front().why;
  ASSERT_EQ(told.front().unknown.size(), 1u);
  EXPECT_EQ(told.front().unknown.front().id, late);
  ASSERT_EQ(told.front().objects.size(), named.size() - 1);
  for (const auto& object : told.front().objects) {
    EXPECT_NE(object.id, late);
    EXPECT_EQ(object.count.held, 3u) << dagda::store::to_string(object.id);
  }
  // Nothing of the pack is left for a page after it.
  if (told.front().next) {
    for (const auto& [id, times] : times_listed(pages(census_on(0, all_held()), repo, told.front().next)))
      EXPECT_EQ(named.count(id), 0u) << dagda::store::to_string(id) << " listed again";
  }
  packs.at(0).reset();
}

TEST_F(CopyCensusTest, ACensusNoCountEverAnswersIsToldAtItsDeadline) {
  dannan::test::SteppedTime stepped;
  const auto repo = RepoId::random();
  const auto named = push_stepped(stepped, repo);
  ASSERT_GE(named.size(), 1u);
  std::vector<Asked> pending;
  std::vector<Census> told;
  census_on(0, held_in(pending), {})->count(repo, std::nullopt, deadline, world.io.get_executor(), [&told](Census got) { told.push_back(std::move(got)); });
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !pending.empty() || !told.empty(); }));
  ASSERT_TRUE(told.empty()) << told.front().why;

  // Short of the deadline, nothing ends it.
  stepped.advance(deadline - std::chrono::milliseconds(1));
  run_ready();
  EXPECT_TRUE(told.empty()) << "the census ended before its deadline";
  stepped.advance(std::chrono::milliseconds(2));
  run_ready();
  ASSERT_FALSE(told.empty()) << "the deadline passed and the census was never told";
  ASSERT_EQ(told.size(), 1u);
  EXPECT_TRUE(told.front().finished) << told.front().why;
  EXPECT_FALSE(told.front().complete);
  EXPECT_NE(told.front().why.find("deadline"), std::string::npos) << told.front().why;
  EXPECT_TRUE(told.front().objects.empty());
  EXPECT_EQ(told.front().unknown.size(), pending.size());
  // Answered now, the counts change nothing.
  size_t answered = 0;
  const auto asked = pending.size();
  for (auto& each : std::exchange(pending, {})) answer(std::move(each), answered);
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return answered == asked; }));
  EXPECT_EQ(told.size(), 1u);
  EXPECT_TRUE(pending.empty()) << "a count was asked after the deadline";
  packs.at(0).reset();
}

TEST_F(CopyCensusTest, ACensusThatEndedIsToldOnceAndItsDeadlinePassingChangesNothing) {
  dannan::test::SteppedTime stepped;
  const auto repo = RepoId::random();
  const auto named = push_stepped(stepped, repo);
  std::vector<Census> told;
  const auto watching = stepped.watchers();
  census_on(0, all_held())->count(repo, std::nullopt, deadline, world.io.get_executor(), [&told](Census got) { told.push_back(std::move(got)); });
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !told.empty(); }));
  ASSERT_TRUE(told.front().finished && told.front().complete) << told.front().why;
  const auto held_of = [](const Census& got) {
    std::vector<size_t> out;
    for (const auto& object : got.objects) out.push_back(object.count.held);
    return out;
  };
  const auto as_told = held_of(told.front());
  EXPECT_EQ(stepped.watchers(), watching) << "the census's deadline wait outlived the census";
  ASSERT_EQ(as_told.size(), named.size());

  stepped.advance(deadline + std::chrono::milliseconds(1));
  run_ready();
  ASSERT_EQ(told.size(), 1u);
  EXPECT_TRUE(told.front().finished);
  EXPECT_TRUE(told.front().complete);
  EXPECT_EQ(held_of(told.front()), as_told);
  packs.at(0).reset();
}

TEST_F(CopyCensusTest, OneCensusEndedByItsDeadlineLeavesAnotherOfTheSameRepositoryToFinish) {
  dannan::test::SteppedTime stepped;
  PackStoreOptions options;
  options.piece_bytes = 100;
  packs.at(0) = std::make_shared<PackStore>(
      *data_stores.at(0), *control_stores.at(0), nodes.node(0).memory(), stepped, blocking.get_executor(),
      [this] { return nodes.node(0).context().nodes().active().size(); }, options);
  const auto repo = RepoId::random();
  const auto named = push(repo);
  CensusLimits limits;
  limits.in_flight = 3;
  ASSERT_GT(named.size(), limits.in_flight) << "too few pieces to leave one unasked";

  std::vector<Asked> pending;
  std::vector<Census> first, second;
  {
    const auto census = census_on(
        0,
        [&pending](const dagda::store::ObjectId& id, std::chrono::milliseconds, boost::asio::any_io_executor executor, std::function<void(CopyCount)> done) {
          pending.push_back({id, std::move(executor), std::move(done)});
        },
        limits);
    census->count(repo, std::nullopt, deadline, world.io.get_executor(), [&first](Census got) { first.push_back(std::move(got)); });
    census->count(repo, std::nullopt, 3 * deadline, world.io.get_executor(), [&second](Census got) { second.push_back(std::move(got)); });
  }
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return pending.size() == 2 * limits.in_flight || !first.empty() || !second.empty(); }));
  ASSERT_TRUE(first.empty() && second.empty());

  stepped.advance(deadline + std::chrono::milliseconds(1));
  size_t asked_of_both = 0, answered = 0;
  while (second.empty()) {
    ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !pending.empty() || !second.empty(); })) << "the second census stalled";
    for (auto& asked : std::exchange(pending, {})) {
      ++asked_of_both;
      CopyCount count;
      count.id = asked.id;
      count.wanted = 3;
      count.held = 2;
      boost::asio::post(asked.executor, [done = std::move(asked.done), count, &answered] {
        done(count);
        ++answered;
      });
    }
  }
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return answered == asked_of_both && !first.empty(); }));
  ASSERT_EQ(first.size(), 1u);
  EXPECT_TRUE(first.front().finished) << first.front().why;
  EXPECT_FALSE(first.front().complete);
  EXPECT_TRUE(first.front().objects.empty());
  EXPECT_EQ(first.front().unknown.size(), limits.in_flight);
  ASSERT_EQ(second.size(), 1u);
  EXPECT_TRUE(second.front().finished) << second.front().why;
  EXPECT_TRUE(second.front().complete);
  ASSERT_EQ(second.front().objects.size(), named.size());
  for (const auto& object : second.front().objects) {
    EXPECT_EQ(object.count.id, object.id);
    EXPECT_EQ(object.count.held, 2u);
  }
  packs.at(0).reset();
}

TEST_F(CopyCensusTest, AnLfsObjectsPiecesAreListedWithTheirCopyCounts) {
  const auto repo = RepoId::random();
  const auto named = push(repo);
  ASSERT_GE(named.size(), 1u);
  const auto lfs = store_lfs(0, repo, 1);
  ASSERT_TRUE(lfs);
  ASSERT_EQ(lfs->bytes.pieces.size(), 3u);
  ASSERT_TRUE(commit(0, {*lfs}).done());
  converge(0, repo);
  const auto got = count(census_on(0, dagda_counter(0)), repo);
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  EXPECT_TRUE(got->complete);
  EXPECT_EQ(listed_of(*got, StoredKind::pack_piece), named);
  EXPECT_EQ(listed_of(*got, StoredKind::lfs_piece), pieces_of(lfs->bytes));
  // Dagda's own count: a copy wanted, one held at least, each holder named.
  for (const auto& object : got->objects) {
    EXPECT_EQ(object.count.id, object.id);
    EXPECT_GT(object.count.wanted, 0u);
    EXPECT_GE(object.count.held, 1u);
    EXPECT_EQ(object.count.holders.size(), object.count.held);
  }
  EXPECT_EQ(kind_name(StoredKind::lfs_piece), "lfs_piece");
}

// A manifest's entry names its name list's pieces; its data pieces are
// read through them, and listed as the object's too. One census lists at
// most max_objects; the case sets it to hold the manifest's pieces, since
// a census that pages through a larger repository is its own case.
TEST_F(CopyCensusTest, AManifestsNameListAndDataPiecesAreListed) {
  const auto repo = RepoId::random();
  ASSERT_TRUE(commit(0, {CreateRepo{repo, {sha1, "refs/heads/main"}}}).done());
  const auto lfs = store_lfs(0, repo, 6, lfs_pieces_max + 2);
  ASSERT_TRUE(lfs);
  ASSERT_TRUE(lfs->bytes.manifest);
  ASSERT_EQ(lfs->data.size(), lfs_pieces_max + 2);
  ASSERT_TRUE(commit(0, {*lfs}).done());
  converge(0, repo);
  CensusLimits limits;
  limits.max_objects = 2 * (lfs_pieces_max + 2);
  const auto got = count(census_on(0, all_held(), limits), repo);
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  EXPECT_TRUE(got->complete);
  EXPECT_EQ(listed_of(*got, StoredKind::lfs_piece), pieces_of(*lfs));
}

TEST_F(CopyCensusTest, AnLfsObjectStoredApartOnTwoNodesListsEveryCandidatesPieces) {
  const auto repo = RepoId::random();
  ASSERT_TRUE(commit(0, {CreateRepo{repo, {sha1, "refs/heads/main"}}}).done());
  converge(1, repo);
  auto first = store_lfs(0, repo, 2);
  auto second = store_lfs(1, repo, 3);
  ASSERT_TRUE(first && second);
  // One object, as two nodes each named it before hearing of the other: on
  // two sides of a split, so neither write supersedes the other.
  second->oid = first->oid;
  nodes.network().partition({{0}, {1, 2}});
  ASSERT_TRUE(commit(0, {*first}).done());
  ASSERT_TRUE(commit(1, {*second}).done());
  nodes.network().heal();
  size_t candidates = 0;
  for (int attempt = 0; attempt < 200 && candidates < 2; ++attempt) {
    converge(0, repo);
    const auto held =
        call<Found<LfsSlot>>(world, [&](auto executor, auto done) { repositories.at(0)->lfs(repo, first->oid, std::nullopt, deadline, executor, done); });
    candidates = held && held->finished && held->value ? held->value->candidates.size() : 0;
    if (candidates < 2) dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
  }
  ASSERT_EQ(candidates, 2u) << "node 0 never held both writes";
  auto want = pieces_of(first->bytes);
  want.merge(pieces_of(second->bytes));
  ASSERT_EQ(want.size(), 6u);
  const auto got = count(census_on(0, dagda_counter(0)), repo);
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  EXPECT_TRUE(got->complete);
  EXPECT_EQ(listed_of(*got, StoredKind::lfs_piece), want);
}

TEST_F(CopyCensusTest, PiecesTwoLfsObjectsNameAreListedOnce) {
  const auto repo = RepoId::random();
  ASSERT_TRUE(commit(0, {CreateRepo{repo, {sha1, "refs/heads/main"}}}).done());
  const auto lfs = store_lfs(0, repo, 4);
  ASSERT_TRUE(lfs);
  auto twin = *lfs;
  twin.oid[0] ^= 0xff;
  ASSERT_TRUE(commit(0, {*lfs, twin}).done());
  converge(0, repo);
  const auto got = count(census_on(0, dagda_counter(0)), repo);
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  EXPECT_TRUE(got->complete);
  EXPECT_EQ(listed_of(*got, StoredKind::lfs_piece), pieces_of(lfs->bytes));
  EXPECT_EQ(got->objects.size(), 3u);
}

TEST_F(CopyCensusTest, EveryPageOfLfsObjectsIsListed) {
  const auto repo = RepoId::random();
  ASSERT_TRUE(commit(0, {CreateRepo{repo, {sha1, "refs/heads/main"}}}).done());
  std::set<dagda::store::ObjectId> want;
  for (uint8_t seed = 10; seed < 13; ++seed) {
    const auto lfs = store_lfs(0, repo, seed);
    ASSERT_TRUE(lfs);
    ASSERT_TRUE(commit(0, {*lfs}).done());
    want.merge(pieces_of(lfs->bytes));
  }
  ASSERT_EQ(want.size(), 9u);
  converge(0, repo);
  CensusLimits limits;
  limits.page = 1;
  const auto got = count(census_on(0, dagda_counter(0), limits), repo);
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  EXPECT_TRUE(got->complete);
  EXPECT_EQ(listed_of(*got, StoredKind::lfs_piece), want);
}

TEST_F(CopyCensusTest, LfsPiecesCountTowardMaxObjects) {
  const auto repo = RepoId::random();
  const auto named = push(repo);
  ASSERT_GE(named.size(), 1u);
  const auto lfs = store_lfs(0, repo, 5);
  ASSERT_TRUE(lfs);
  ASSERT_TRUE(commit(0, {*lfs}).done());
  converge(0, repo);
  // The pack's index, its pieces and the LFS object's three.
  const size_t every = 1 + named.size() + 3;
  CensusLimits limits;
  limits.max_objects = every;
  const auto whole = count(census_on(0, dagda_counter(0), limits), repo);
  ASSERT_TRUE(whole && whole->finished) << (whole ? whole->why : "never answered");
  EXPECT_TRUE(whole->complete);
  EXPECT_EQ(whole->objects.size() + whole->uncounted.size(), every);
  limits.max_objects = every - 1;
  const auto short_by_one = count(census_on(0, dagda_counter(0), limits), repo);
  ASSERT_TRUE(short_by_one && short_by_one->finished) << (short_by_one ? short_by_one->why : "never answered");
  EXPECT_FALSE(short_by_one->complete);
}

// Pages (Tom, 2027-01-01; LDC's conditions that day). One LFS object of
// more data pieces than a page holds: its name list's pieces and its data
// pieces are listed over pages of at most max_objects each, at the default
// limits, each page naming the head it read, none missed and none twice.
TEST_F(CopyCensusTest, AnLfsObjectLargerThanAPageIsListedWholeOverItsPages) {
  const auto repo = RepoId::random();
  ASSERT_TRUE(commit(0, {CreateRepo{repo, {sha1, "refs/heads/main"}}}).done());
  const auto lfs = store_lfs(0, repo, 6, lfs_pieces_max + 2);
  ASSERT_TRUE(lfs && lfs->bytes.manifest);
  ASSERT_TRUE(commit(0, {*lfs}).done());
  converge(0, repo);
  const CensusLimits limits;
  const auto got = pages(census_on(0, all_held()), repo);
  ASSERT_GE(got.size(), 3u);
  for (size_t at = 0; at < got.size(); ++at) {
    const auto& page = got[at];
    EXPECT_LE(page.objects.size() + page.uncounted.size(), limits.max_objects) << "page " << at;
    EXPECT_NE(page.at, dagda::heads::HeadIdentity{}) << "page " << at << " names no head";
    EXPECT_TRUE(page.unknown.empty()) << "page " << at;
    EXPECT_EQ(page.complete, at + 1 == got.size()) << "page " << at;
    if (page.next) {
      EXPECT_EQ(page.next->stage, CensusCursor::Stage::lfs) << "page " << at;
      EXPECT_EQ(page.next->source, dannan::encoding::hex(lfs->oid)) << "page " << at;
      EXPECT_EQ(page.next->identity, identity_of(lfs->bytes)) << "page " << at;
      EXPECT_GT(page.next->offset, 0u) << "page " << at;
    }
  }
  std::set<dagda::store::ObjectId> listed;
  for (const auto& [id, times] : times_listed(got)) {
    EXPECT_EQ(times, 1u) << dagda::store::to_string(id);
    listed.insert(id);
  }
  EXPECT_EQ(listed, pieces_of(*lfs));
}

TEST_F(CopyCensusTest, APageThatEndsInsideAPackIsResumedThereAndListsEachObjectOnce) {
  dannan::test::SteppedTime stepped;
  const auto repo = RepoId::random();
  const auto named = push_stepped(stepped, repo);
  ASSERT_GE(named.size(), 5u);
  CensusLimits limits;
  limits.max_objects = 3;
  const auto got = pages(census_on(0, all_held(), limits), repo);
  ASSERT_FALSE(got.empty());
  bool inside = false;
  for (const auto& page : got) {
    EXPECT_LE(page.objects.size() + page.uncounted.size(), limits.max_objects);
    if (page.next && page.next->stage == CensusCursor::Stage::pack && page.next->offset > 0) {
      inside = true;
      EXPECT_EQ(page.next->source, dagda::store::to_string(index));
    }
  }
  EXPECT_TRUE(inside) << "no page ended inside the pack";
  const auto times = times_listed(got);
  size_t listings = 0;
  for (const auto& [id, n] : times) {
    EXPECT_EQ(n, 1u) << dagda::store::to_string(id);
    listings += n;
  }
  EXPECT_EQ(listings, named.size() + 1) << "the pack's index and each of its pieces, once";
  EXPECT_EQ(times.count(index), 1u);
  EXPECT_TRUE(got.back().complete);
  packs.at(0).reset();
}

// A cursor inside an LFS object names the candidate its offset counts in:
// the object superseded by another write of the same oid between pages is
// listed from the new candidate's start, so none of its pieces is skipped.
TEST_F(CopyCensusTest, AnLfsObjectSupersededBetweenPagesIsListedAgainFromItsStart) {
  const auto repo = RepoId::random();
  ASSERT_TRUE(commit(0, {CreateRepo{repo, {sha1, "refs/heads/main"}}}).done());
  const auto first = store_lfs(0, repo, 20);
  ASSERT_TRUE(first);
  ASSERT_TRUE(commit(0, {*first}).done());
  converge(0, repo);
  CensusLimits limits;
  limits.max_objects = 2;
  const auto census = census_on(0, all_held(), limits);
  const auto page = count(census, repo);
  ASSERT_TRUE(page && page->finished) << (page ? page->why : "never answered");
  ASSERT_TRUE(page->next);
  EXPECT_EQ(page->next->stage, CensusCursor::Stage::lfs);
  EXPECT_EQ(page->next->source, dannan::encoding::hex(first->oid));
  EXPECT_EQ(page->next->identity, identity_of(first->bytes));
  EXPECT_EQ(page->next->offset, 2u);

  auto second = store_lfs(0, repo, 21);
  ASSERT_TRUE(second);
  second->oid = first->oid;
  ASSERT_TRUE(commit(0, {*second}).done());
  converge(0, repo);
  const auto rest = pages(census, repo, page->next);
  ASSERT_FALSE(rest.empty());
  EXPECT_NE(rest.front().at, page->at) << "the record did not change";
  std::set<dagda::store::ObjectId> listed;
  for (const auto& [id, times] : times_listed(rest)) listed.insert(id);
  EXPECT_EQ(listed, pieces_of(second->bytes));
  EXPECT_TRUE(rest.back().complete);
}

TEST_F(CopyCensusTest, ACountNotAnsweredByItsPagesDeadlineIsUnknownAndTheNextPageGoesOn) {
  dannan::test::SteppedTime stepped;
  const auto repo = RepoId::random();
  const auto named = push_stepped(stepped, repo);
  ASSERT_GE(named.size(), 3u);
  CensusLimits limits;
  limits.in_flight = 1;
  std::vector<Asked> pending;
  std::vector<Census> told;
  census_on(0, held_in(pending), limits)->count(repo, std::nullopt, deadline, world.io.get_executor(), [&told](Census got) { told.push_back(std::move(got)); });
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return pending.size() == 1 || !told.empty(); }));
  ASSERT_TRUE(told.empty()) << told.front().why;
  const auto answered_id = pending.front().id;
  size_t answered = 0;
  answer(std::move(pending.front()), answered);
  pending.clear();
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return (answered == 1 && pending.size() == 1) || !told.empty(); }));
  ASSERT_TRUE(told.empty()) << told.front().why;
  // The second count is never answered.
  const auto silent = pending.front().id;
  stepped.advance(deadline + std::chrono::milliseconds(1));
  run_ready();
  ASSERT_EQ(told.size(), 1u);
  const auto& page = told.front();
  EXPECT_TRUE(page.finished) << page.why;
  EXPECT_FALSE(page.complete);
  ASSERT_EQ(page.objects.size(), 1u);
  EXPECT_EQ(page.objects.front().id, answered_id);
  EXPECT_EQ(page.objects.front().count.held, 3u);
  ASSERT_EQ(page.unknown.size(), 1u);
  EXPECT_EQ(page.unknown.front().id, silent);
  ASSERT_TRUE(page.next) << "the page did not move on";

  const auto rest = pages(census_on(0, all_held()), repo, page.next);
  std::set<dagda::store::ObjectId> listed{answered_id, silent};
  for (const auto& [id, times] : times_listed(rest)) {
    EXPECT_NE(id, index) << "the index listed again";
    EXPECT_TRUE(listed.insert(id).second) << dagda::store::to_string(id) << " listed again";
  }
  EXPECT_EQ(listed, named);
  packs.at(0).reset();
}

TEST_F(CopyCensusTest, APageItsDeadlineEndsBeforeAnythingIsDoneNamesWhereItWas) {
  const auto repo = RepoId::random();
  ASSERT_GE(push(repo).size(), 1u);
  CensusLimits limits;
  limits.max_objects = 1;
  const auto census = census_on(0, dagda_counter(0), limits);
  const auto page = count(census, repo);
  ASSERT_TRUE(page && page->finished) << (page ? page->why : "never answered");
  ASSERT_TRUE(page->next);
  ASSERT_EQ(page->next->stage, CensusCursor::Stage::pack);
  const auto stopped = count(census, repo, std::chrono::milliseconds(0), page->next);
  ASSERT_TRUE(stopped);
  EXPECT_FALSE(stopped->finished);
  EXPECT_FALSE(stopped->refused);
  EXPECT_FALSE(stopped->next) << "a page that did nothing gave a next";
  EXPECT_NE(stopped->why.find(dagda::store::to_string(index)), std::string::npos) << stopped->why;
}

TEST_F(CopyCensusTest, ACursorPastItsSourcesEndIsRefused) {
  const auto repo = RepoId::random();
  const auto named = push(repo);
  ASSERT_GE(named.size(), 1u);
  CensusLimits limits;
  limits.max_objects = 1;
  const auto census = census_on(0, dagda_counter(0), limits);
  const auto page = count(census, repo);
  ASSERT_TRUE(page && page->finished) << (page ? page->why : "never answered");
  ASSERT_TRUE(page->next);
  auto past = *page->next;
  past.offset = 1 + named.size() + 1;
  const auto refused = count(census, repo, deadline, past);
  ASSERT_TRUE(refused);
  EXPECT_TRUE(refused->refused);
  EXPECT_FALSE(refused->finished);
  EXPECT_FALSE(refused->next);
  EXPECT_NE(refused->why.find(dagda::store::to_string(index)), std::string::npos) << refused->why;
}

TEST(CensusCursorTest, IsReadInItsOneCanonicalFormOnly) {
  const std::string a(64, 'a'), b = std::string(63, '0') + "1", upper(64, 'A'), zero(64, '0');
  dagda::store::ObjectId ida{}, idb{};
  ida.bytes.fill(0xaa);
  idb.bytes.back() = 1;
  using Stage = CensusCursor::Stage;
  const std::vector<std::pair<CensusCursor, std::string>> canonical = {
      {{Stage::multi_pack_index, "", {}, 0}, "1.m...0"},
      {{Stage::multi_pack_index, "", ida, 0}, "1.m.." + a + ".0"},
      {{Stage::reach_index, "", idb, 0}, "1.r.." + b + ".0"},
      {{Stage::pack, "", {}, 0}, "1.p...0"},
      {{Stage::pack, a, {}, 7}, "1.p." + a + "..7"},
      {{Stage::pack, b, {}, 18446744073709551615ull}, "1.p." + b + "..18446744073709551615"},
      {{Stage::lfs, "", {}, 0}, "1.l...0"},
      {{Stage::lfs, a, {}, 0}, "1.l." + a + "..0"},
      {{Stage::lfs, a, idb, 12}, "1.l." + a + "." + b + ".12"},
  };
  for (const auto& [cursor, text] : canonical) {
    EXPECT_EQ(to_string(cursor), text);
    EXPECT_LE(text.size(), census_cursor_max);
    const auto back = parse_census_cursor(text);
    ASSERT_TRUE(back) << text;
    EXPECT_EQ(*back, cursor) << text;
  }
  const std::vector<std::string> refused = {
      "",
      "1",
      "1.p..",
      "1.p." + a + "..",
      "2.p." + a + "..7",
      "0.p." + a + "..7",
      "1.x...0",
      "1.P." + a + "..7",
      "1.p." + upper + "..7",
      "1.p." + a + "..07",
      "1.p." + a + "..+7",
      "1.p." + a + "..-1",
      "1.p." + a + ".. 7",
      "1.p." + a + "..18446744073709551616",
      "1.p." + a.substr(1) + "..7",
      "1.p." + a + "a..7",
      "1.p." + a + "." + b + ".7",
      "1.p...3",
      "1.m." + a + "." + b + ".0",
      "1.m.." + b + ".3",
      "1.m...3",
      "1.m.." + zero + ".0",
      "1.l...3",
      "1.l.." + b + ".0",
      "1.l." + a + "..3",
      "1.l." + a + "." + zero + ".3",
      "1.p." + a + "..7.",
      " 1.p...0",
      "1.p...0\n",
      std::string("1.p...0\0", 8),
      std::string(census_cursor_max + 1, '1'),
  };
  for (const auto& text : refused) EXPECT_FALSE(parse_census_cursor(text)) << "took " << text;
}

TEST(CensusCursorTest, TwoLfsCandidatesDifferInIdentityWheneverTheirValuesDiffer) {
  LfsValue value;
  value.length = 10;
  value.piece_bytes = 4;
  value.pieces.resize(3);
  for (size_t k = 0; k < value.pieces.size(); ++k) value.pieces[k].fill(static_cast<uint8_t>(k + 1));
  const auto identity = identity_of(value);
  EXPECT_NE(identity, dagda::store::ObjectId{});
  EXPECT_EQ(identity_of(value), identity);
  std::vector<LfsValue> others(6, value);
  others[0].length = 11;
  others[1].piece_bytes = 5;
  others[2].manifest = true;
  std::swap(others[3].pieces[0], others[3].pieces[1]);
  others[4].pieces[2][31] ^= 1;
  others[5].pieces.pop_back();
  for (size_t k = 0; k < others.size(); ++k) EXPECT_NE(identity_of(others[k]), identity) << "variant " << k;
}

TEST_F(CopyCensusTest, NoCountIsAskedWithLessThanItsAskTimeLeftSoNoneIsUnknownForWhereItFell) {
  dannan::test::SteppedTime stepped;
  const auto repo = RepoId::random();
  const auto named = push_stepped(stepped, repo);
  ASSERT_GE(named.size(), 5u);
  CensusLimits limits;
  limits.in_flight = 1;
  limits.ask = std::chrono::milliseconds(100);
  const std::chrono::milliseconds page(250), answers_in(40);
  struct Held {
    Asked asked;
    std::chrono::milliseconds wait;
  };
  std::vector<Held> pending;
  std::vector<Census> told;
  census_on(
      0,
      [&pending](const dagda::store::ObjectId& id, std::chrono::milliseconds wait, boost::asio::any_io_executor executor, std::function<void(CopyCount)> done) {
        pending.push_back({{id, std::move(executor), std::move(done)}, wait});
      },
      limits)
      ->count(repo, std::nullopt, page, world.io.get_executor(), [&told](Census got) { told.push_back(std::move(got)); });
  // Each count is answered 40 ms after it is asked: asked at 0, 40, 80 and
  // 120 ms, each with 100 ms left at least; at 160 ms only 90 ms are left.
  // A pack's index is itself an object whose copies are counted, and a
  // pack cursor's offset counts the index and then its pieces: the four
  // answered are the index and three pieces, so the next page is at offset 4.
  size_t answered = 0;
  for (int round = 0; round < 10 && told.empty(); ++round) {
    ASSERT_TRUE(dagda::test::run_paced(world, [&] { return !pending.empty() || !told.empty(); }));
    if (!told.empty()) break;
    ASSERT_EQ(pending.size(), 1u);
    auto held = std::move(pending.front());
    pending.clear();
    EXPECT_EQ(held.wait, limits.ask) << "ask " << round;
    stepped.advance(answers_in);
    answer(std::move(held.asked), answered);
    run_ready();
  }
  ASSERT_EQ(told.size(), 1u) << "the page was never told";
  EXPECT_TRUE(pending.empty()) << "a count asked with less than its ask time left";
  const auto& got = told.front();
  EXPECT_TRUE(got.finished) << got.why;
  EXPECT_TRUE(got.unknown.empty()) << "a count unknown only for where it fell in the page";
  EXPECT_EQ(got.objects.size(), 4u);
  EXPECT_EQ(answered, 4u);
  ASSERT_TRUE(got.next);
  EXPECT_EQ(got.next->stage, CensusCursor::Stage::pack);
  // A pack cursor counts its index at 0 and its pieces after it; the index is
  // uncounted and never asked, so four pieces answered leave the fifth, 5.
  EXPECT_EQ(got.next->offset, 5u);
  packs.at(0).reset();
}

TEST_F(CopyCensusTest, APageDeadlineShorterThanTheAskTimeIsEachCountsTime) {
  dannan::test::SteppedTime stepped;
  const auto repo = RepoId::random();
  ASSERT_GE(push_stepped(stepped, repo).size(), 1u);
  CensusLimits limits;
  limits.ask = std::chrono::milliseconds(1000);
  std::vector<std::chrono::milliseconds> waits;
  const auto got = count(census_on(
                             0,
                             [&waits](const dagda::store::ObjectId& id, std::chrono::milliseconds wait, boost::asio::any_io_executor executor,
                                      std::function<void(CopyCount)> done) {
                               waits.push_back(wait);
                               all_held()(id, wait, std::move(executor), std::move(done));
                             },
                             limits),
                         repo, std::chrono::milliseconds(300));
  ASSERT_TRUE(got && got->finished) << (got ? got->why : "never answered");
  ASSERT_FALSE(waits.empty());
  for (const auto& wait : waits) EXPECT_EQ(wait, std::chrono::milliseconds(300));
}

TEST_F(CopyCensusTest, ACensusNeedsItsCollaboratorsAndLimitsOfAtLeastOne) {
  const auto counter = dagda_counter(0);
  EXPECT_THROW(CopyCensus(nullptr, packs.at(0), counter), std::invalid_argument);
  EXPECT_THROW(CopyCensus(repositories.at(0), nullptr, counter), std::invalid_argument);
  EXPECT_THROW(CopyCensus(repositories.at(0), packs.at(0), CopyCounter{}), std::invalid_argument);
  for (int zero = 0; zero < 3; ++zero) {
    CensusLimits limits;
    (zero == 0 ? limits.max_objects : zero == 1 ? limits.in_flight : limits.page) = 0;
    EXPECT_THROW(CopyCensus(repositories.at(0), packs.at(0), counter, limits), std::invalid_argument);
  }
  CensusLimits no_ask;
  no_ask.ask = std::chrono::milliseconds(0);
  EXPECT_THROW(CopyCensus(repositories.at(0), packs.at(0), counter, no_ask), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::repo
