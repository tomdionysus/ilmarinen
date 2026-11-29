//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A stream of pkt-lines as a client sends them. The reader is checked
// against itself: the stream fed whole and fed a byte at a time gives the
// same packets, never holds more than one packet, and each data packet
// encodes back to the bytes it came from. Only MalformedPacket may escape.

#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/fuzz/seeds.h"
#include "ilmarinen/protocol/pkt_line.h"

namespace {

using namespace ilmarinen::protocol;

void fail(const char* what) { throw std::logic_error(std::string("pkt-line: ") + what); }

// The packets of `data`, fed in pieces of `piece` bytes, until the stream is malformed.
std::vector<Packet> read_all(std::span<const uint8_t> data, size_t piece, bool& malformed) {
  PktLineReader reader;
  std::vector<Packet> packets;
  malformed = false;
  for (size_t at = 0; at < data.size(); at += piece) {
    try {
      reader.feed(data.subspan(at, std::min(piece, data.size() - at)));
    } catch (const MalformedPacket&) {
      malformed = true;
    }
    if (reader.pending() >= max_packet) fail("held more than one packet");
    while (auto packet = reader.next()) packets.push_back(std::move(*packet));
    if (malformed) break;
  }
  return packets;
}

void check(std::span<const uint8_t> data) {
  bool whole_malformed = false;
  bool bytewise_malformed = false;
  const auto whole = read_all(data, data.size() ? data.size() : 1, whole_malformed);
  const auto bytewise = read_all(data, 1, bytewise_malformed);
  if (whole_malformed != bytewise_malformed || whole.size() != bytewise.size()) fail("the reader depends on how the stream is split");
  std::string encoded;
  for (size_t index = 0; index < whole.size(); ++index) {
    if (whole[index].kind != bytewise[index].kind || whole[index].payload != bytewise[index].payload) fail("the reader depends on how the stream is split");
    switch (whole[index].kind) {
      case PacketKind::data:
        encoded += encode_data(whole[index].payload);
        break;
      case PacketKind::flush:
        encoded += encode_flush();
        break;
      case PacketKind::delim:
        encoded += encode_delim();
        break;
      case PacketKind::response_end:
        encoded += encode_response_end();
        break;
    }
  }
  // Lengths may arrive in upper case; the encoder writes lower.
  if (encoded.size() > data.size()) fail("packets longer than their bytes");
  for (size_t at = 0; at < encoded.size(); ++at) {
    auto c = static_cast<char>(data[at]);
    if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
    if (c != encoded[at] && static_cast<char>(data[at]) != encoded[at]) fail("a packet does not encode back to its bytes");
  }
}

const dannan::fuzz::Registration registration("pkt_line", check, [] {
  return ilmarinen::fuzz::seeds(
      {"0006a\n0000", "000bfoobar\n00010002", "0032want 0123456789012345678901234567890123456789\n0000", "0014command=ls-refs\n00010009peel\n0000"});
});

}  // namespace
