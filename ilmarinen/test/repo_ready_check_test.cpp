//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// upload-pack's ready check (repo/ready_check.h; git's upload-pack.c,
// got_oid and ok_to_give_up; commit-reach.c, can_all_from_reach_with_flag):
// a have and its parents are the client's; have_obj gains a have not already
// known to be the client's; ready when every wanted commit, tags peeled,
// reaches the client's through commits no older than the oldest have; the
// answer grows as haves are added and the check is run again.

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/repo/ready_check.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectId;
using git::ObjectType;

const auto sha1 = git::ObjectFormat::sha1;

using Repository = testing::StoredRepository;

// Answers every lookup from the fixture's objects until the check asks for nothing.
void answer(Repository& r, ReadyCheck& check) {
  std::map<ObjectId, Looked> objects;
  for (const auto& [type, content] : r.objects) {
    const std::vector<uint8_t> bytes(content.begin(), content.end());
    objects[git::object_id(sha1, type, bytes)] = Looked{type, bytes.size(), bytes};
  }
  for (int round = 0; round < 1000; ++round) {
    const auto ids = check.requests();
    if (ids.empty()) return;
    for (const auto& id : ids) {
      const auto found = objects.find(id);
      check.supply(id, found == objects.end() ? std::nullopt : std::optional<Looked>(found->second));
    }
  }
}

// The haves read, recorded in order, and the check run.
std::optional<bool> ready(Repository& r, ReadyCheck& check, const std::vector<ObjectId>& haves) {
  check.read(haves);
  answer(r, check);
  EXPECT_TRUE(check.idle());
  for (const auto& id : haves) check.got(id);
  check.check();
  answer(r, check);
  return check.answer();
}

TEST(ReadyCheckTest, ReadyWhenTheWantReachesAHave) {
  Repository r;
  const auto locator = r.locator();
  ReadyCheck check(sha1, locator, {r.c3}, 1000);
  EXPECT_EQ(ready(r, check, {r.c2}), std::optional<bool>(true));
}

TEST(ReadyCheckTest, NeverReadyWithNoHave) {
  Repository r;
  const auto locator = r.locator();
  ReadyCheck check(sha1, locator, {r.c3}, 1000);
  EXPECT_FALSE(check.any());
  EXPECT_EQ(ready(r, check, {}), std::optional<bool>(false));
}

TEST(ReadyCheckTest, NoAnswerBeforeACheck) {
  Repository r;
  const auto locator = r.locator();
  ReadyCheck check(sha1, locator, {r.c3}, 1000);
  EXPECT_EQ(check.answer(), std::nullopt);
}

TEST(ReadyCheckTest, AHaveAlreadyKnownTheClientsIsNotNewToHaveObj) {
  Repository r;
  const auto locator = r.locator();
  ReadyCheck check(sha1, locator, {r.c3}, 1000);
  check.read({r.c3, r.c2, r.tag});
  answer(r, check);
  EXPECT_TRUE(check.got(r.c3));
  // c3's parent: the client's already.
  EXPECT_FALSE(check.got(r.c2));
  EXPECT_FALSE(check.got(r.c3));
  // A have that is no commit is always added, as git adds it.
  EXPECT_TRUE(check.got(r.tag));
  EXPECT_TRUE(check.got(r.tag));
  EXPECT_TRUE(check.any());
}

TEST(ReadyCheckTest, ACommitHaveNotReadIsALogicError) {
  Repository r;
  const auto locator = r.locator();
  ReadyCheck check(sha1, locator, {r.c3}, 1000);
  EXPECT_THROW(check.got(r.c2), std::logic_error);
}

TEST(ReadyCheckTest, AWantedTagIsPeeledThroughItsChain) {
  Repository r;
  const auto locator = r.locator();
  // tag2 names tag, which names c3; c3's parent c2 is had.
  ReadyCheck check(sha1, locator, {r.tag2}, 1000);
  EXPECT_EQ(ready(r, check, {r.c2}), std::optional<bool>(true));
}

TEST(ReadyCheckTest, AWantReachedOnlyPastTheOldestHaveIsNotReady) {
  Repository r;
  const auto locator = r.locator();
  // late reaches c2 only through old, dated before c3, the oldest have.
  ReadyCheck check(sha1, locator, {r.late}, 1000);
  EXPECT_EQ(ready(r, check, {r.c3}), std::optional<bool>(false));
}

TEST(ReadyCheckTest, ACheckRunAgainWithMoreHavesCanBecomeReady) {
  Repository r;
  const auto locator = r.locator();
  ReadyCheck check(sha1, locator, {r.c3, r.orphan}, 1000);
  // The orphan reaches nothing the client has.
  EXPECT_EQ(ready(r, check, {r.c2}), std::optional<bool>(false));
  // Then the client has it.
  EXPECT_EQ(ready(r, check, {r.orphan}), std::optional<bool>(true));
  // Once ready, ready.
  check.check();
  EXPECT_EQ(check.answer(), std::optional<bool>(true));
}

TEST(ReadyCheckTest, ASearchPastItsBoundIsNotReady) {
  Repository r;
  const auto locator = r.locator();
  // c3 reaches c1 through c2: a commit visited, none allowed.
  ReadyCheck check(sha1, locator, {r.c3}, 0);
  EXPECT_EQ(ready(r, check, {r.c1}), std::optional<bool>(false));
}

}  // namespace
}  // namespace ilmarinen::repo
