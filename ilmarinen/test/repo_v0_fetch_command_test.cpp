//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// upload-pack's v0 exchange over a stored repository (repo/v0_fetch_command.h;
// gitprotocol-pack, "Packfile Negotiation"; git's upload-pack.c,
// receive_needs, get_common_commits, check_non_tip), each answer as git
// 2.56's `upload-pack --stateless-rpc` gives it for the same request: "ACK
// <id> common" and "ACK <id> ready" with multi_ack_detailed, a ready only
// when every have was held or after one that was not, "NAK", the final "ACK
// <id>" with no-done or done; "ACK <id>" while have_obj holds one object
// without multi_ack; shallow and unshallow lines without an LF, then a flush;
// a want neither advertised nor reachable from what is, refused; the pack on
// side-band 1 and a flush, or raw; git's progress on band 2 with side-band
// unless no-progress. With the reachability index (design, section 4.5),
// the pack is what the wants reach less what the haves reach, a bitmapped
// have's trees and blobs unread; without it, the walk's pack, which may
// hold more of what the client has. Over a stateful connection (SSH), git's
// get_common_commits without --stateless-rpc: the needs answered first, then
// each round of haves at its flush, its state kept from round to round.

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/repo/v0_fetch_command.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectId;
using git::ObjectType;

const auto sha1 = git::ObjectFormat::sha1;

using Repository = testing::StoredRepository;

struct Response {
  // Every packet before the pack as sent, LF included; "<flush>" marked.
  std::vector<std::string> lines;
  std::vector<uint8_t> pack;
  std::vector<std::string> progress;  // each band-2 packet's text
  bool sideband = false;
  bool ended = false;  // a flush after a side-band pack
};

