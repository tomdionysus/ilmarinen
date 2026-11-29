//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// pkt-line, the framing of git's wire protocol over every transport
// (gitprotocol-common, "pkt-line Format"; gitprotocol-v2). Each packet is
// four hex digits of its total length, those four included, then its data;
// the lengths 0000, 0001 and 0002 are the flush, delimiter and response-end
// packets, and 0003 is invalid. A packet is at most 65520 bytes in all.
//
// PktLineReader takes bytes as a stream gives them, in pieces of any size,
// and hands back whole packets. It never holds more than one packet's bytes,
// so what a client sends cannot grow it past 65520.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ilmarinen::protocol {

// The largest packet, its four length digits included.
inline constexpr size_t max_packet = 65520;
inline constexpr size_t max_payload = max_packet - 4;

class MalformedPacket : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

enum class PacketKind : uint8_t { data, flush, delim, response_end };

struct Packet {
  PacketKind kind = PacketKind::data;
  std::vector<uint8_t> payload;

  // The payload as text, one trailing LF removed if there is one, as
  // gitprotocol-common asks a receiver to do.
  std::string_view text() const noexcept;
};

// A data packet. Throws std::invalid_argument past max_payload.
std::string encode_data(std::span<const uint8_t> payload);
std::string encode_data(std::string_view payload);
std::string encode_flush();
std::string encode_delim();
std::string encode_response_end();

class PktLineReader {
 public:
  // Takes the next bytes of the stream. Throws MalformedPacket when a length
  // is not four hex digits, is 0003, or is past max_packet; after that the
  // reader is spent and throws again.
  void feed(std::span<const uint8_t> bytes);
  // The next whole packet, if one has arrived.
  std::optional<Packet> next();
  // Bytes held towards a packet not yet whole.
  size_t pending() const noexcept { return _partial.size(); }

 private:
  std::vector<uint8_t> _partial;
  std::deque<Packet> _ready;
  bool _failed = false;
};

}  // namespace ilmarinen::protocol
