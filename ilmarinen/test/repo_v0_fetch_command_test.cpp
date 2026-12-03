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
// side-band 1 and a flush, or raw. Keepalives (git's uploadpack.keepAlive,
// upload-pack.c's create_pack_file): with side-band-64k, an empty side-band 1
// packet whenever the command has sent nothing for the keepalive once the
// negotiation is answered; none without side-band, none on a clock that does
// not move.

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "dannan/test/fixtures/stepped_time.h"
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
  bool sideband = false;
  bool ended = false;     // a flush after a side-band pack
  size_t keepalives = 0;  // empty side-band 1 packets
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
      if (payload.size() == 1) ++out.keepalives;
      out.pack.insert(out.pack.end(), payload.begin() + 1, payload.end());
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

Response fetch(Repository& r, const Exchange& exchange, const std::vector<ObjectId>& tags = {}, FetchCommandLimits limits = {},
               const std::function<void()>& between = {}) {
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
  V0FetchCommand command(sha1, *request, resolve, refs, tags, locator, r.packs(), [&](std::string_view b) { bytes.append(b); }, limits);
  r.run(command, between);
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

TEST(V0FetchCommandTest, AQuietWalkOnSideBandIsKeptAliveAfterTheNak) {
  Repository r;
  dannan::test::SteppedTime time;
  FetchCommandLimits limits;
  limits.keepalive = std::chrono::milliseconds(5000);
  limits.time = &time;
  const auto tick = [&] { time.advance(std::chrono::seconds(6)); };
  const auto quiet = fetch(r, {{want(r.c3, detailed)}, {"done"}}, {}, limits, tick);
  EXPECT_EQ(quiet.lines, (std::vector<std::string>{"NAK\n", "<flush>"}));
  EXPECT_GT(quiet.keepalives, 0u);
  EXPECT_TRUE(quiet.ended);
  EXPECT_EQ(ids_in(quiet.pack), (std::set<ObjectId>{r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3}));

  // A clock that does not move sends none.
  EXPECT_EQ(fetch(r, {{want(r.c3, detailed)}, {"done"}}, {}, limits).keepalives, 0u);

  // Without side-band there is nowhere to put one.
  const auto raw = fetch(r, {{want(r.c3, "multi_ack_detailed")}, {have(r.c2), "done"}}, {}, limits, tick);
  EXPECT_EQ(raw.lines, (std::vector<std::string>{ack(r.c2, "common"), ack(r.c2)}));
  EXPECT_EQ(ids_in(raw.pack), (std::set<ObjectId>{r.c3, r.t3, r.blob3}));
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

}  // namespace
}  // namespace ilmarinen::repo
