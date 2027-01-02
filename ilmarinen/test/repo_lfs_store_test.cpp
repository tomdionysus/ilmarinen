//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A Git LFS object stored in Dagda (design, sections 4.7 and 6.5) on three
// simulated nodes. An upload fed to one node in pieces is spooled while its
// SHA-256 is computed, its bytes written as pieces, and named by an
// AddLfsObject commit; another node then finds it and reads the same bytes.
// An upload whose hash or length differs from what the client named is
// refused and nothing is written; bytes past the length are refused at the
// feed. An object of length zero has no pieces. An upload to a repository
// that does not exist fails. The spool is left empty every time. The
// upload's deadline is measured by the pack store's time, never the
// machine's clock: once that time passes it, the upload ends as late.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/execution.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "dagda/test/fixtures/sim_nodes.h"
#include "dannan/identity/crypto.h"
#include "ilmarinen/repo/lfs_store.h"
#include "ilmarinen/repo/step_budget.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"

namespace ilmarinen::repo {
namespace {

using testing::call;

const auto sha1 = git::ObjectFormat::sha1;

RepoId a_repo() {
  RepoId repo;
  repo.bytes.fill(1);
  return repo;
}

std::vector<uint8_t> content_of(size_t length) {
  std::vector<uint8_t> out(length);
  for (size_t i = 0; i < length; ++i) out[i] = static_cast<uint8_t>((i * 131 + 7) & 0xff);
  return out;
}

LfsOid oid_of(const std::vector<uint8_t>& bytes) { return dannan::identity::sha256(bytes).bytes; }

class LfsStoreTest : public testing::SimRepositories {
 protected:
  void SetUp() override {
    ASSERT_TRUE(commit(0, {CreateRepo{a_repo(), {sha1, "refs/heads/main"}}}).done());
    for (size_t i = 1; i < nodes.size(); ++i) converge(i, a_repo());
  }

  std::shared_ptr<LfsUpload> started(size_t i, const RepoId& repo, const LfsOid& oid, uint64_t size) {
    return LfsUpload::start(repositories.at(i), packs.at(i), blocking.get_executor(), repo, oid, size, spool, files, entropy);
  }

  // Feeds `bytes` in pieces of `piece`; the first feed refused stops it,
  // and its reason is kept.
  std::optional<std::string> feed(LfsUpload& upload, const std::vector<uint8_t>& bytes, size_t piece = 333) {
    for (size_t at = 0; at < bytes.size(); at += piece) {
      std::vector<uint8_t> part(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                                bytes.begin() + static_cast<std::ptrdiff_t>(std::min(bytes.size(), at + piece)));
      const auto fed = call<std::optional<std::string>>(world, [&](auto executor, auto done) { upload.feed(std::move(part), executor, done); });
      if (!fed) return std::string("never answered");
      if (*fed) return *fed;
    }
    return std::nullopt;
  }

  std::optional<LfsStored> finish(LfsUpload& upload) {
    return call<LfsStored>(world, [&](auto executor, auto done) { upload.finish(executor, done); });
  }

  std::optional<LfsStored> upload(size_t i, const LfsOid& oid, uint64_t size, const std::vector<uint8_t>& bytes, const RepoId& repo = a_repo()) {
    auto uploading = started(i, repo, oid, size);
    if (const auto refused = feed(*uploading, bytes)) {
      ADD_FAILURE() << "feed: " << *refused;
      return std::nullopt;
    }
    return finish(*uploading);
  }

  // Where node `i` finds the object once it has caught up: none if it never
  // does.
  std::optional<LfsValue> found(size_t i, const LfsOid& oid) {
    for (int attempt = 0; attempt < 200; ++attempt) {
      converge(i, a_repo());
      const auto got =
          call<Found<LfsSlot>>(world, [&](auto executor, auto done) { repositories.at(i)->lfs(a_repo(), oid, std::nullopt, deadline, executor, done); });
      if (got && got->finished && got->value) return served_bytes(*got->value);
      dagda::test::run_paced(world, [] { return false; }, std::chrono::milliseconds(50));
    }
    return std::nullopt;
  }

