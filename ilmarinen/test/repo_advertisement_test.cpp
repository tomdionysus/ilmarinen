//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// What a repository advertises (repo/advertisement.h; design, section 4.3;
// gitprotocol-v2, "ls-refs"): HEAD first as a symref, unborn when its branch
// is not there; refs in name order; a deleted ref not listed; a conflicted
// ref under its name with the cluster's first candidate, every candidate
// with a value again under refs/ilmarinen/conflicts/<ref>/<n>; candidates
// that agree one value.

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <vector>

#include "ilmarinen/repo/advertisement.h"

namespace ilmarinen::repo {
namespace {

NodeId author(uint8_t n) {
  NodeId id;
  id.bytes.fill(n);
  return id;
}

git::ObjectId commit(uint8_t n) {
  std::array<uint8_t, 20> raw{};
  raw.fill(n);
  return *git::ObjectId::from_raw(git::ObjectFormat::sha1, raw);
}

RefSlot at(uint8_t value, uint8_t who = 1, int64_t stamp = 100) { return write<RefValue>(std::nullopt, commit(value), {author(who), 1}, stamp); }

// Moved apart on two sides of a split from one base: a later stamp first.
RefSlot conflicted_ref(std::optional<uint8_t> first, std::optional<uint8_t> second) {
  const auto base = at(1);
  const auto one = write<RefValue>(base, first ? RefValue{commit(*first)} : RefValue{}, {author(2), 1}, 300);
  const auto two = write<RefValue>(base, second ? RefValue{commit(*second)} : RefValue{}, {author(3), 1}, 200);
  return merge(one, two);
}

const Meta meta{git::ObjectFormat::sha1, "refs/heads/main"};

std::vector<std::string> names(const std::vector<protocol::LsRefsEntry>& entries) {
  std::vector<std::string> out;
  for (const auto& entry : entries) out.push_back(entry.name);
  return out;
}

TEST(AdvertisementTest, HeadFirstThenEveryRefInNameOrder) {
  const auto entries = advertised_refs(meta, {{"refs/tags/v1", at(3)}, {"refs/heads/main", at(1)}, {"refs/heads/dev", at(2)}});
  EXPECT_EQ(names(entries), (std::vector<std::string>{"HEAD", "refs/heads/dev", "refs/heads/main", "refs/tags/v1"}));
  EXPECT_EQ(entries[0].id, commit(1));
  EXPECT_EQ(entries[0].symref_target, "refs/heads/main");
  EXPECT_EQ(entries[1].id, commit(2));
  EXPECT_FALSE(entries[1].symref_target);
}

TEST(AdvertisementTest, AHeadWhoseBranchIsNotThereIsUnborn) {
  const auto entries = advertised_refs(meta, {{"refs/heads/dev", at(2)}});
  ASSERT_EQ(entries.size(), 2u);
  EXPECT_EQ(entries[0].name, "HEAD");
  EXPECT_FALSE(entries[0].id);
  EXPECT_EQ(entries[0].symref_target, "refs/heads/main");
}

TEST(AdvertisementTest, ADeletedRefIsNotThere) {
  const auto deleted = write<RefValue>(at(1), std::nullopt, {author(2), 1}, 200);
  const auto entries = advertised_refs(meta, {{"refs/heads/main", at(1)}, {"refs/heads/gone", deleted}});
  EXPECT_EQ(names(entries), (std::vector<std::string>{"HEAD", "refs/heads/main"}));
}

TEST(AdvertisementTest, CandidatesThatAgreeAreOneValue) {
  const auto entries = advertised_refs(meta, {{"refs/heads/main", conflicted_ref(4, 4)}});
  EXPECT_EQ(names(entries), (std::vector<std::string>{"HEAD", "refs/heads/main"}));
  EXPECT_EQ(entries[1].id, commit(4));
}

TEST(AdvertisementTest, AConflictedRefIsListedWithEveryCandidate) {
  const auto entries = advertised_refs(meta, {{"refs/heads/main", conflicted_ref(4, 5)}});
  EXPECT_EQ(names(entries),
            (std::vector<std::string>{"HEAD", "refs/heads/main", "refs/ilmarinen/conflicts/refs/heads/main/1", "refs/ilmarinen/conflicts/refs/heads/main/2"}));
  // The cluster's order: the highest stamp first.
  EXPECT_EQ(entries[0].id, commit(4));
  EXPECT_EQ(entries[1].id, commit(4));
  EXPECT_EQ(entries[2].id, commit(4));
  EXPECT_EQ(entries[3].id, commit(5));
}

TEST(AdvertisementTest, AConflictWhoseFirstCandidateIsADeletionKeepsItsNameEmpty) {
  const auto entries = advertised_refs(meta, {{"refs/heads/main", conflicted_ref(std::nullopt, 5)}});
  // The name is not listed; the moved candidate is, as the second.
  EXPECT_EQ(names(entries), (std::vector<std::string>{"HEAD", "refs/ilmarinen/conflicts/refs/heads/main/2"}));
  EXPECT_FALSE(entries[0].id);
  EXPECT_EQ(entries[1].id, commit(5));
}

}  // namespace
}  // namespace ilmarinen::repo
