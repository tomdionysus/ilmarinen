//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A node says when a repository's indexes fall far behind its packs
// (TODO/2026-12-27-limit-warnings.md, tests 6 and 7): past four times the
// packs they may leave out, one WARN and the node degraded, until a later look
// finds no more left out than the rule allows. At most 1024 are remembered;
// past that the count says "at least" and nothing grows.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/node/index_watch.h"

namespace ilmarinen::node {
namespace {

using dannan::status::Health;
using repo::RepoId;

RepoId numbered(size_t n) {
  RepoId id;
  id.bytes.fill(0);
  id.bytes[0] = static_cast<uint8_t>(n >> 8);
  id.bytes[1] = static_cast<uint8_t>(n);
  id.bytes[2] = 1;
  return id;
}

struct NodeIndexWatch : ::testing::Test {
  struct Told {
    std::string check;
    Health health;
    std::string reason;
  };
  IndexWatch::Set set() {
    return [this](const std::string& check, Health health, const std::string& reason) { told.push_back({check, health, reason}); };
  }
  IndexWatch::Write write() {
    return [this](const std::string& line) { lines.push_back(line); };
  }
  // What was told last; a failure of the test's, and nothing told, when
  // nothing was.
  Told last() const {
    if (!told.empty()) return told.back();
    ADD_FAILURE() << "nothing was told";
    return {{}, Health::not_ready, {}};
  }
  std::vector<Told> told;
  std::vector<std::string> lines;
};

TEST_F(NodeIndexWatch, IndexesBehindPastFourTimesTheRuleAreSaidOnceAndDegradeTheNode) {
  IndexWatch watch(16, set(), write());
  watch.look(numbered(1), {70, 64});
  EXPECT_TRUE(lines.empty()) << "64 is four times 16, not past it";

  watch.look(numbered(1), {71, 65});
  watch.look(numbered(1), {72, 66});
  ASSERT_EQ(lines.size(), 1u) << "one line for one entry";
  for (const std::string& part : {to_string(numbered(1)), std::string("71"), std::string("65")})
    EXPECT_NE(lines.front().find(part), std::string::npos) << part << " in " << lines.front();
  ASSERT_FALSE(told.empty());
  EXPECT_EQ(last().check, "ilmarinen.indexes");
  EXPECT_EQ(last().health, Health::degraded) << "a repository behind is still served";
  EXPECT_NE(last().reason.find(to_string(numbered(1))), std::string::npos) << last().reason;
}

TEST_F(NodeIndexWatch, IndexesBehindAreLeftOnlyAtTheRule) {
  IndexWatch watch(16, set(), write());
  watch.look(numbered(1), {80, 65});
  watch.look(numbered(1), {80, 17});
  EXPECT_EQ(last().health, Health::degraded) << "a build is still due";
  watch.look(numbered(1), {80, 16});
  EXPECT_EQ(last().health, Health::ready);
  EXPECT_TRUE(last().reason.empty()) << last().reason;

  watch.look(numbered(1), {80, 17});
  EXPECT_EQ(last().health, Health::ready) << "between the two it is as it was";
  watch.look(numbered(1), {90, 65});
  EXPECT_EQ(lines.size(), 2u) << "it left, so it is entered again";
}

TEST_F(NodeIndexWatch, IndexesBehindOfARepositoryThatHasGoneAreForgotten) {
  IndexWatch watch(16, set(), write());
  watch.look(numbered(1), {65, 65});
  watch.look(numbered(1), {0, 0});
  EXPECT_EQ(last().health, Health::ready);
}

TEST_F(NodeIndexWatch, IndexesBehindOfSeveralAreCountedAndTheWorstNamed) {
  IndexWatch watch(16, set(), write());
  watch.look(numbered(1), {65, 65});
  watch.look(numbered(2), {900, 800});
  watch.look(numbered(3), {99, 99});
  EXPECT_EQ(lines.size(), 3u);
  EXPECT_NE(last().reason.find("3 repositories"), std::string::npos) << last().reason;
  EXPECT_NE(last().reason.find(to_string(numbered(2))), std::string::npos) << last().reason;
  EXPECT_NE(last().reason.find("800"), std::string::npos) << last().reason;

  watch.look(numbered(2), {900, 0});
  EXPECT_EQ(last().health, Health::degraded);
  EXPECT_NE(last().reason.find("2 repositories"), std::string::npos) << last().reason;
  EXPECT_NE(last().reason.find(to_string(numbered(3))), std::string::npos) << last().reason;
}

TEST_F(NodeIndexWatch, IndexesBehindUnderARuleOfNoneAreNotSaidAtEachPush) {
  IndexWatch watch(0, set(), write());
  watch.look(numbered(1), {4, 4});
  EXPECT_TRUE(lines.empty()) << "a push leaves its own pack out until its build ends";
  watch.look(numbered(1), {5, 5});
  EXPECT_EQ(lines.size(), 1u);
  watch.look(numbered(1), {5, 0});
  EXPECT_EQ(last().health, Health::ready);
}

TEST_F(NodeIndexWatch, IndexesBehindPastTheMostRememberedAreAtLeastThatMany) {
  IndexWatch watch(16, set(), write());
  for (size_t n = 0; n < 1024; ++n) watch.look(numbered(n), {65, 65});
  EXPECT_EQ(lines.size(), 1024u);
  EXPECT_NE(last().reason.find("1024 repositories"), std::string::npos) << last().reason;
  EXPECT_EQ(last().reason.find("at least"), std::string::npos) << last().reason;

  for (size_t n = 1024; n < 1100; ++n) watch.look(numbered(n), {65, 65});
  EXPECT_EQ(lines.size(), 1025u) << "one line for all that are not remembered";
  EXPECT_NE(last().reason.find("at least 1024 repositories"), std::string::npos) << last().reason;

  // The ones not remembered may still be behind while any of the others is.
  for (size_t n = 0; n < 1023; ++n) watch.look(numbered(n), {65, 0});
  EXPECT_NE(last().reason.find("at least 1 "), std::string::npos) << last().reason;
  watch.look(numbered(1023), {65, 0});
  EXPECT_EQ(last().health, Health::ready);
  watch.look(numbered(5), {65, 65});
  EXPECT_EQ(last().reason.find("at least"), std::string::npos) << last().reason;
}

}  // namespace
}  // namespace ilmarinen::node