  // `length` bytes of the object from `offset`, all of it by default, read
  // through node `i`'s pack store in windows of the git service's default
  // (GitServiceOptions::lfs_read_bytes), each under its own deadline, as a
  // download reads.
  std::vector<uint8_t> read(size_t i, const LfsValue& where, uint64_t offset = 0, std::optional<uint64_t> length = std::nullopt) {
    constexpr uint64_t window = uint64_t{1} << 20;
    const uint64_t end = offset + length.value_or(where.length - offset);
    std::vector<uint8_t> out;
    for (uint64_t at = offset; at < end;) {
      const uint64_t size = std::min(window, end - at);
      const auto got = call<RangeRead>(world, [&](auto executor, auto done) { read_lfs(packs.at(i), where, at, size, deadline, executor, done); });
      if (!got || !got->finished) {
        ADD_FAILURE() << "read at " << at << ": " << (got ? got->why : "never answered");
        return {};
      }
      out.insert(out.end(), got->bytes.begin(), got->bytes.end());
      at += size;
    }
    return out;
  }
};

TEST_F(LfsStoreTest, AnUploadIsStoredCommittedAndReadFromAnotherNode) {
  const auto bytes = content_of(2500);  // three pieces of 1000
  const auto uploaded = upload(1, oid_of(bytes), bytes.size(), bytes);
  ASSERT_TRUE(uploaded);
  ASSERT_EQ(uploaded->result, LfsStored::Result::stored) << uploaded->why;
  ASSERT_TRUE(uploaded->committed && uploaded->committed->done());
  EXPECT_GT(drawn(), 0u) << "the spool was not named from the entropy given";
  const auto where = found(2, oid_of(bytes));
  ASSERT_TRUE(where) << "node 2 never found the object";
  EXPECT_EQ(where->length, bytes.size());
  EXPECT_EQ(where->pieces.size(), 3u);
  EXPECT_EQ(read(2, *where), bytes);
  EXPECT_TRUE(files.files().empty());
}

// An object past lfs_pieces_max pieces is named by a manifest (TODO/
// 2027-01-01-cluster-settings.md, "The piece cap"): stored on one node,
// another finds its name list and reads its bytes, whole and by range.
TEST_F(LfsStoreTest, AnObjectPastThePieceBoundIsNamedByAManifest) {
  const uint64_t data = lfs_pieces_max + 2;
  auto bytes = content_of((data - 1) * piece_bytes + 500);
  // Each piece its own object, so a name read wrong reads other bytes.
  for (uint64_t k = 0; k < data; ++k)
    for (uint64_t b = 0; b < 4; ++b) bytes[k * piece_bytes + b] = static_cast<uint8_t>(k >> (8 * b));
  auto uploading = started(0, a_repo(), oid_of(bytes), bytes.size());
  ASSERT_FALSE(feed(*uploading, bytes, 64 * 1024));
  const auto uploaded = finish(*uploading);
  ASSERT_TRUE(uploaded);
  ASSERT_EQ(uploaded->result, LfsStored::Result::stored) << uploaded->why;
  const auto where = found(1, oid_of(bytes));
  ASSERT_TRUE(where) << "node 1 never found the object";
  EXPECT_TRUE(where->manifest);
  EXPECT_EQ(where->length, bytes.size());
  EXPECT_EQ(where->pieces.size(), (data * 32 + piece_bytes - 1) / piece_bytes);
  EXPECT_EQ(data_pieces(*where), data);
  EXPECT_EQ(read(1, *where), bytes);
  // Across data pieces 30 to 32: piece 31's name spans the name list's first
  // two pieces.
  const uint64_t from = 30 * piece_bytes + 900;
  EXPECT_EQ(read(1, *where, from, 1500), std::vector<uint8_t>(bytes.begin() + from, bytes.begin() + from + 1500));
  // The last byte alone.
  EXPECT_EQ(read(1, *where, bytes.size() - 1, 1), std::vector<uint8_t>{bytes.back()});
  EXPECT_TRUE(files.files().empty());
}

// LDC's ruling of 01-01 (TODO/2027-01-01-cluster-settings.md): an upload's
// storing is bounded by its progress, not its whole. Node 0's pieces are
// written by a pack store whose blocking executor is the test's own, one
// piece at a time, so each piece's read waits for the test, and the world's
// time is moved between them: no sleep.
// An executor onto an io_context that counts what is posted to it, so a
// case sees a piece's read asked for before it runs it: the piece before it
// has then been written, since the store asks for one at a time.
class CountingExecutor {
 public:
  CountingExecutor(boost::asio::io_context::executor_type inner, std::atomic<size_t>& posted) : _inner(inner), _posted(&posted) {}
  boost::asio::execution_context& query(boost::asio::execution::context_t) const noexcept { return _inner.context(); }
  static constexpr boost::asio::execution::blocking_t query(boost::asio::execution::blocking_t) noexcept { return boost::asio::execution::blocking.never; }
  CountingExecutor require(boost::asio::execution::blocking_t::never_t) const { return *this; }
  template <class F>
  void execute(F f) const {
    _posted->fetch_add(1);
    boost::asio::post(_inner, std::move(f));
  }
  bool operator==(const CountingExecutor& other) const noexcept { return _inner == other._inner && _posted == other._posted; }
  bool operator!=(const CountingExecutor& other) const noexcept { return !(*this == other); }

