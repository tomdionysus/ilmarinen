//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Names are decided, one key each (cluster design, 3.7 and R12, R16): "accept
// now, confirm the name when decided, first decided first". 3.4: "Only a
// decided operation may refuse"; section 5: an outcome not known is settled by
// a strict read, never taken for yes or no. 3.7 again: a claim is given up by a
// compare on that one key, and only when the copy judged by covers the version
// that asked.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/directory/name_claims.h"
#include "ilmarinen/test/fixtures/scripted_decided_keys.h"

namespace ilmarinen::directory {
namespace {

using namespace std::chrono_literals;
using Lost = test::ScriptedDecidedKeys::Lost;
using Outcome = Claimed::Outcome;
using Freed = Released::Outcome;
using dagda::heads::RegisterVersion;

const std::string key = "owner-name/tom";
const Bytes first{1};
const Bytes second{2};
const RegisterVersion early{1, {}};
const RegisterVersion late{2, {}};

class NameClaimsTest : public ::testing::Test {
 protected:
  Claimed claim(const Bytes& who, const RegisterVersion& asked = early) {
    std::optional<Claimed> out;
    claims.claim(key, {who, asked}, 5s, io.get_executor(), [&](Claimed got) { out = std::move(got); });
    EXPECT_FALSE(out) << "answered inline";
    io.restart();
    io.run();
    EXPECT_TRUE(out) << "never answered";
    return out.value_or(Claimed{});
  }
  Released release(const Bytes& who, const std::optional<RegisterVersion>& copy = late) {
    std::optional<Released> out;
    claims.release(key, who, copy, 5s, io.get_executor(), [&](Released got) { out = std::move(got); });
    EXPECT_FALSE(out) << "answered inline";
    io.restart();
    io.run();
    EXPECT_TRUE(out) << "never answered";
    return out.value_or(Released{});
  }

  bool held_here(const Bytes& who, const RegisterVersion& asked) {
    std::optional<bool> out;
    claims.held_here(key, {who, asked}, 5s, io.get_executor(), [&](bool got) { out = got; });
    EXPECT_FALSE(out) << "answered inline";
    io.restart();
    io.run();
    EXPECT_TRUE(out) << "never answered";
    return out.value_or(false);
  }
  void hold(const Bytes& who, const RegisterVersion& asked) { keys->hold(key, encode(NameClaim{who, asked})); }
  std::optional<NameClaim> decided() const {
    const auto held = keys->held(key);
    return held ? std::optional(decode_name_claim(*held)) : std::nullopt;
  }

