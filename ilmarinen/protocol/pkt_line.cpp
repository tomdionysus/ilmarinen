//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/protocol/pkt_line.h"

#include <algorithm>

namespace ilmarinen::protocol {

namespace {

std::string length_prefix(size_t length) {
  static constexpr char digits[] = "0123456789abcdef";
  std::string out(4, '0');
  for (int index = 3; index >= 0; --index) {
    out[static_cast<size_t>(index)] = digits[length & 0xf];
    length >>= 4;
  }
  return out;
}

int hex_value(uint8_t c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

}  // namespace

std::string_view Packet::text() const noexcept {
  std::string_view view(reinterpret_cast<const char*>(payload.data()), payload.size());
  if (!view.empty() && view.back() == '\n') view.remove_suffix(1);
  return view;
}

std::string encode_data(std::span<const uint8_t> payload) {
  if (payload.size() > max_payload) throw std::invalid_argument("pkt-line: a payload past 65516 bytes");
  auto out = length_prefix(payload.size() + 4);
  out.append(reinterpret_cast<const char*>(payload.data()), payload.size());
  return out;
}

std::string encode_data(std::string_view payload) {
  return encode_data(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(payload.data()), payload.size()));
}
std::string encode_flush() { return "0000"; }
std::string encode_delim() { return "0001"; }
std::string encode_response_end() { return "0002"; }

void PktLineReader::feed(std::span<const uint8_t> bytes) {
  if (_failed) throw MalformedPacket("pkt-line: the stream was already malformed");
  while (!bytes.empty()) {
    // The length first, then as much of the packet as has arrived: never
    // more than one packet held.
    if (_partial.size() < 4) {
      const size_t take = std::min(4 - _partial.size(), bytes.size());
      _partial.insert(_partial.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(take));
      bytes = bytes.subspan(take);
      if (_partial.size() < 4) return;
    }
    size_t length = 0;
    for (size_t index = 0; index < 4; ++index) {
      const int value = hex_value(_partial[index]);
      if (value < 0) {
        _failed = true;
        throw MalformedPacket("pkt-line: a length that is not hex");
      }
      length = length * 16 + static_cast<size_t>(value);
    }
    if (length < 4) {
      if (length == 3) {
        _failed = true;
        throw MalformedPacket("pkt-line: the invalid length 0003");
      }
      _ready.push_back({length == 0 ? PacketKind::flush : length == 1 ? PacketKind::delim : PacketKind::response_end, {}});
      _partial.clear();
      continue;
    }
    if (length > max_packet) {
      _failed = true;
      throw MalformedPacket("pkt-line: a length past 65520");
    }
    const size_t take = std::min(length - _partial.size(), bytes.size());
    _partial.insert(_partial.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(take));
    bytes = bytes.subspan(take);
    if (_partial.size() < length) return;
    _ready.push_back({PacketKind::data, std::vector<uint8_t>(_partial.begin() + 4, _partial.end())});
    _partial.clear();
  }
}

std::optional<Packet> PktLineReader::next() {
  if (_ready.empty()) return std::nullopt;
  auto packet = std::move(_ready.front());
  _ready.pop_front();
  return packet;
}

}  // namespace ilmarinen::protocol