 private:
  boost::asio::io_context::executor_type _inner;
  std::atomic<size_t>* _posted;
};

class LfsPacedTest : public LfsStoreTest {
 protected:
  void SetUp() override {
    LfsStoreTest::SetUp();
    PackStoreOptions options;
    options.piece_bytes = piece_bytes;
    options.pieces_in_flight = 1;
    paced = outlive_stores(std::make_shared<PackStore>(
        *data_stores.at(0), *control_stores.at(0), nodes.node(0).memory(), time, boost::asio::any_io_executor(CountingExecutor(held.get_executor(), posted)),
        [this] { return nodes.node(0).context().nodes().active().size(); }, options));
  }
  // A stop ends an upload still writing, on the world's io: its answer is
  // waited for here, before the case's members it writes to have gone.
  void TearDown() override {
    paced->stop();
    EXPECT_TRUE(dagda::test::run_paced(world, [&] { return ended.has_value(); }, std::chrono::seconds(20)));
  }

  std::shared_ptr<LfsUpload> started_paced(const std::vector<uint8_t>& bytes) {
    auto out = LfsUpload::start(repositories.at(0), paced, blocking.get_executor(), a_repo(), oid_of(bytes), bytes.size(), spool, files, entropy);
    EXPECT_FALSE(feed(*out, bytes, 64 * 1024));
    out->finish(world.io.get_executor(), [this](LfsStored got) { ended = std::move(got); });
    return out;
  }
  // Until the store has asked for piece `k`'s read: every piece before it has
  // been written, the world's time paced to real time meanwhile.
  bool asked_for(size_t k) {
    return dagda::test::run_paced(world, [&] { return ended.has_value() || posted.load() > k; }, std::chrono::seconds(20)) && !ended;
  }
  // Piece `k`'s read, run once asked for.
  bool next_piece(size_t k) { return asked_for(k) && held.poll_one() == 1; }
  // The world's time moved on by `ms`, the stores answering meanwhile.
  void pass(uint64_t ms) {
    bool moved = false;
    world.after(ms, [&] { moved = true; });
    ASSERT_TRUE(world.run_until([&] { return moved; }, 100'000'000));
  }

