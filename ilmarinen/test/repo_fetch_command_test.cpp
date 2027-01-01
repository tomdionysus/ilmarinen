//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// upload-pack's fetch command over a stored repository (repo/fetch_command.h;
// gitprotocol-v2, "fetch", "Response"): with "done", the packfile section at
// once; while negotiating, "acknowledgments" with ACK for each common object
// or NAK, then "ready" and the pack in the same response, or a flush and
// nothing more under wait-for-done; "shallow-info" for a shallow fetch;
// "wanted-refs" for want-ref; the pack on side-band 1, a pack git reads; a
// ref the request names that is not there refused. "include-tag" (git's
// pack-objects --include-tag, add_ref_tag and add_tag_chain): a tag ref's
// annotated tag, and the tags it names through, sent when what it peels to is
// in the pack. git's progress on band 2 unless no-progress, with "packfile"
// sent before the walk when no shallow-info has to come first. With the
// reachability index (design, section 4.5), a fetch it can answer sends
// what the wants reach less what the haves reach and reads nothing the
// client has; one it cannot answer walks, with the same answer. An index built
// before the last pushes changes no answer: what it lacks is wanted, had,
// common and counted to ready as with none.

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/repo/fetch_command.h"
#include "ilmarinen/repo/object_reader.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectFormat;
using git::ObjectId;
using git::ObjectType;

const auto sha1 = ObjectFormat::sha1;

using Repository = testing::StoredRepository;

struct Response {
  std::vector<std::string> lines;  // every text line before the pack, "<delim>" and "<flush>" marked
  std::vector<uint8_t> pack;
  std::vector<std::string> progress;  // each band-2 packet's text
  bool ended = false;                 // the final flush after the pack
};

