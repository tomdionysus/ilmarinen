//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// receive-pack's commands (repo/push_command.h; git's builtin/receive-pack.c,
// execute_commands, update; commit-reach.c, in_merge_bases and
// paint_down_to_common; design 4.3, 4.4 and 6.2): a refused pack fails every
// command as "unpacker error"; a new tip held nowhere is "missing necessary
// objects"; HEAD's branch is not deleted; a branch's non-fast-forward is
// refused unless the principal may force, an old or new that is no commit
// "bad ref"; refs/ilmarinen/ is the server's; the rest is one commit, the
// pack first when it holds anything, atomic when asked; report-status (and
// v2, and on side-band) from the commit's outcomes, a stale old value
// "failed to update ref", a commit short of a majority "cluster could not
// confirm the update".

#include <gtest/gtest.h>

#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/protocol/response.h"
#include "ilmarinen/repo/push_command.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectId;
using git::ObjectType;
using protocol::RefCommand;
using protocol::RefResult;

const auto sha1 = git::ObjectFormat::sha1;
const ObjectId null = ObjectId::null(sha1);

RepoId a_repo() {
  RepoId repo;
  repo.bytes.fill(7);
  return repo;
}

// A repository's objects, and what the pack brings.
struct Objects {
  std::map<ObjectId, Looked> held;
  ObjectId tree = add(ObjectType::tree, "");

  ObjectId add(ObjectType type, const std::string& content) {
    const std::vector<uint8_t> bytes(content.begin(), content.end());
    const auto id = git::object_id(sha1, type, bytes);
    held[id] = Looked{type, bytes.size(), bytes};
    return id;
  }

  ObjectId commit(const std::vector<ObjectId>& parents, int64_t date, const std::string& message = "m") {
    std::string content = "tree " + tree.hex() + "\n";
    for (const auto& p : parents) content += "parent " + p.hex() + "\n";
    content += "author A <a@example.com> " + std::to_string(date) + " +0000\n";
    content += "committer C <c@example.com> " + std::to_string(date) + " +0000\n\n" + message + "\n";
    return add(ObjectType::commit, content);
  }

  Presence presence() const {
    return [this](const ObjectId& id) -> std::optional<ObjectType> {
      const auto found = held.find(id);
      if (found == held.end()) return std::nullopt;
      return found->second.type;
    };
  }
};

protocol::PushRequest request(std::vector<RefCommand> commands, std::vector<std::string> capabilities = {"report-status"}) {
  protocol::PushRequest r;
  r.commands = std::move(commands);
  for (auto& c : capabilities) r.capabilities.push_back(protocol::Capability{c, std::nullopt});
  return r;
}

// Answers every read from `objects` until the command asks for nothing.
void answer(const Objects& objects, PushCommand& command, size_t* reads = nullptr) {
  for (int round = 0; round < 100000; ++round) {
    const auto ids = command.requests();
    if (ids.empty()) break;
    for (const auto& id : ids) {
      if (reads) ++*reads;
      const auto found = objects.held.find(id);
      command.supply(id, found == objects.held.end() ? std::nullopt : std::optional<Looked>(found->second));
    }
  }
  EXPECT_TRUE(command.idle());
}

Committed done(size_t operations) {
  Committed c;
  c.result = Committed::Result::done;
  c.outcomes.assign(operations, Outcome::done);
  return c;
}

RefResult ok(const std::string& ref) { return RefResult{ref, std::nullopt, std::nullopt, std::nullopt, std::nullopt, false}; }
RefResult ng(const std::string& ref, const std::string& why) { return RefResult{ref, why, std::nullopt, std::nullopt, std::nullopt, false}; }

std::string report(const std::vector<RefResult>& results, const std::optional<std::string>& unpack = std::nullopt) {
  return protocol::encode_report_status(unpack, results, false);
}

AddPack a_pack() { return AddPack{a_repo(), PackId{}, {}}; }

class PushCommandTest : public ::testing::Test {
 protected:
  Objects o;
  ObjectId c1 = o.commit({}, 1000);
  ObjectId c2 = o.commit({c1}, 2000);
  ObjectId c3 = o.commit({c2}, 3000);
  ObjectId side = o.commit({c1}, 2500, "side");
};