  // Kept until the stores have stopped, which may still answer on it.
  boost::asio::io_context& held = *outlive_stores(std::make_shared<boost::asio::io_context>());
  boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work = boost::asio::make_work_guard(held);
  std::atomic<size_t> posted{0};
  std::shared_ptr<PackStore> paced;
  std::optional<LfsStored> ended;
};

// A stalled piece write ends the upload within one budget of the last piece
// written, however long the upload has run and however many pieces remain:
// the pieces before it each took half a budget.
//
// Disabled until the Dannan pin moves past 0.14.2, and then re-enabled with
// its assertions as they are: 0.14.2's sim::Time does not watch, so each
// TimeWait on it polls a real timer for the world's remaining milliseconds,
// and the stalled upload's wait, a budget ahead, fires only after a budget
// of real time. Dannan's WorldClock (0.15.0) watches.
TEST_F(LfsPacedTest, DISABLED_AStalledPieceWriteEndsTheUploadWithinOneBudget) {
  const auto bytes = content_of(50 * piece_bytes);
  const auto uploading = started_paced(bytes);
  const auto half = static_cast<uint64_t>(lfs_piece_budget(piece_bytes).count()) / 2;
  for (size_t k = 0; k < 5; ++k) {
    ASSERT_TRUE(next_piece(k)) << "piece " << k << (ended ? ": " + ended->why : "");
    ASSERT_NO_FATAL_FAILURE(pass(half));
  }
  // The fifth piece is written when the sixth's read is asked for, which is
  // never run: no piece is written from here.
  ASSERT_TRUE(asked_for(5)) << (ended ? ended->why : "the fifth piece was never written");
  ASSERT_NO_FATAL_FAILURE(pass(static_cast<uint64_t>(lfs_piece_budget(piece_bytes).count()) - 1000));
  EXPECT_FALSE(ended) << "ended before a budget had passed without progress: " << ended->why;
  ASSERT_NO_FATAL_FAILURE(pass(2000));
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return ended.has_value(); }, std::chrono::seconds(20))) << "the stalled upload went on past one budget";
  EXPECT_EQ(ended->result, LfsStored::Result::failed);
  EXPECT_NE(ended->why.find("no piece written"), std::string::npos) << ended->why;
  EXPECT_TRUE(files.files().empty());
}

// An upload that keeps making progress is never cut off: forty pieces each
// taking half a budget pass the thirty minutes that once bounded the whole.
TEST_F(LfsPacedTest, AnUploadThatKeepsProgressingOutlastsTheOldWholeBound) {
  const auto bytes = content_of(40 * piece_bytes);
  const auto uploading = started_paced(bytes);
  const auto half = static_cast<uint64_t>(lfs_piece_budget(piece_bytes).count()) / 2;
  ASSERT_GT(40 * half, uint64_t{30} * 60 * 1000);
  for (size_t k = 0; k < 40; ++k) {
    ASSERT_TRUE(next_piece(k)) << "piece " << k << (ended ? ": " + ended->why : "");
    ASSERT_NO_FATAL_FAILURE(pass(half));
  }
  ASSERT_TRUE(dagda::test::run_paced(world, [&] { return ended.has_value(); }, std::chrono::seconds(20)));
  ASSERT_EQ(ended->result, LfsStored::Result::stored) << ended->why;
  const auto where = found(1, oid_of(bytes));
  ASSERT_TRUE(where);
  EXPECT_EQ(read(1, *where), bytes);
}