  dannan::test::SteppedTime time;
  boost::asio::io_context io;
  const std::shared_ptr<test::ScriptedDecidedKeys> keys = std::make_shared<test::ScriptedDecidedKeys>();
  NameClaims claims{keys, time};
};

TEST_F(NameClaimsTest, TheFirstDecidedKeepsTheNameAndTheOtherIsToldWhoHasIt) {
  EXPECT_EQ(claim(first).outcome, Outcome::held);
  const auto other = claim(second);
  EXPECT_EQ(other.outcome, Outcome::taken);
  EXPECT_EQ(other.by, first);
  EXPECT_EQ(decided(), (NameClaim{first, early}));
}

TEST_F(NameClaimsTest, AClaimMadeAgainIsTheSameClaim) {
  EXPECT_EQ(claim(first).outcome, Outcome::held);
  EXPECT_EQ(claim(first).outcome, Outcome::held) << "a retry lost its own name";
}

TEST_F(NameClaimsTest, WithNoDecidingHalfInReachTheNameIsUnconfirmedAndNotTaken) {
  keys->cut_off = "no_majority";
  const auto got = claim(first);
  EXPECT_EQ(got.outcome, Outcome::unconfirmed);
  EXPECT_EQ(got.why, "no_majority");
  EXPECT_FALSE(keys->held(key));
}

TEST_F(NameClaimsTest, AClaimWhoseAnswerIsLostIsSettledByReadingTheKey) {
  keys->lose = Lost::decided;
  EXPECT_EQ(claim(first).outcome, Outcome::held);
  EXPECT_EQ(keys->reads.size(), 1u);

  keys->lose = Lost::undecided;
  const auto other = claim(second);
  EXPECT_EQ(other.outcome, Outcome::taken);
  EXPECT_EQ(other.by, first);

  keys->keys.clear();
  keys->lose = Lost::undecided;
  EXPECT_EQ(claim(second).outcome, Outcome::unconfirmed) << "a name nobody holds was given or refused";
}

TEST_F(NameClaimsTest, TheReadThatSettlesAClaimHasOnlyTheTimeLeft) {
  keys->lose = Lost::decided;
  keys->on_lost = [&] { time.advance(3s); };
  EXPECT_EQ(claim(first).outcome, Outcome::held);
  ASSERT_EQ(keys->reads.size(), 1u);
  EXPECT_EQ(keys->reads[0], 2s);

  keys->lose = Lost::decided;
  keys->on_lost = [&] { time.advance(5s); };
  const auto lost = claim(first);
  EXPECT_EQ(lost.outcome, Outcome::unconfirmed);
  EXPECT_EQ(lost.why, "the answer was lost");
  EXPECT_EQ(keys->reads.size(), 1u) << "read with no time left";
}

TEST_F(NameClaimsTest, AClaimThatCannotBeReadBackIsUnconfirmed) {
  keys->lose = Lost::decided;
  keys->on_lost = [&] { keys->cut_off = "no_majority"; };
  const auto got = claim(first);
  EXPECT_EQ(got.outcome, Outcome::unconfirmed);
  EXPECT_NE(got.why.find("the answer was lost"), std::string::npos) << got.why;
  EXPECT_NE(got.why.find("no_majority"), std::string::npos) << got.why;
}

TEST_F(NameClaimsTest, ANameIsReleasedByItsHolderAndLeftWithAnother) {
  ASSERT_EQ(claim(first).outcome, Outcome::held);
  EXPECT_EQ(release(second).outcome, Freed::released) << "it was not the second's to begin with";
  EXPECT_EQ(decided(), (NameClaim{first, early})) << "another's name was let go";
  EXPECT_EQ(release(first).outcome, Freed::released);
  EXPECT_FALSE(keys->held(key));
  EXPECT_EQ(claim(second).outcome, Outcome::held);
}

TEST_F(NameClaimsTest, AReleaseIsNotSaidToBeDoneUntilItIs) {
  ASSERT_EQ(claim(first).outcome, Outcome::held);
  keys->lose = Lost::undecided;
  EXPECT_EQ(release(first).outcome, Freed::unconfirmed) << "the name still stands";
  keys->cut_off = "no_majority";
  const auto refused = release(first);
  EXPECT_EQ(refused.outcome, Freed::unconfirmed);
  EXPECT_EQ(refused.why, "no_majority");
  keys->cut_off.clear();
  keys->lose = Lost::decided;
  EXPECT_EQ(release(first).outcome, Freed::released);
}

TEST_F(NameClaimsTest, ANameTakenBackIsClaimedByTheLaterVersion) {
  ASSERT_EQ(claim(first, early).outcome, Outcome::held);
  EXPECT_EQ(claim(first, late).outcome, Outcome::held);
  EXPECT_EQ(decided(), (NameClaim{first, late})) << "an older copy could still let the name go";
  EXPECT_EQ(claim(first, early).outcome, Outcome::held);
  EXPECT_EQ(decided(), (NameClaim{first, late})) << "a late retry made the claim older";
}

TEST_F(NameClaimsTest, AClaimIsNotTakenBackBeforeTheLaterVersionIsDecided) {
  hold(first, early);
  keys->lose = Lost::undecided;
  EXPECT_EQ(claim(first, late).outcome, Outcome::unconfirmed) << "the claim that stands is the older one";
}

TEST_F(NameClaimsTest, AnOlderCopyFreesNothing) {
  hold(first, late);
  const auto got = release(first, early);
  EXPECT_EQ(got.outcome, Freed::kept);
  EXPECT_FALSE(got.why.empty());
  EXPECT_EQ(decided(), (NameClaim{first, late}));
  EXPECT_EQ(release(first, late).outcome, Freed::released) << "the version that asked, seen to ask no more";
  EXPECT_FALSE(decided());
}

TEST_F(NameClaimsTest, ARemovedThingsNameGoesWhateverVersionAsked) {
  hold(first, late);
  EXPECT_EQ(release(first, std::nullopt).outcome, Freed::released);
  EXPECT_FALSE(decided());
}

// 3.7: "by a compare on that one key against the value read".
TEST_F(NameClaimsTest, AClaimWrittenAgainAfterThisNodesCopyIsNotLetGo) {
  hold(first, early);
  keys->behind = keys->keys;
  hold(first, late);
  EXPECT_EQ(release(first, early).outcome, Freed::kept);
  EXPECT_EQ(decided(), (NameClaim{first, late}));

  hold(second, early);
  EXPECT_EQ(release(first, early).outcome, Freed::released) << "it is another's now";
  EXPECT_EQ(decided(), (NameClaim{second, early}));
}

TEST_F(NameClaimsTest, ANodeWhoseOwnCopyLacksTheClaimStillLetsItGo) {
  hold(first, early);
  keys->behind.emplace();
  EXPECT_EQ(release(first).outcome, Freed::released);
  EXPECT_FALSE(decided());
}

TEST_F(NameClaimsTest, WhatIsNoClaimIsNeitherTakenNorLetGo) {
  keys->hold(key, first);
  EXPECT_EQ(claim(first).outcome, Outcome::unconfirmed);
  EXPECT_EQ(claim(second).outcome, Outcome::unconfirmed);
  EXPECT_EQ(release(first).outcome, Freed::unconfirmed);
  EXPECT_EQ(keys->held(key), first);
}

TEST_F(NameClaimsTest, WhatThisNodeHoldsIsToldWithoutAskingAnother) {
  EXPECT_FALSE(held_here(first, early));
  hold(first, early);
  keys->cut_off = "no_majority";
  EXPECT_TRUE(held_here(first, early));
  EXPECT_FALSE(held_here(first, late)) << "an older claim was taken for this one";
  EXPECT_FALSE(held_here(second, early));
  keys->unreadable = "a disk that will not answer";
  EXPECT_FALSE(held_here(first, early));
  EXPECT_TRUE(keys->reads.empty());
}

TEST_F(NameClaimsTest, NothingToDecideWithAndNoClaimantAreRefused) {
  EXPECT_THROW(NameClaims(nullptr, time), std::invalid_argument);
  EXPECT_THROW(claims.held_here(key, {}, 5s, io.get_executor(), [](bool) {}), std::invalid_argument);
  EXPECT_THROW(claims.claim(key, {}, 5s, io.get_executor(), [](Claimed) {}), std::invalid_argument);
  EXPECT_THROW(claims.release(key, {}, late, 5s, io.get_executor(), [](Released) {}), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::directory