TEST_F(PushCommandTest, AFastForwardIsOneCommitWithThePackFirst) {
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c2, c3, "refs/heads/main"}}), std::nullopt, a_pack(), false, o.presence());
  answer(o, command);
  const auto ops = command.operations();
  ASSERT_EQ(ops.size(), 2u);
  ASSERT_TRUE(std::holds_alternative<AddPack>(ops[0]));
  const auto& update = std::get<UpdateRef>(ops[1]);
  EXPECT_EQ(update.repo, a_repo());
  EXPECT_EQ(update.name, "refs/heads/main");
  EXPECT_EQ(update.old, c2);
  EXPECT_EQ(update.now, c3);
  EXPECT_FALSE(update.force);
  EXPECT_FALSE(command.atomic());
  EXPECT_EQ(command.report(done(2)), report({ok("refs/heads/main")}));
}

TEST_F(PushCommandTest, NoPackMeansNoAddPack) {
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{null, c3, "refs/heads/new"}}), std::nullopt, std::nullopt, false, o.presence());
  answer(o, command);
  const auto ops = command.operations();
  ASSERT_EQ(ops.size(), 1u);
  EXPECT_EQ(std::get<UpdateRef>(ops[0]).old, null);
  EXPECT_EQ(command.report(done(1)), report({ok("refs/heads/new")}));
}

TEST_F(PushCommandTest, ANonFastForwardIsRefusedUnlessThePrincipalMayForce) {
  {
    PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c3, side, "refs/heads/main"}}), std::nullopt, a_pack(), false, o.presence());
    answer(o, command);
    EXPECT_TRUE(command.operations().empty());
    EXPECT_EQ(command.report(std::nullopt), report({ng("refs/heads/main", "non-fast-forward")}));
  }
  {
    PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c3, side, "refs/heads/main"}}), std::nullopt, a_pack(), true, o.presence());
    answer(o, command);
    const auto ops = command.operations();
    ASSERT_EQ(ops.size(), 2u);
    // The compare-and-swap stays: --force still names the old value.
    EXPECT_FALSE(std::get<UpdateRef>(ops[1]).force);
    EXPECT_EQ(command.report(done(2)), report({ok("refs/heads/main")}));
  }
}

TEST_F(PushCommandTest, OnlyBranchesAreCheckedForFastForward) {
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c3, side, "refs/tags/v1"}}), std::nullopt, std::nullopt, false, o.presence());
  answer(o, command);
  EXPECT_EQ(command.operations().size(), 1u);
}

TEST_F(PushCommandTest, AMergeOfTheOldTipIsAFastForward) {
  const auto merge = o.commit({side, c3}, 4000, "merge");
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c3, merge, "refs/heads/main"}}), std::nullopt, a_pack(), false, o.presence());
  answer(o, command);
  EXPECT_EQ(command.operations().size(), 2u);
}

TEST_F(PushCommandTest, AnAncestorDatedAfterItsChildIsStillFound) {
  // Clock skew: the old tip is dated after the commit that follows it.
  const auto skewed = o.commit({c3}, 9000, "skewed");
  const auto child = o.commit({skewed}, 5000, "child");
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{skewed, child, "refs/heads/main"}}), std::nullopt, std::nullopt, false, o.presence());
  answer(o, command);
  EXPECT_EQ(command.operations().size(), 1u);
}

TEST_F(PushCommandTest, TheAncestryWalkIsTheSizeOfTheDivergence) {
  // A long history below both sides: the walk stops where they meet.
  ObjectId tip = c1;
  for (int i = 0; i < 200; ++i) tip = o.commit({tip}, 10000 + i);
  const auto base = tip;
  const auto ours = o.commit({base}, 20000, "ours");
  const auto theirs = o.commit({base}, 20001, "theirs");
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{ours, theirs, "refs/heads/main"}}), std::nullopt, std::nullopt, false, o.presence());
  size_t reads = 0;
  answer(o, command, &reads);
  EXPECT_LT(reads, 20u);
  EXPECT_EQ(command.report(std::nullopt), report({ng("refs/heads/main", "non-fast-forward")}));
}

TEST_F(PushCommandTest, AWalkPastItsBoundIsRefused) {
  ObjectId tip = c3;
  for (int i = 0; i < 50; ++i) tip = o.commit({tip}, 10000 + i);
  PushCommandLimits limits;
  limits.max_visits = 10;
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c1, tip, "refs/heads/main"}}), std::nullopt, std::nullopt, false, o.presence(), limits);
  answer(o, command);
  EXPECT_EQ(command.report(std::nullopt), report({ng("refs/heads/main", "fast-forward check past its bound")}));
}