// A piece's budget is a step's at the floor rate for the store's piece size
// (LDC, 01-02): two minutes up to the floor's 16 MiB, and the piece's time at
// 16 MiB in two minutes past it, so a node set to larger pieces never has
// less time for each.
TEST(LfsPieceBudget, IsAStepsBudgetForThePiecesBytes) {
  using std::chrono::milliseconds;
  using std::chrono::minutes;
  EXPECT_EQ(lfs_piece_budget(16 * 1024), minutes(2));
  EXPECT_EQ(lfs_piece_budget(floor_bytes), minutes(2));
  EXPECT_EQ(lfs_piece_budget(floor_bytes + 1), milliseconds(120'001));
  EXPECT_EQ(lfs_piece_budget(uint64_t{64} << 20), minutes(8));
  for (const uint64_t bytes : {uint64_t{0}, uint64_t{1}, floor_bytes, uint64_t{1} << 30, uint64_t{1} << 40})
    EXPECT_EQ(lfs_piece_budget(bytes), step_budget(bytes)) << bytes;
}

// The commit's budget, each attempt's, grows with the pieces it claims: 60 s
// and 1 ms a piece (LDC, 01-01), 4262 s at 2^22 data pieces and their 8192
// name pieces.
TEST(LfsCommitBudget, GrowsWithThePiecesClaimed) {
  using std::chrono::milliseconds;
  EXPECT_EQ(lfs_commit_budget(0), milliseconds(60'000));
  EXPECT_EQ(lfs_commit_budget(1000), milliseconds(61'000));
  EXPECT_EQ(lfs_commit_budget((uint64_t{1} << 22) + 8192), milliseconds(4'262'496));
  EXPECT_LT(lfs_commit_budget(lfs_pieces_max), lfs_commit_budget(lfs_pieces_max + 1));
}

TEST_F(LfsStoreTest, AHashOrLengthThatDiffersIsRefusedWithNothingWritten) {
  const auto bytes = content_of(1200);
  auto wrong = oid_of(bytes);
  wrong[0] ^= 1;
  const auto other = upload(0, wrong, bytes.size(), bytes);
  ASSERT_TRUE(other);
  EXPECT_EQ(other->result, LfsStored::Result::refused);
  EXPECT_FALSE(other->committed);
  EXPECT_FALSE(found(0, wrong));
  // Short of its length.
  const auto shorter = upload(0, oid_of(bytes), bytes.size() + 1, bytes);
  ASSERT_TRUE(shorter);
  EXPECT_EQ(shorter->result, LfsStored::Result::refused);
  EXPECT_FALSE(found(0, oid_of(bytes)));
  // Past its length: the feed refuses, and so does the finish.
  auto longer = started(0, a_repo(), oid_of(bytes), bytes.size() - 1);
  EXPECT_TRUE(feed(*longer, bytes));
  const auto ended = finish(*longer);
  ASSERT_TRUE(ended);
  EXPECT_EQ(ended->result, LfsStored::Result::refused);
  EXPECT_FALSE(found(0, oid_of(bytes)));
  longer.reset();
  EXPECT_TRUE(files.files().empty());
}

TEST_F(LfsStoreTest, AnObjectOfLengthZeroHasNoPieces) {
  const std::vector<uint8_t> none;
  const auto uploaded = upload(0, oid_of(none), 0, none);
  ASSERT_TRUE(uploaded);
  ASSERT_EQ(uploaded->result, LfsStored::Result::stored) << uploaded->why;
  const auto where = found(1, oid_of(none));
  ASSERT_TRUE(where);
  EXPECT_EQ(where->length, 0u);
  EXPECT_TRUE(where->pieces.empty());
  EXPECT_TRUE(whole(*where));
}

TEST_F(LfsStoreTest, AnUploadToNoSuchRepositoryFails) {
  RepoId nowhere;
  nowhere.bytes.fill(9);
  const auto bytes = content_of(10);
  const auto uploaded = upload(0, oid_of(bytes), bytes.size(), bytes, nowhere);
  ASSERT_TRUE(uploaded);
  EXPECT_EQ(uploaded->result, LfsStored::Result::failed);
  EXPECT_FALSE(uploaded->why.empty());
  EXPECT_TRUE(files.files().empty());
}

TEST_F(LfsStoreTest, TheFirstWholeCandidateServes) {
  LfsSlot slot;
  LfsValue broken{2500, 1000, {}};
  LfsValue good{10, 1000, {}};
  good.pieces.resize(1);
  slot.candidates.push_back({broken, {{}, 1}, 0});
  slot.candidates.push_back({good, {{}, 2}, 0});
  const auto chosen = served_bytes(slot);
  ASSERT_TRUE(chosen);
  EXPECT_EQ(chosen->length, 10u);
  slot.candidates.pop_back();
  EXPECT_FALSE(served_bytes(slot));
}

}  // namespace
}  // namespace ilmarinen::repo
