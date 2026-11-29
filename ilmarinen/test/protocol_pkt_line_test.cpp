//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// pkt-line (gitprotocol-common, "pkt-line Format"; gitprotocol-v2): four hex
// digits of the whole packet's length, in either case on receipt; 0000 flush,
// 0001 delimiter, 0002 response end; 0003 invalid; at most 65520 bytes. The
// examples are gitprotocol-common's own.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ilmarinen/protocol/pkt_line.h"

namespace ilmarinen::protocol {
namespace {

std::vector<uint8_t> bytes(std::string_view text) { return {text.begin(), text.end()}; }

TEST(PktLine, EncodesAsTheDocumentationShows) {
  EXPECT_EQ(encode_data("a\n"), "0006a\n");
  EXPECT_EQ(encode_data("a"), "0005a");
  EXPECT_EQ(encode_data("foobar\n"), "000bfoobar\n");
  EXPECT_EQ(encode_data(""), "0004");
  EXPECT_EQ(encode_flush(), "0000");
  EXPECT_EQ(encode_delim(), "0001");
  EXPECT_EQ(encode_response_end(), "0002");
}

TEST(PktLine, RefusesAPayloadPastTheLimit) {
  EXPECT_NO_THROW(encode_data(std::string(max_payload, 'x')));
  EXPECT_THROW(encode_data(std::string(max_payload + 1, 'x')), std::invalid_argument);
}

TEST(PktLine, ReadsPacketsSplitAnywhere) {
  const std::string stream = "0006a\n0000000bfoobar\n00010002";
  for (size_t piece = 1; piece <= stream.size(); ++piece) {
    SCOPED_TRACE(piece);
    PktLineReader reader;
    std::vector<Packet> packets;
    for (size_t at = 0; at < stream.size(); at += piece) {
      reader.feed(bytes(std::string_view(stream).substr(at, piece)));
      while (auto packet = reader.next()) packets.push_back(std::move(*packet));
    }
    ASSERT_EQ(packets.size(), 5u);
    EXPECT_EQ(packets[0].kind, PacketKind::data);
    EXPECT_EQ(packets[0].text(), "a");
    EXPECT_EQ(packets[1].kind, PacketKind::flush);
    EXPECT_EQ(packets[2].text(), "foobar");
    EXPECT_EQ(packets[3].kind, PacketKind::delim);
    EXPECT_EQ(packets[4].kind, PacketKind::response_end);
    EXPECT_EQ(reader.pending(), 0u);
  }
}

TEST(PktLine, ReadsUpperCaseLengths) {
  PktLineReader reader;
  reader.feed(bytes("000Bfoobar\n"));
  const auto packet = reader.next();
  ASSERT_TRUE(packet);
  EXPECT_EQ(packet->text(), "foobar");
}

TEST(PktLine, TextKeepsAPayloadWithoutANewline) {
  PktLineReader reader;
  reader.feed(bytes("0008ab\n\n"));
  EXPECT_EQ(reader.next()->text(), "ab\n");
}

TEST(PktLine, RefusesMalformedLengthsAndStaysRefused) {
  for (const auto* bad : {"0003", "000g", "fff1", "-001", "00 4"}) {
    SCOPED_TRACE(bad);
    PktLineReader reader;
    EXPECT_THROW(reader.feed(bytes(bad)), MalformedPacket);
    EXPECT_THROW(reader.feed(bytes("0000")), MalformedPacket);
  }
}

TEST(PktLine, NeverHoldsMoreThanOnePacket) {
  PktLineReader reader;
  reader.feed(bytes("fff0"));
  reader.feed(std::vector<uint8_t>(max_packet - 5, 'x'));
  EXPECT_FALSE(reader.next());
  EXPECT_EQ(reader.pending(), max_packet - 1);
  reader.feed(bytes("x"));
  const auto packet = reader.next();
  ASSERT_TRUE(packet);
  EXPECT_EQ(packet->payload.size(), max_payload);
  EXPECT_EQ(reader.pending(), 0u);
}

}  // namespace
}  // namespace ilmarinen::protocol