TEST_F(PushCommandTest, AnOldOrNewThatIsNoCommitIsABadRef) {
  const auto blob = o.add(ObjectType::blob, "x");
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c3, blob, "refs/heads/main"}, {blob, c3, "refs/heads/other"}}), std::nullopt, std::nullopt,
                      false, o.presence());
  answer(o, command);
  EXPECT_TRUE(command.operations().empty());
  EXPECT_EQ(command.report(std::nullopt), report({ng("refs/heads/main", "bad ref"), ng("refs/heads/other", "bad ref")}));
}

TEST_F(PushCommandTest, ANewTipHeldNowhereIsMissingObjects) {
  Objects elsewhere;
  const auto absent = elsewhere.commit({}, 1);
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{null, absent, "refs/heads/x"}, {null, c3, "refs/heads/y"}}), std::nullopt, std::nullopt,
                      false, o.presence());
  answer(o, command);
  const auto ops = command.operations();
  ASSERT_EQ(ops.size(), 1u);
  EXPECT_EQ(std::get<UpdateRef>(ops[0]).name, "refs/heads/y");
  EXPECT_EQ(command.report(done(1)), report({ng("refs/heads/x", "missing necessary objects"), ok("refs/heads/y")}));
}

// What is not held may be in a pack every node has lost: the reason says so,
// where git's own words would be wrong of the push.
TEST_F(PushCommandTest, WhatALostPackMayHoldIsReportedWithThePack) {
  const std::string lost = "the repository has lost pack 12ab";
  const std::string unchecked = "the fast-forward check needs a commit not held: " + lost;
  Objects elsewhere;
  const auto absent = elsewhere.commit({}, 1);
  const auto on_absent = o.commit({absent}, 4000);
  PushCommand command(sha1, a_repo(), "refs/heads/main",
                      request({{null, absent, "refs/heads/tip"}, {absent, c3, "refs/heads/old"}, {c1, on_absent, "refs/heads/parent"}}), std::nullopt,
                      std::nullopt, false, o.presence(), {}, lost);
  answer(o, command);
  EXPECT_TRUE(command.operations().empty());
  EXPECT_EQ(command.report(std::nullopt),
            report({ng("refs/heads/tip", "missing necessary objects: " + lost), ng("refs/heads/old", unchecked), ng("refs/heads/parent", unchecked)}));
}

// A lost pack excuses nothing the objects held already answer.
TEST_F(PushCommandTest, WithAPackLostAnAnswerTheObjectsHeldGiveIsGitsOwn) {
  const auto blob = o.add(ObjectType::blob, "x");
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c3, side, "refs/heads/main"}, {c3, blob, "refs/heads/other"}}), std::nullopt, std::nullopt,
                      false, o.presence(), {}, "the repository has lost pack 12ab");
  answer(o, command);
  EXPECT_TRUE(command.operations().empty());
  EXPECT_EQ(command.report(std::nullopt), report({ng("refs/heads/main", "non-fast-forward"), ng("refs/heads/other", "bad ref")}));
}

TEST_F(PushCommandTest, HeadsBranchIsNotDeleted) {
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c3, null, "refs/heads/main"}, {c3, null, "refs/heads/old"}}), std::nullopt, std::nullopt,
                      true, o.presence());
  answer(o, command);
  const auto ops = command.operations();
  ASSERT_EQ(ops.size(), 1u);
  const auto& deletion = std::get<UpdateRef>(ops[0]);
  EXPECT_EQ(deletion.name, "refs/heads/old");
  EXPECT_EQ(deletion.now, null);
  EXPECT_EQ(command.report(done(1)), report({ng("refs/heads/main", "deletion of the current branch prohibited"), ok("refs/heads/old")}));
}

TEST_F(PushCommandTest, TheServersRefsAreRefused) {
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{null, c3, "refs/ilmarinen/conflicts/refs/heads/main/0"}}), std::nullopt, std::nullopt, true,
                      o.presence());
  answer(o, command);
  EXPECT_TRUE(command.operations().empty());
  EXPECT_EQ(command.report(std::nullopt), report({ng("refs/ilmarinen/conflicts/refs/heads/main/0", "refs/ilmarinen/ is reserved")}));
}