Response parse(const std::string& bytes) {
  Response out;
  size_t at = 0;
  while (at < bytes.size()) {
    if (bytes.compare(at, 4, "PACK") == 0) {
      out.pack.assign(bytes.begin() + static_cast<ptrdiff_t>(at), bytes.end());
      break;
    }
    const size_t length = std::stoul(bytes.substr(at, 4), nullptr, 16);
    if (length == 0) {
      if (!out.pack.empty()) out.ended = true;
      out.lines.push_back("<flush>");
      at += 4;
      continue;
    }
    const std::string payload = bytes.substr(at + 4, length - 4);
    at += length;
    if (payload[0] == '\1') {
      out.sideband = true;
      out.pack.insert(out.pack.end(), payload.begin() + 1, payload.end());
      continue;
    }
    if (payload[0] == '\2') {
      out.progress.push_back(payload.substr(1));
      continue;
    }
    out.lines.push_back(payload);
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

const ObjectId stranger = git::object_id(sha1, ObjectType::commit, std::vector<uint8_t>{'x'});

struct Exchange {
  std::vector<std::string> needs;  // the want and need lines
  std::vector<std::string> haves;  // have lines, and "done" last for done
};

Response fetch(Repository& r, const Exchange& exchange, const std::vector<ObjectId>& tags = {}, std::shared_ptr<const ReachView> reach = {},
               const std::vector<uint8_t>* served = nullptr) {
  protocol::V0Capabilities advertised;
  advertised.agent = "ilmarinen/test";
  advertised.stateless = true;
  protocol::UploadRequestReader reader(advertised);
  std::optional<protocol::UploadRequest> request;
  const auto add = [&](protocol::Packet packet) {
    if (auto whole = reader.add(packet)) request = std::move(whole);
  };
  const auto data = [](const std::string& line) {
    const std::string text = line + "\n";
    return protocol::Packet{protocol::PacketKind::data, std::vector<uint8_t>(text.begin(), text.end())};
  };
  for (const auto& line : exchange.needs) add(data(line));
  add(protocol::Packet{protocol::PacketKind::flush, {}});
  for (const auto& line : exchange.haves) add(data(line));
  add(protocol::Packet{protocol::PacketKind::flush, {}});
  EXPECT_TRUE(request.has_value());
  // main at c3, the orphan branch, and the two tags; old and late are not advertised.
  const std::vector<ObjectId> refs = {r.c3, r.orphan, r.tag, r.tag2};
  const RefResolver resolve = [&](const std::string& name) -> std::optional<ObjectId> {
    if (name == "refs/heads/main") return r.c3;
    return std::nullopt;
  };
  std::string bytes;
  const auto locator = r.locator();
  V0FetchCommand command(sha1, *request, resolve, refs, tags, locator, r.packs(), [&](std::string_view b) { bytes.append(b); }, {}, std::move(reach));
  if (served) {
    for (int round = 0; round < 10000 && !command.finished(); ++round) {
      const auto ranges = command.requests();
      if (ranges.empty()) break;
      for (const auto& range : ranges) command.supply(range, std::span<const uint8_t>(*served).subspan(range.offset, range.length));
    }
  } else {
    r.run(command);
  }
  EXPECT_TRUE(command.finished());
  return parse(bytes);
}

std::string want(const ObjectId& id, const std::string& capabilities = "") { return "want " + id.hex() + (capabilities.empty() ? "" : " " + capabilities); }
std::string have(const ObjectId& id) { return "have " + id.hex(); }
std::string ack(const ObjectId& id, const std::string& status = "") { return "ACK " + id.hex() + (status.empty() ? "" : " " + status) + "\n"; }

const std::string detailed = "multi_ack_detailed side-band-64k thin-pack ofs-delta agent=git/2.56.1";
const std::string no_done = "multi_ack_detailed no-done side-band-64k thin-pack ofs-delta agent=git/2.56.1";

TEST(V0FetchCommandTest, ACloneIsANakAndThePackOnSideBandThenAFlush) {
  Repository r;
  const auto response = fetch(r, {{want(r.c3, detailed)}, {"done"}});
  EXPECT_EQ(response.lines, (std::vector<std::string>{"NAK\n", "<flush>"}));
  EXPECT_TRUE(response.sideband);
  EXPECT_TRUE(response.ended);
  EXPECT_EQ(ids_in(response.pack), (std::set<ObjectId>{r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3}));
}

TEST(V0FetchCommandTest, ACommonHaveAtAFlushIsReadyAndWithNoDoneThePackFollows) {
  Repository r;
  const auto response = fetch(r, {{want(r.c3, no_done)}, {have(r.c2)}});
  EXPECT_EQ(response.lines, (std::vector<std::string>{ack(r.c2, "common"), ack(r.c2, "ready"), "NAK\n", ack(r.c2), "<flush>"}));
  EXPECT_EQ(ids_in(response.pack), (std::set<ObjectId>{r.c3, r.t3, r.blob3}));
}

TEST(V0FetchCommandTest, WithoutNoDoneAReadyRoundEndsAtItsNak) {
  Repository r;
  const auto response = fetch(r, {{want(r.c3, detailed)}, {have(r.c2)}});
  EXPECT_EQ(response.lines, (std::vector<std::string>{ack(r.c2, "common"), ack(r.c2, "ready"), "NAK\n"}));
  EXPECT_TRUE(response.pack.empty());
}

TEST(V0FetchCommandTest, AHaveNotHeldBeforeAnyCommonOneIsNotReady) {
  Repository r;
  const auto response = fetch(r, {{want(r.c3, no_done)}, {have(stranger), have(r.c2)}});
  EXPECT_EQ(response.lines, (std::vector<std::string>{ack(r.c2, "common"), "NAK\n"}));
  EXPECT_TRUE(response.pack.empty());
}

TEST(V0FetchCommandTest, AHaveNotHeldAfterACommonOneIsAnsweredReady) {
  Repository r;
  const auto response = fetch(r, {{want(r.c3, no_done)}, {have(r.c2), have(stranger)}});
  EXPECT_EQ(response.lines, (std::vector<std::string>{ack(r.c2, "common"), ack(stranger, "ready"), "NAK\n", ack(r.c2), "<flush>"}));
  EXPECT_EQ(ids_in(response.pack), (std::set<ObjectId>{r.c3, r.t3, r.blob3}));
}

TEST(V0FetchCommandTest, AWantThatReachesNothingHadIsNotReady) {
  Repository r;
  const auto response = fetch(r, {{want(r.c3, no_done), want(r.orphan)}, {have(r.c2)}});
  EXPECT_EQ(response.lines, (std::vector<std::string>{ack(r.c2, "common"), "NAK\n"}));
}

TEST(V0FetchCommandTest, DoneAcknowledgesTheLastCommonHave) {
  Repository r;
  const auto response = fetch(r, {{want(r.c3, detailed)}, {have(r.c2), have(r.c1), "done"}});
  EXPECT_EQ(response.lines, (std::vector<std::string>{ack(r.c2, "common"), ack(r.c1, "common"), ack(r.c1), "<flush>"}));
  EXPECT_EQ(ids_in(response.pack), (std::set<ObjectId>{r.c3, r.t3, r.blob3}));
}

TEST(V0FetchCommandTest, WithoutMultiAckAHaveIsAcknowledgedWhileHaveObjHoldsOne) {
  Repository r;
  // c1 is c2's parent, so it adds nothing to have_obj: git acknowledges it too, and sends no NAK.
  auto response = fetch(r, {{want(r.c3, "side-band-64k")}, {have(r.c2), have(r.c1)}});
  EXPECT_EQ(response.lines, (std::vector<std::string>{ack(r.c2), ack(r.c1)}));
  response = fetch(r, {{want(r.c3, "side-band-64k")}, {have(r.c2), have(r.c1), "done"}});
  EXPECT_EQ(response.lines, (std::vector<std::string>{ack(r.c2), ack(r.c1), "<flush>"}));
  EXPECT_EQ(ids_in(response.pack), (std::set<ObjectId>{r.c3, r.t3, r.blob3}));
}

TEST(V0FetchCommandTest, AShallowFetchSendsItsShallowLinesFirstWithoutAnLf) {
  Repository r;
  auto response = fetch(r, {{want(r.c3, no_done), "deepen 1"}, {}});
  EXPECT_EQ(response.lines, (std::vector<std::string>{"shallow " + r.c3.hex(), "<flush>", "NAK\n"}));
  // Deepening past the client's shallow c2: c2 unshallowed, c1 the new shallow.
  response = fetch(r, {{want(r.c3, detailed), "shallow " + r.c2.hex(), "deepen 3"}, {have(r.c3), "done"}});
  EXPECT_EQ(response.lines,
            (std::vector<std::string>{"shallow " + r.c1.hex(), "unshallow " + r.c2.hex(), "<flush>", ack(r.c3, "common"), ack(r.c3), "<flush>"}));
  EXPECT_EQ(ids_in(response.pack).count(r.c1), 1u);
}

TEST(V0FetchCommandTest, WithoutSideBandThePackIsRawWithNothingAfter) {
  Repository r;
  const auto response = fetch(r, {{want(r.c3, "multi_ack_detailed")}, {have(r.c2), "done"}});
  EXPECT_EQ(response.lines, (std::vector<std::string>{ack(r.c2, "common"), ack(r.c2)}));
  EXPECT_FALSE(response.sideband);
  EXPECT_EQ(ids_in(response.pack), (std::set<ObjectId>{r.c3, r.t3, r.blob3}));
}

// git's progress on band 2 after the last acknowledgment, with side-band
// only and not with no-progress: the enumeration, the count to 100%, "Total".
TEST(V0FetchCommandTest, ProgressGoesOnBandTwoWithSideBandUnlessTheClientSaysNoProgress) {
  Repository r;
  const auto response = fetch(r, {{want(r.c3, detailed)}, {"done"}});
  EXPECT_EQ(response.lines, (std::vector<std::string>{"NAK\n", "<flush>"}));
  ASSERT_GE(response.progress.size(), 3u);
  EXPECT_EQ(response.progress.front(), "Enumerating objects: 9, done.\n");
  EXPECT_NE(std::find(response.progress.begin(), response.progress.end(), "Counting objects: 100% (9/9), done.\n"), response.progress.end());
  EXPECT_EQ(response.progress.back().rfind("Total 9 (delta ", 0), 0u) << response.progress.back();

  const auto quiet = fetch(r, {{want(r.c3, detailed + " no-progress")}, {"done"}});
  EXPECT_TRUE(quiet.progress.empty());
  EXPECT_EQ(quiet.pack, response.pack);

  const auto raw = fetch(r, {{want(r.c3, "multi_ack_detailed ofs-delta")}, {"done"}});
  EXPECT_FALSE(raw.sideband);
  EXPECT_TRUE(raw.progress.empty());
  EXPECT_EQ(ids_in(raw.pack).size(), 9u);
}

TEST(V0FetchCommandTest, IncludeTagSendsATagWhoseTargetIsSent) {
  Repository r;
  const auto response = fetch(r, {{want(r.c3, detailed + " include-tag")}, {have(r.c2), "done"}}, {r.tag});
  EXPECT_EQ(ids_in(response.pack), (std::set<ObjectId>{r.c3, r.t3, r.blob3, r.tag}));
}

TEST(V0FetchCommandTest, AWantReachableFromAnAdvertisedRefIsServed) {
  Repository r;
  // c1 is no ref, but main's c3 reaches it.
  const auto response = fetch(r, {{want(r.c1, detailed)}, {"done"}});
  EXPECT_EQ(ids_in(response.pack), (std::set<ObjectId>{r.c1, r.t1, r.blob1}));
}

TEST(V0FetchCommandTest, AWantNotOursIsRefused) {
  Repository r;
  // Not in the repository at all.
  EXPECT_THROW(fetch(r, {{want(stranger, detailed)}, {"done"}}), protocol::ProtocolError);
  // Held, but no advertised ref reaches it: only `late`, not advertised, does.
  EXPECT_THROW(fetch(r, {{want(r.old, detailed)}, {"done"}}), protocol::ProtocolError);
}

TEST(V0FetchCommandTest, ADeepenNotThatIsNoRefIsRefused) {
  Repository r;
  EXPECT_THROW(fetch(r, {{want(r.c3, detailed), "deepen-not refs/heads/gone"}, {"done"}}), protocol::ProtocolError);
}

TEST(V0FetchCommandTest, ARequestWithNoWantIsAnsweredWithNothing) {
  Repository r;
  const auto response = fetch(r, {{}, {}});
  EXPECT_TRUE(response.lines.empty());
  EXPECT_TRUE(response.pack.empty());
}

TEST(V0FetchCommandTest, WithTheIndexThePackIsWhatTheClientLacksAndABitmappedHavesTreesAreUnread) {
  Repository r;
  const auto reach = r.reach();
  const auto damaged = r.without({r.t1, r.t2, r.t3, r.blob1, r.blob2, r.blob3});
  const Exchange exchange{{want(r.orphan, detailed)}, {have(r.c3), "done"}};
  const auto walked = fetch(r, exchange);
  EXPECT_ANY_THROW(fetch(r, exchange, {}, nullptr, &damaged));
  const auto selected = fetch(r, exchange, {}, reach, &damaged);
  EXPECT_EQ(selected.lines, walked.lines);
  // The orphan's tree is c1's: the client has it, which the walk, marking
  // only the have's own tree, does not see.
  EXPECT_EQ(ids_in(selected.pack), (std::set<ObjectId>{r.orphan}));
  EXPECT_EQ(ids_in(walked.pack), (std::set<ObjectId>{r.orphan, r.t1, r.blob1}));
  for (const Exchange& each : std::vector<Exchange>{{{want(r.c3, detailed)}, {"done"}},
                                                    {{want(r.c3, no_done)}, {have(r.c2)}},
                                                    {{want(r.c3, detailed + " include-tag")}, {have(r.c2), "done"}},
                                                    {{want(r.c3, detailed), "deepen 1"}, {"done"}}}) {
    const auto with = fetch(r, each, {r.tag}, reach);
    const auto without = fetch(r, each, {r.tag});
    EXPECT_EQ(with.lines, without.lines);
    EXPECT_EQ(ids_in(with.pack), ids_in(without.pack));
  }
}

// Over a stateful connection (SSH): the needs are answered, the shallow lines
// first, before any have is read; then each round of haves is answered before
// the next is read, as get_common_commits answers it: have_obj, the last
// common have and a ready sent kept from round to round, whether a round held
// a have or not reset at its flush.
struct Stateful {
  explicit Stateful(Repository& with, const std::vector<std::string>& needs) : r(with), locator(with.locator()) {
    protocol::V0Capabilities advertised;
    advertised.agent = "ilmarinen/test";
    protocol::UploadRequestReader reader(advertised);
    std::optional<protocol::UploadRequest> request;
    for (const auto& line : needs) EXPECT_FALSE(reader.add(packet(line)));
    request = reader.add(protocol::Packet{protocol::PacketKind::flush, {}});
    EXPECT_TRUE(request && request->stateful);
    const std::vector<ObjectId> refs = {r.c3, r.orphan, r.tag, r.tag2};
    command = std::make_unique<V0FetchCommand>(
        sha1, *request, [](const std::string&) { return std::optional<ObjectId>{}; }, refs, std::vector<ObjectId>{}, locator, r.packs(),
        [this](std::string_view b) { bytes.append(b); });
    r.run(*command);
  }

  static protocol::Packet packet(const std::string& line) {
    const std::string text = line + "\n";
    return protocol::Packet{protocol::PacketKind::data, std::vector<uint8_t>(text.begin(), text.end())};
  }

  // What the command wrote since the last call.
  Response taken() { return parse(std::exchange(bytes, {})); }

  // One round answered: its haves, then a flush, or "done" for the last.
  Response round(const std::vector<ObjectId>& haves, bool done) {
    EXPECT_TRUE(command->awaiting_haves());
    protocol::HavesRound each{haves, done};
    command->round(std::move(each));
    r.run(*command);
    return taken();
  }

  Repository& r;
  decltype(std::declval<Repository&>().locator()) locator;
  std::string bytes;
  std::unique_ptr<V0FetchCommand> command;
};

const std::string stateful_detailed = "multi_ack_detailed side-band-64k thin-pack ofs-delta agent=git/2.56.1";

TEST(V0FetchCommandStatefulTest, ACloneWaitsForItsDoneThenIsANakAndThePack) {
  Repository r;
  Stateful session(r, {want(r.c3, stateful_detailed)});
  EXPECT_TRUE(session.taken().lines.empty());
  EXPECT_TRUE(session.command->awaiting_haves());
  EXPECT_FALSE(session.command->finished());
  const auto response = session.round({}, true);
  EXPECT_EQ(response.lines, (std::vector<std::string>{"NAK\n", "<flush>"}));
  EXPECT_EQ(ids_in(response.pack).size(), 9u);
  EXPECT_TRUE(session.command->finished());
  EXPECT_FALSE(session.command->awaiting_haves());
}

TEST(V0FetchCommandStatefulTest, EachRoundIsAnsweredAtItsFlushAndTheNextIsReadAfter) {
  Repository r;
  Stateful session(r, {want(r.c3, stateful_detailed)});
  // A have not held, alone: nothing in common, not ready.
  EXPECT_EQ(session.round({stranger}, false).lines, (std::vector<std::string>{"NAK\n"}));
  EXPECT_FALSE(session.command->finished());
  // got_other was reset at the flush: a round of held haves alone is ready.
  EXPECT_EQ(session.round({r.c2}, false).lines, (std::vector<std::string>{ack(r.c2, "common"), ack(r.c2, "ready"), "NAK\n"}));
  // An empty round: nothing held in it, so no ready; NAK as multi_ack_detailed sends it.
  EXPECT_EQ(session.round({}, false).lines, (std::vector<std::string>{"NAK\n"}));
  // done: the last common have, from two rounds back, then the pack.
  const auto response = session.round({}, true);
  EXPECT_EQ(response.lines, (std::vector<std::string>{ack(r.c2), "<flush>"}));
  EXPECT_EQ(ids_in(response.pack), (std::set<ObjectId>{r.c3, r.t3, r.blob3}));
  EXPECT_TRUE(session.command->finished());
}

TEST(V0FetchCommandStatefulTest, HaveObjIsKeptAcrossRoundsWithoutMultiAck) {
  Repository r;
  Stateful session(r, {want(r.c3, "side-band-64k")});
  EXPECT_EQ(session.round({r.c2}, false).lines, (std::vector<std::string>{ack(r.c2)}));
  // c1 is c2's parent: have_obj still holds one object, so it is acknowledged, and no NAK.
  EXPECT_EQ(session.round({r.c1}, false).lines, (std::vector<std::string>{ack(r.c1)}));
  const auto response = session.round({}, true);
  EXPECT_EQ(response.lines, (std::vector<std::string>{"<flush>"}));
  EXPECT_EQ(ids_in(response.pack), (std::set<ObjectId>{r.c3, r.t3, r.blob3}));
}

TEST(V0FetchCommandStatefulTest, TheShallowAnswerComesBeforeAnyHaveIsRead) {
  Repository r;
  Stateful session(r, {want(r.c3, stateful_detailed), "deepen 1"});
  EXPECT_EQ(session.taken().lines, (std::vector<std::string>{"shallow " + r.c3.hex(), "<flush>"}));
  EXPECT_TRUE(session.command->awaiting_haves());
  const auto response = session.round({}, true);
  EXPECT_EQ(response.lines, (std::vector<std::string>{"NAK\n", "<flush>"}));
  const auto ids = ids_in(response.pack);
  EXPECT_EQ(ids.count(r.c3), 1u);
  EXPECT_EQ(ids.count(r.c2), 0u);
}

TEST(V0FetchCommandStatefulTest, ARoundIsTakenOnlyWhileTheCommandAwaitsOne) {
  Repository r;
  Stateful session(r, {want(r.c3, stateful_detailed)});
  session.round({}, true);
  EXPECT_THROW(session.command->round(protocol::HavesRound{}), std::logic_error);
  // No want: nothing to answer and no round awaited.
  Stateful nothing(r, {});
  EXPECT_TRUE(nothing.taken().lines.empty());
  EXPECT_TRUE(nothing.command->finished());
  EXPECT_FALSE(nothing.command->awaiting_haves());
  EXPECT_THROW(nothing.command->round(protocol::HavesRound{}), std::logic_error);
}

}  // namespace
}  // namespace ilmarinen::repo
