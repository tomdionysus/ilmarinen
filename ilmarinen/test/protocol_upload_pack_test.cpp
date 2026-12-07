//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// upload-pack's v0 request (protocol/upload_pack.h; gitprotocol-pack,
// "Packfile Negotiation"; git's upload-pack.c, receive_needs and
// get_common_commits): the wants, the first with its capabilities, shallow
// and deepen lines and a filter, a flush, then the haves ended by a flush or
// "done". Refused as git refuses them: an unknown line, a bad id, deepen 0,
// deepen with deepen-since. Refused as well: a capability not advertised, and
// another object format. Over a stateful connection the needs are the request
// and the haves follow in rounds (HavesReader).

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

#include "ilmarinen/protocol/upload_pack.h"

namespace ilmarinen::protocol {
namespace {

using git::ObjectFormat;
using git::ObjectId;

ObjectId id(char c) { return *ObjectId::from_hex(ObjectFormat::sha1, std::string(40, c)); }

Packet data(const std::string& line) {
  const std::string text = line + "\n";
  return Packet{PacketKind::data, std::vector<uint8_t>(text.begin(), text.end())};
}

Packet flush() { return Packet{PacketKind::flush, {}}; }

V0Capabilities stateless() {
  V0Capabilities out;
  out.agent = "ilmarinen/test";
  out.stateless = true;
  return out;
}

// The packets fed in order; the request, which must come with the last of them.
UploadRequest read(const std::vector<Packet>& packets, V0Capabilities advertised = stateless(), FetchLimits limits = {}) {
  UploadRequestReader reader(advertised, limits);
  std::optional<UploadRequest> out;
  for (size_t at = 0; at < packets.size(); ++at) {
    auto request = reader.add(packets[at]);
    EXPECT_EQ(request.has_value(), at + 1 == packets.size()) << "packet " << at;
    if (request) out = std::move(request);
  }
  if (!out) throw std::logic_error("no request");
  return *out;
}

const std::string git_caps = "multi_ack_detailed no-done side-band-64k thin-pack ofs-delta deepen-since deepen-not agent=git/2.56.1";

TEST(UploadRequestTest, WantsWithTheirCapabilitiesThenHavesToAFlush) {
  const auto request = read({data("want " + id('a').hex() + " " + git_caps), data("want " + id('b').hex()), flush(), data("have " + id('c').hex()),
                             data("have " + id('d').hex()), flush()});
  const auto& a = request.arguments;
  EXPECT_EQ(a.wants, (std::vector<ObjectId>{id('a'), id('b')}));
  EXPECT_TRUE(request.multi_ack_detailed);
  EXPECT_TRUE(request.no_done);
  EXPECT_TRUE(request.side_band_64k);
  EXPECT_TRUE(a.thin_pack);
  EXPECT_TRUE(a.ofs_delta);
  EXPECT_FALSE(a.include_tag);
  EXPECT_FALSE(a.no_progress);
  EXPECT_EQ(a.haves, (std::vector<ObjectId>{id('c'), id('d')}));
  EXPECT_FALSE(a.done);
}

TEST(UploadRequestTest, DoneEndsTheHaves) {
  const auto request = read({data("want " + id('a').hex() + " multi_ack_detailed"), flush(), data("have " + id('c').hex()), data("done")});
  EXPECT_EQ(request.arguments.haves, std::vector<ObjectId>{id('c')});
  EXPECT_TRUE(request.arguments.done);
  // A clone: no haves, then done.
  EXPECT_TRUE(read({data("want " + id('a').hex()), flush(), data("done")}).arguments.done);
}

TEST(UploadRequestTest, TheNeedsCarryShallowsDeepensAndAFilter) {
  const auto request = read({data("want " + id('a').hex() + " shallow deepen-relative include-tag no-progress filter"), data("shallow " + id('e').hex()),
                             data("deepen 3"), data("filter blob:none"), flush(), flush()});
  const auto& a = request.arguments;
  EXPECT_EQ(a.shallows, std::vector<ObjectId>{id('e')});
  EXPECT_EQ(a.deepen, std::optional<uint32_t>(3));
  EXPECT_TRUE(a.deepen_relative);
  EXPECT_TRUE(a.include_tag);
  EXPECT_TRUE(a.no_progress);
  ASSERT_EQ(a.filter.size(), 1u);
  EXPECT_EQ(a.filter[0].kind, Filter::Kind::blob_none);
  EXPECT_TRUE(request.deepens());
  const auto since = read({data("want " + id('a').hex()), data("deepen-since 1700000000"), data("deepen-not refs/heads/old"), flush(), flush()});
  EXPECT_EQ(since.arguments.deepen_since, std::optional<int64_t>(1700000000));
  EXPECT_EQ(since.arguments.deepen_not, std::vector<std::string>{"refs/heads/old"});
}

TEST(UploadRequestTest, NoWantIsARequestForNothing) {
  const auto request = read({flush()});
  EXPECT_TRUE(request.arguments.wants.empty());
  EXPECT_TRUE(request.arguments.haves.empty());
}

TEST(UploadRequestTest, TheFlushAfterARequestIsPassedOverAndDataRefused) {
  UploadRequestReader reader(stateless());
  reader.add(data("want " + id('a').hex()));
  reader.add(flush());
  ASSERT_TRUE(reader.add(data("done")));
  EXPECT_FALSE(reader.add(flush()));
  EXPECT_THROW(reader.add(data("have " + id('c').hex())), ProtocolError);
}

TEST(UploadRequestTest, ACapabilityNotAdvertisedIsRefused) {
  const auto want = "want " + id('a').hex() + " ";
  for (const std::string capability : {"side-band", "multi_ack", "allow-tip-sha1-in-want", "frob", "object-format=sha256"})
    EXPECT_THROW(read({data(want + capability), flush(), flush()}), ProtocolError) << capability;
  // no-done is advertised only over a stateless exchange.
  V0Capabilities stateful = stateless();
  stateful.stateless = false;
  EXPECT_THROW(read({data(want + "no-done"), flush(), flush()}, stateful), ProtocolError);
  // What is advertised is taken.
  EXPECT_NO_THROW(read({data(want + "object-format=sha1 agent=git/2.56.1"), flush(), flush()}));
}

TEST(UploadRequestTest, WhatUploadPackRefusesIsRefused) {
  const auto want = data("want " + id('a').hex());
  const std::vector<std::vector<Packet>> refused = {
      {data("frob"), flush()},
      {data("want zz"), flush()},
      {data("want " + std::string(64, 'a')), flush()},
      {want, data("deepen 0"), flush()},
      {want, data("deepen 2"), data("deepen-since 1700000000"), flush()},
      {want, data("deepen 2"), data("deepen-not refs/heads/old"), flush()},
      {want, data("filter sparse:oid=" + id('b').hex()), flush()},
      {want, data("want " + id('b').hex() + " thin-pack"), flush()},
      {want, flush(), data("have zz")},
      {want, flush(), data("frob")},
      {want, Packet{PacketKind::delim, {}}},
  };
  for (size_t at = 0; at < refused.size(); ++at) {
    UploadRequestReader reader(stateless());
    EXPECT_THROW(
        {
          for (const auto& packet : refused[at]) reader.add(packet);
        },
        ProtocolError)
        << "case " << at;
  }
}

TEST(UploadRequestTest, ARequestPastItsBoundsIsRefused) {
  FetchLimits limits;
  limits.max_wants = 1;
  limits.max_haves = 1;
  EXPECT_THROW(read({data("want " + id('a').hex()), data("want " + id('b').hex()), flush(), flush()}, stateless(), limits), ProtocolError);
  EXPECT_THROW(read({data("want " + id('a').hex()), flush(), data("have " + id('c').hex()), data("have " + id('d').hex()), flush()}, stateless(), limits),
               ProtocolError);
}

// Over a stateful connection (SSH; gitprotocol-pack, "Packfile Negotiation")
// upload-pack answers the needs before it reads a have: the request is whole
// at the needs' flush, and its haves come in rounds after it.
TEST(UploadRequestTest, OverAStatefulConnectionTheRequestIsWholeAtTheNeedsFlush) {
  V0Capabilities stateful = stateless();
  stateful.stateless = false;
  const auto request = read({data("want " + id('a').hex() + " multi_ack_detailed side-band-64k"), data("deepen 2"), flush()}, stateful);
  EXPECT_TRUE(request.stateful);
  EXPECT_EQ(request.arguments.wants, std::vector<ObjectId>{id('a')});
  EXPECT_EQ(request.arguments.deepen, std::optional<uint32_t>(2));
  EXPECT_TRUE(request.arguments.haves.empty());
  EXPECT_FALSE(request.arguments.done);
  EXPECT_FALSE(read({data("want " + id('a').hex()), flush(), flush()}).stateful);
  // No want: nothing asked for, and nothing more read.
  EXPECT_TRUE(read({flush()}, stateful).arguments.wants.empty());
}

// The rounds: haves ended by a flush (the client goes on negotiating) or by
// "done", which is the last; their count bounded over every round.
TEST(HavesReaderTest, EachRoundIsItsHavesToAFlushAndDoneEndsThem) {
  HavesReader reader(ObjectFormat::sha1);
  EXPECT_FALSE(reader.add(data("have " + id('c').hex())));
  EXPECT_FALSE(reader.add(data("have " + id('d').hex())));
  auto round = reader.add(flush());
  ASSERT_TRUE(round);
  EXPECT_EQ(round->haves, (std::vector<ObjectId>{id('c'), id('d')}));
  EXPECT_FALSE(round->done);
  EXPECT_FALSE(reader.ended());
  // An empty round is a round.
  round = reader.add(flush());
  ASSERT_TRUE(round);
  EXPECT_TRUE(round->haves.empty());
  EXPECT_FALSE(reader.add(data("have " + id('e').hex())));
  round = reader.add(data("done"));
  ASSERT_TRUE(round);
  EXPECT_EQ(round->haves, std::vector<ObjectId>{id('e')});
  EXPECT_TRUE(round->done);
  EXPECT_TRUE(reader.ended());
  EXPECT_THROW(reader.add(flush()), ProtocolError);
  EXPECT_THROW(reader.add(data("have " + id('f').hex())), ProtocolError);
}

TEST(HavesReaderTest, WhatGetCommonCommitsRefusesIsRefused) {
  const std::vector<Packet> refused = {data("frob"),
                                       data("have zz"),
                                       data("have " + std::string(64, 'a')),
                                       data("want " + id('a').hex()),
                                       Packet{PacketKind::delim, {}},
                                       Packet{PacketKind::response_end, {}}};
  for (size_t at = 0; at < refused.size(); ++at) {
    HavesReader reader(ObjectFormat::sha1);
    EXPECT_THROW(reader.add(refused[at]), ProtocolError) << "case " << at;
    // Spent once refused.
    EXPECT_THROW(reader.add(flush()), ProtocolError) << "case " << at;
  }
  FetchLimits limits;
  limits.max_haves = 2;
  HavesReader bounded(ObjectFormat::sha1, limits);
  bounded.add(data("have " + id('c').hex()));
  ASSERT_TRUE(bounded.add(flush()));
  bounded.add(data("have " + id('d').hex()));
  ASSERT_TRUE(bounded.add(flush()));
  EXPECT_THROW(bounded.add(data("have " + id('e').hex())), ProtocolError);
}

}  // namespace
}  // namespace ilmarinen::protocol
