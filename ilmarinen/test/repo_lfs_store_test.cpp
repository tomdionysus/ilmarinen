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

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "dagda/test/fixtures/sim_nodes.h"
#include "dannan/identity/crypto.h"
#include "ilmarinen/repo/lfs_store.h"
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
    return call<LfsStored>(world, [&](auto executor, auto done) { upload.finish(deadline, executor, done); });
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
  // through node `i`'s pack store.
  std::vector<uint8_t> read(size_t i, const LfsValue& where, uint64_t offset = 0, std::optional<uint64_t> length = std::nullopt) {
    const uint64_t size = length.value_or(where.length - offset);
    if (size == 0) return {};
    const auto got = call<RangeRead>(world, [&](auto executor, auto done) { read_lfs(packs.at(i), where, offset, size, deadline, executor, done); });
    if (!got || !got->finished) {
      ADD_FAILURE() << "read: " << (got ? got->why : "never answered");
      return {};
    }
    return got->bytes;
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

// The finish's completions run on an io_context of the test's own, so the
// world's time can be moved past the deadline before the upload looks at it.
TEST_F(LfsStoreTest, AnUploadPastItsDeadlineByTheStoresTimeEndsAsLate) {
  const auto bytes = content_of(2500);
  auto uploading = started(1, a_repo(), oid_of(bytes), bytes.size());
  ASSERT_FALSE(feed(*uploading, bytes));

  // Kept until the stores have stopped, which may still answer on it.
  auto& finishing = *outlive_stores(std::make_shared<boost::asio::io_context>());
  auto held = boost::asio::make_work_guard(finishing);
  std::optional<LfsStored> ended;
  uploading->finish(std::chrono::milliseconds(1000), finishing.get_executor(), [&](LfsStored got) { ended = std::move(got); });
  bool moved = false;
  world.after(5000, [&] { moved = true; });
  ASSERT_TRUE(world.run_until([&] { return moved; }, 10'000'000));
  // The spool is closed and checked on `blocking`; its answer is the one
  // handler run here, after the world's time has passed the deadline.
  ASSERT_EQ(finishing.run_one(), 1u);
  ASSERT_TRUE(ended) << "the upload went on past its deadline";
  EXPECT_EQ(ended->result, LfsStored::Result::failed);
  EXPECT_EQ(ended->why, "the upload: past its deadline");
  EXPECT_TRUE(files.files().empty());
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