Response parse(const std::string& bytes) {
  Response out;
  protocol::PktLineReader reader;
  reader.feed(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
  bool in_pack = false;
  while (auto packet = reader.next()) {
    if (packet->kind == protocol::PacketKind::flush) {
      if (in_pack) out.ended = true;
      out.lines.push_back("<flush>");
      continue;
    }
    if (packet->kind == protocol::PacketKind::delim) {
      out.lines.push_back("<delim>");
      continue;
    }
    if (in_pack) {
      if (packet->payload[0] == 2) {
        out.progress.emplace_back(packet->payload.begin() + 1, packet->payload.end());
        continue;
      }
      EXPECT_EQ(packet->payload[0], 1) << "band";
      out.pack.insert(out.pack.end(), packet->payload.begin() + 1, packet->payload.end());
      continue;
    }
    out.lines.emplace_back(packet->text());
    if (packet->text() == "packfile") in_pack = true;
  }
  return out;
}

std::set<ObjectId> ids_in(const std::vector<uint8_t>& pack) {
  git::PackScanner scanner(sha1, {});
  std::vector<git::PackEntry> entries;
  scanner.feed(pack, entries);
  scanner.finish();
  std::set<ObjectId> out;
  for (const auto& object : git::resolve_deltas(sha1, entries, git::memory_reader(pack, sha1, 1 << 20), {}, {}).objects) out.insert(object.id);
  return out;
}

struct Run {
  std::string bytes;
  Response response;
};

Run fetch(Repository& r, const std::vector<std::string>& arguments, const std::map<std::string, ObjectId>& refs = {}, const std::vector<ObjectId>& tags = {},
          std::shared_ptr<const ReachView> reach = {}, const std::vector<uint8_t>* served = nullptr) {
  const auto& bytes = served ? *served : r.pack;
  Run out;
  const auto parsed = protocol::parse_fetch(sha1, arguments);
  const RefResolver resolve = [&](const std::string& ref) -> std::optional<ObjectId> {
    const auto found = refs.find(ref);
    if (found == refs.end()) return std::nullopt;
    return found->second;
  };
  const auto locator = r.locator();
  FetchCommand command(sha1, parsed, resolve, tags, locator, r.packs(), [&](std::string_view b) { out.bytes.append(b); }, {}, std::move(reach));
  for (int round = 0; round < 10000 && !command.finished(); ++round) {
    const auto ranges = command.requests();
    if (ranges.empty()) break;
    for (const auto& range : ranges) command.supply(range, std::span<const uint8_t>(bytes).subspan(range.offset, range.length));
  }
  EXPECT_TRUE(command.finished());
  out.response = parse(out.bytes);
  return out;
}

TEST(FetchCommandTest, ACloneWithDoneGetsThePackAtOnce) {
  Repository r;
  const auto run = fetch(r, {"want " + r.c3.hex(), "done", "ofs-delta"});
  ASSERT_FALSE(run.response.lines.empty());
  EXPECT_EQ(run.response.lines[0], "packfile");
  EXPECT_TRUE(run.response.ended);
  EXPECT_EQ(ids_in(run.response.pack), (std::set<ObjectId>{r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3}));
}

TEST(FetchCommandTest, ACommonHaveIsAcknowledgedReadyAndLeftOut) {
  Repository r;
  const auto run = fetch(r, {"want " + r.c3.hex(), "have " + r.c2.hex()});
  const std::vector<std::string> head(run.response.lines.begin(), run.response.lines.begin() + 5);
  EXPECT_EQ(head, (std::vector<std::string>{"acknowledgments", "ACK " + r.c2.hex(), "ready", "<delim>", "packfile"}));
  EXPECT_EQ(ids_in(run.response.pack), (std::set<ObjectId>{r.c3, r.t3, r.blob3}));
}

// git's ok_to_give_up: ready only when every wanted commit reaches what the
// client has (its haves and their parents) through commits no older than its
// oldest have.
TEST(FetchCommandTest, ReadyWhenEveryWantReachesWhatTheClientHas) {
  Repository r;
  // A tag on c3, peeled to it: c3's parent c2 is had.
  auto run = fetch(r, {"want " + r.tag.hex(), "have " + r.c2.hex()});
  ASSERT_GE(run.response.lines.size(), 3u);
  EXPECT_EQ(run.response.lines[2], "ready");
  // c2 is a parent of the had c3, so the client is taken to hold it.
  run = fetch(r, {"want " + r.c2.hex(), "have " + r.c3.hex()});
  ASSERT_GE(run.response.lines.size(), 3u);
  EXPECT_EQ(run.response.lines[2], "ready");
}

TEST(FetchCommandTest, AWantThatReachesNothingTheClientHasIsNotReady) {
  Repository r;
  // The orphan branch shares nothing with c2: the client should go on.
  const auto run = fetch(r, {"want " + r.c3.hex(), "want " + r.orphan.hex(), "have " + r.c2.hex()});
  EXPECT_EQ(run.response.lines, (std::vector<std::string>{"acknowledgments", "ACK " + r.c2.hex(), "<flush>"}));
  EXPECT_TRUE(run.response.pack.empty());
}

TEST(FetchCommandTest, AWantReachedOnlyThroughACommitOlderThanTheOldestHaveIsNotReady) {
  Repository r;
  // late reaches c2 (had, so its parent c1 is too) only through old, dated
  // before c2, the oldest have: git does not look past it.
  const auto run = fetch(r, {"want " + r.late.hex(), "have " + r.c3.hex()});
  EXPECT_EQ(run.response.lines, (std::vector<std::string>{"acknowledgments", "ACK " + r.c3.hex(), "<flush>"}));
}

TEST(FetchCommandTest, NothingInCommonIsANakAndTheClientGoesOn) {
  Repository r;
  const auto stranger = git::object_id(sha1, ObjectType::blob, std::vector<uint8_t>{'x'});
  const auto run = fetch(r, {"want " + r.c3.hex(), "have " + stranger.hex()});
  EXPECT_EQ(run.response.lines, (std::vector<std::string>{"acknowledgments", "NAK", "<flush>"}));
  EXPECT_TRUE(run.response.pack.empty());
}

TEST(FetchCommandTest, WaitForDoneIsNeverReady) {
  Repository r;
  const auto run = fetch(r, {"want " + r.c3.hex(), "have " + r.c2.hex(), "wait-for-done"});
  EXPECT_EQ(run.response.lines, (std::vector<std::string>{"acknowledgments", "ACK " + r.c2.hex(), "<flush>"}));
}

TEST(FetchCommandTest, AShallowFetchSaysWhereTheClientIsNowShallow) {
  Repository r;
  const auto run = fetch(r, {"want " + r.c3.hex(), "deepen 1", "done"});
  const std::vector<std::string> head(run.response.lines.begin(), run.response.lines.begin() + 4);
  EXPECT_EQ(head, (std::vector<std::string>{"shallow-info", "shallow " + r.c3.hex(), "<delim>", "packfile"}));
  EXPECT_EQ(ids_in(run.response.pack), (std::set<ObjectId>{r.c3, r.t3, r.blob1, r.blob2, r.blob3}));
}

// git's progress on band 2 inside the packfile section: the enumeration,
// the count to 100%, then "Total"; none with no-progress.
TEST(FetchCommandTest, ProgressGoesOnBandTwoUnlessTheClientSaysNoProgress) {
  Repository r;
  const auto run = fetch(r, {"want " + r.c3.hex(), "done", "ofs-delta"});
  ASSERT_GE(run.response.progress.size(), 3u);
  EXPECT_EQ(run.response.progress.front(), "Enumerating objects: 9, done.\n");
  EXPECT_NE(std::find(run.response.progress.begin(), run.response.progress.end(), "Counting objects: 100% (9/9), done.\n"), run.response.progress.end());
  EXPECT_EQ(run.response.progress.back().rfind("Total 9 (delta ", 0), 0u) << run.response.progress.back();
  EXPECT_EQ(run.response.progress.back().back(), '\n');
  EXPECT_EQ(ids_in(run.response.pack).size(), 9u);

  const auto quiet = fetch(r, {"want " + r.c3.hex(), "done", "ofs-delta", "no-progress"});
  EXPECT_TRUE(quiet.response.progress.empty());
  EXPECT_EQ(quiet.response.pack, run.response.pack);
}

// git's upload-pack sends "packfile" before pack-objects walks, so the walk's
// progress has its band; shallow-info, which only the walk answers, holds it
// back until the walk ends.
TEST(FetchCommandTest, PackfileGoesBeforeTheWalkUnlessShallowInfoMustComeFirst) {
  Repository r;
  const auto locator = r.locator();
  const RefResolver none = [](const std::string&) -> std::optional<ObjectId> { return std::nullopt; };
  const auto before_any_read = [&](const std::vector<std::string>& arguments) {
    std::string bytes;
    FetchCommand command(sha1, protocol::parse_fetch(sha1, arguments), none, {}, locator, r.packs(), [&](std::string_view b) { bytes.append(b); });
    EXPECT_FALSE(command.requests().empty());
    return std::make_pair(parse(bytes).lines, command.pack_started());
  };
  const auto [lines, started] = before_any_read({"want " + r.c3.hex(), "done"});
  EXPECT_EQ(lines, (std::vector<std::string>{"packfile"}));
  EXPECT_TRUE(started);
  const auto [shallow_lines, shallow_started] = before_any_read({"want " + r.c3.hex(), "deepen 1", "done"});
  EXPECT_TRUE(shallow_lines.empty());
  EXPECT_FALSE(shallow_started);
}

TEST(FetchCommandTest, AWantRefIsResolvedAndNamedBack) {
  Repository r;
  const auto run = fetch(r, {"want-ref refs/heads/main", "done"}, {{"refs/heads/main", r.c1}});
  const std::vector<std::string> head(run.response.lines.begin(), run.response.lines.begin() + 4);
  EXPECT_EQ(head, (std::vector<std::string>{"wanted-refs", r.c1.hex() + " refs/heads/main", "<delim>", "packfile"}));
  EXPECT_EQ(ids_in(run.response.pack), (std::set<ObjectId>{r.c1, r.t1, r.blob1}));
}

TEST(FetchCommandTest, IncludeTagSendsATagWhoseTargetIsSent) {
  Repository r;
  const auto with = fetch(r, {"want " + r.c3.hex(), "done", "include-tag"}, {}, {r.tag});
  EXPECT_EQ(ids_in(with.response.pack), (std::set<ObjectId>{r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3, r.tag}));
  // Not asked for, not sent.
  const auto without = fetch(r, {"want " + r.c3.hex(), "done"}, {}, {r.tag});
  EXPECT_EQ(ids_in(without.response.pack).count(r.tag), 0u);
}

TEST(FetchCommandTest, IncludeTagLeavesATagWhoseTargetIsNotSent) {
  Repository r;
  // c3 is the client's: the tag on it stays behind, as git's leaves it.
  const auto run = fetch(r, {"want " + r.orphan.hex(), "have " + r.c3.hex(), "done", "include-tag"}, {}, {r.tag, r.tag2});
  const auto sent = ids_in(run.response.pack);
  EXPECT_EQ(sent.count(r.orphan), 1u);
  EXPECT_EQ(sent.count(r.tag), 0u);
  EXPECT_EQ(sent.count(r.tag2), 0u);
}

// git marks uninteresting only the trees of the sent commits' uninteresting
// parents (mark_edges_uninteresting, sparse or not): an orphan has none, so a
// file it shares with a have is sent again, as git 2.56's pack-objects sends it.
TEST(FetchCommandTest, AnOrphanWantSendsWhatItSharesWithAnUnrelatedHaveAsGitDoes) {
  Repository r;
  const auto run = fetch(r, {"want " + r.orphan.hex(), "have " + r.c3.hex(), "done"});
  EXPECT_EQ(ids_in(run.response.pack), (std::set<ObjectId>{r.orphan, r.t1, r.blob1}));
}

TEST(FetchCommandTest, IncludeTagSendsTheChainOfTagsANestedTagNamesThrough) {
  Repository r;
  // tag2 names tag, which names c3: both go with c3, the inner one from the outer ref alone.
  const auto run = fetch(r, {"want " + r.c3.hex(), "have " + r.c2.hex(), "done", "include-tag"}, {}, {r.tag2});
  EXPECT_EQ(ids_in(run.response.pack), (std::set<ObjectId>{r.c3, r.t3, r.blob3, r.tag, r.tag2}));
}

TEST(FetchCommandTest, WhatCannotBeAnsweredIsRefused) {
  Repository r;
  const auto locator = r.locator();
  const RefResolver none = [](const std::string&) -> std::optional<ObjectId> { return std::nullopt; };
  const auto sink = [](std::string_view) {};
  // A want-ref that is not there.
  EXPECT_THROW(FetchCommand(sha1, protocol::parse_fetch(sha1, {"want-ref refs/heads/gone", "done"}), none, {}, locator, r.packs(), sink),
               protocol::ProtocolError);
  // A deepen-not that is not there.
  EXPECT_THROW(FetchCommand(sha1, protocol::parse_fetch(sha1, {"want " + r.c3.hex(), "deepen-not refs/tags/gone", "done"}), none, {}, locator, r.packs(), sink),
               protocol::ProtocolError);
  // A want the repository does not hold.
  const auto stranger = git::object_id(sha1, ObjectType::commit, std::vector<uint8_t>{'x'});
  EXPECT_THROW(
      {
        FetchCommand command(sha1, protocol::parse_fetch(sha1, {"want " + stranger.hex(), "done"}), none, {}, locator, r.packs(), sink);
        for (int i = 0; i < 100 && !command.finished(); ++i) {
          const auto ranges = command.requests();
          if (ranges.empty()) break;
          for (const auto& range : ranges) command.supply(range, std::span<const uint8_t>(r.pack).subspan(range.offset, range.length));
        }
      },
      WalkError);
}

TEST(FetchCommandTest, AFetchTheIndexAnswersReadsNothingTheClientHas) {
  Repository r;
  const auto reach = r.reach();
  // The trees and blobs c3 reaches are unreadable: the walk, which reads
  // the have's trees to leave them out, fails.
  const std::vector<ObjectId> unreadable{r.t1, r.t2, r.t3, r.blob1, r.blob2, r.blob3};
  const auto damaged = r.without(unreadable);
  const std::vector<std::string> arguments{"want " + r.late.hex(), "have " + r.c3.hex(), "done", "ofs-delta"};
  try {
    fetch(r, arguments, {}, {}, nullptr, &damaged);
    ADD_FAILURE() << "the walk did not fail, though the have's trees are unreadable";
  } catch (const StoredPackError& error) {
    EXPECT_TRUE(r.names_entry_of(error.what(), unreadable)) << error.what();
  }
  const auto run = fetch(r, arguments, {}, {}, reach, &damaged);
  EXPECT_EQ(run.response.lines[0], "packfile");
  EXPECT_TRUE(run.response.ended);
  EXPECT_EQ(ids_in(run.response.pack), (std::set<ObjectId>{r.late, r.old}));
}

TEST(FetchCommandTest, WithTheIndexEachFetchSendsWhatTheWantsReachLessWhatTheHavesReach) {
  Repository r;
  const auto reach = r.reach();
  const auto clone = fetch(r, {"want " + r.c3.hex(), "want " + r.orphan.hex(), "done", "ofs-delta"}, {}, {}, reach);
  EXPECT_EQ(ids_in(clone.response.pack), (std::set<ObjectId>{r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3, r.orphan}));
  // Negotiated: ready as without the index, the pack the same.
  const auto negotiated = fetch(r, {"want " + r.c3.hex(), "have " + r.c2.hex()}, {}, {}, reach);
  const std::vector<std::string> head(negotiated.response.lines.begin(), negotiated.response.lines.begin() + 5);
  EXPECT_EQ(head, (std::vector<std::string>{"acknowledgments", "ACK " + r.c2.hex(), "ready", "<delim>", "packfile"}));
  EXPECT_EQ(ids_in(negotiated.response.pack), (std::set<ObjectId>{r.c3, r.t3, r.blob3}));
  // Include-tag still adds the tags of what is sent.
  const auto tagged = fetch(r, {"want " + r.c3.hex(), "have " + r.c2.hex(), "done", "include-tag"}, {}, {r.tag, r.tag2}, reach);
  EXPECT_EQ(ids_in(tagged.response.pack), (std::set<ObjectId>{r.c3, r.t3, r.blob3, r.tag, r.tag2}));
  // blob:none leaves the blobs.
  const auto partial = fetch(r, {"want " + r.c3.hex(), "done", "filter blob:none"}, {}, {}, reach);
  EXPECT_EQ(ids_in(partial.response.pack), (std::set<ObjectId>{r.t1, r.t2, r.t3, r.c1, r.c2, r.c3}));
}

TEST(FetchCommandTest, AFetchTheIndexCannotAnswerWalksWithTheSameAnswer) {
  Repository r;
  const auto reach = r.reach();
  // `old` has no bitmap; a shallow fetch and a tree filter walk.
  for (const auto& arguments : std::vector<std::vector<std::string>>{
           {"want " + r.old.hex(), "have " + r.c1.hex(), "done", "ofs-delta"},
           {"want " + r.c3.hex(), "deepen 1", "done"},
           {"want " + r.c3.hex(), "done", "filter tree:0"},
       }) {
    const auto with = fetch(r, arguments, {}, {}, reach);
    const auto without = fetch(r, arguments);
    EXPECT_EQ(with.response.lines, without.response.lines);
    EXPECT_EQ(ids_in(with.response.pack), ids_in(without.response.pack));
  }
}

// The client is ahead of the index on main and asks for an older branch: it
// holds all below c3, so it lacks one commit.
TEST(FetchCommandTest, AHaveNewerThanTheIndexLeavesOutAllItReaches) {
  Repository r;
  const auto run = fetch(r, {"want " + r.old.hex(), "have " + r.c3.hex(), "done", "ofs-delta"}, {}, {}, r.stale_reach());
  EXPECT_TRUE(run.response.ended);
  EXPECT_EQ(ids_in(run.response.pack), (std::set<ObjectId>{r.old}));
}

TEST(FetchCommandTest, AHaveNewerThanTheIndexIsCommonAndCountsToReady) {
  Repository r;
  const auto run = fetch(r, {"want " + r.c2.hex(), "have " + r.c3.hex()}, {}, {}, r.stale_reach());
  ASSERT_GE(run.response.lines.size(), 3u);
  EXPECT_EQ(run.response.lines[1], "ACK " + r.c3.hex());
  EXPECT_EQ(run.response.lines[2], "ready");
  EXPECT_TRUE(ids_in(run.response.pack).empty());
}

// A have nobody here holds says nothing, and does not cost the index's answer:
// the trees the want reaches are unreadable, so a walk would fail.
TEST(FetchCommandTest, AHaveTheRepositoryLacksLeavesTheIndexToAnswer) {
  Repository r;
  const auto stranger = git::object_id(sha1, ObjectType::commit, std::vector<uint8_t>{'x'});
  const auto damaged = r.without({r.t1, r.t2, r.t3, r.blob1, r.blob2, r.blob3});
  const auto run = fetch(r, {"want " + r.late.hex(), "have " + stranger.hex(), "have " + r.c3.hex(), "done", "ofs-delta"}, {}, {}, r.reach(), &damaged);
  EXPECT_EQ(ids_in(run.response.pack), (std::set<ObjectId>{r.late, r.old}));
}

TEST(FetchCommandTest, AnIndexBehindThePacksChangesNoAnswer) {
  Repository r;
  const auto stale = r.stale_reach();
  for (const auto& arguments : std::vector<std::vector<std::string>>{
           {"want " + r.c3.hex(), "want " + r.late.hex(), "want " + r.orphan.hex(), "want " + r.tag2.hex(), "done", "ofs-delta"},
           {"want " + r.c3.hex(), "have " + r.c2.hex()},
           {"want " + r.late.hex(), "have " + r.c3.hex(), "done"},
           {"want " + r.orphan.hex(), "have " + r.c3.hex(), "done"},
           {"want " + r.tag2.hex(), "have " + r.old.hex(), "done"},
           {"want " + r.c3.hex(), "done", "filter blob:none"},
           {"want " + r.c3.hex(), "deepen 1", "done"},
       }) {
    const auto with = fetch(r, arguments, {}, {}, stale);
    const auto without = fetch(r, arguments);
    EXPECT_EQ(with.response.lines, without.response.lines) << arguments[0];
    EXPECT_EQ(ids_in(with.response.pack), ids_in(without.response.pack)) << arguments[0];
  }
}

}  // namespace
}  // namespace ilmarinen::repo