TEST_F(PushCommandTest, ARefusedPackFailsEveryCommandAndCommitsNothing) {
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c2, c3, "refs/heads/main"}, {null, c3, "refs/heads/b"}}), std::string("missing tree 1234"),
                      std::nullopt, false, o.presence());
  answer(o, command);
  EXPECT_TRUE(command.operations().empty());
  EXPECT_EQ(command.report(std::nullopt),
            report({ng("refs/heads/main", "unpacker error"), ng("refs/heads/b", "unpacker error")}, std::string("missing tree 1234")));
}

TEST_F(PushCommandTest, AtomicRefusesAllWhenOneCommandFailsItsCheck) {
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c3, side, "refs/heads/main"}, {null, c3, "refs/heads/b"}}, {"report-status", "atomic"}),
                      std::nullopt, a_pack(), false, o.presence());
  answer(o, command);
  EXPECT_TRUE(command.atomic());
  EXPECT_TRUE(command.operations().empty());
  EXPECT_EQ(command.report(std::nullopt), report({ng("refs/heads/main", "non-fast-forward"), ng("refs/heads/b", "atomic push failure")}));
}

TEST_F(PushCommandTest, AStaleOldValueFailsThatRef) {
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c2, c3, "refs/heads/main"}, {null, c3, "refs/heads/b"}}), std::nullopt, a_pack(), false,
                      o.presence());
  answer(o, command);
  ASSERT_EQ(command.operations().size(), 3u);
  Committed c = done(3);
  c.outcomes[1] = Outcome::stale;
  EXPECT_EQ(command.report(c), report({ng("refs/heads/main", "failed to update ref"), ok("refs/heads/b")}));
}

TEST_F(PushCommandTest, AnAtomicCommitRefusedFailsEveryRef) {
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c2, c3, "refs/heads/main"}, {null, c3, "refs/heads/b"}}, {"report-status", "atomic"}),
                      std::nullopt, a_pack(), false, o.presence());
  answer(o, command);
  Committed c;
  c.result = Committed::Result::refused;
  c.outcomes = {Outcome::done, Outcome::done, Outcome::stale};
  EXPECT_EQ(command.report(c), report({ng("refs/heads/main", "atomic transaction failed"), ng("refs/heads/b", "failed to update ref")}));
}

TEST_F(PushCommandTest, ACommitShortOfAMajorityIsUnconfirmed) {
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c2, c3, "refs/heads/main"}, {null, c3, "refs/heads/b"}}), std::nullopt, a_pack(), false,
                      o.presence());
  answer(o, command);
  Committed c;
  c.result = Committed::Result::failed;
  c.why = "short of a majority";
  const std::string why = "cluster could not confirm the update";
  EXPECT_EQ(command.report(c), report({ng("refs/heads/main", why), ng("refs/heads/b", why)}));
}

TEST_F(PushCommandTest, TheReportIsV2AndOnSideBandWhenAsked) {
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c2, c3, "refs/heads/main"}}, {"report-status-v2", "side-band-64k"}), std::nullopt,
                      std::nullopt, false, o.presence());
  answer(o, command);
  const auto inner = protocol::encode_report_status(std::nullopt, {ok("refs/heads/main")}, true);
  const auto expected =
      protocol::encode_sideband(protocol::Band::data, std::span(reinterpret_cast<const uint8_t*>(inner.data()), inner.size())) + protocol::encode_flush();
  EXPECT_EQ(command.report(done(1)), expected);
}

TEST_F(PushCommandTest, NoReportWhenNoneWasAsked) {
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c2, c3, "refs/heads/main"}}, {}), std::nullopt, std::nullopt, false, o.presence());
  answer(o, command);
  EXPECT_EQ(command.report(done(1)), "");
}

TEST_F(PushCommandTest, OperationsBeforeTheChecksAreALogicError) {
  PushCommand command(sha1, a_repo(), "refs/heads/main", request({{c2, c3, "refs/heads/main"}}), std::nullopt, std::nullopt, false, o.presence());
  ASSERT_FALSE(command.idle());
  EXPECT_THROW(command.operations(), std::logic_error);
  EXPECT_THROW(command.supply(side, std::nullopt), std::logic_error);
}

}  // namespace
}  // namespace ilmarinen::repo
