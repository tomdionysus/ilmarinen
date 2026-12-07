//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/ssh/frame.h"

#include <algorithm>
#include <utility>

namespace ilmarinen::ssh {
namespace {

uint32_t length_of(const std::vector<uint8_t>& header) {
  return (uint32_t{header[1]} << 24) | (uint32_t{header[2]} << 16) | (uint32_t{header[3]} << 8) | uint32_t{header[4]};
}

std::vector<uint8_t> encode(FrameType type, std::span<const uint8_t> payload) {
  const auto length = static_cast<uint32_t>(payload.size());
  std::vector<uint8_t> out(frame_header + payload.size());
  out[0] = static_cast<uint8_t>(type);
  out[1] = static_cast<uint8_t>(length >> 24);
  out[2] = static_cast<uint8_t>(length >> 16);
  out[3] = static_cast<uint8_t>(length >> 8);
  out[4] = static_cast<uint8_t>(length);
  std::copy(payload.begin(), payload.end(), out.begin() + frame_header);
  return out;
}

std::vector<uint8_t> encode_carried(FrameType type, std::span<const uint8_t> payload) {
  if (payload.empty() || payload.size() > max_frame_payload) throw std::invalid_argument("a frame's data is empty or past 64 KiB");
  return encode(type, payload);
}

// Whether `from` sends frames of `type`.
bool sends(Sender from, FrameType type) {
  switch (type) {
    case FrameType::data:
      return true;
    case FrameType::eof:
      return from == Sender::helper;
    case FrameType::err:
    case FrameType::exit:
      return from == Sender::daemon;
  }
  return false;
}

bool length_fits(FrameType type, uint32_t length) {
  switch (type) {
    case FrameType::data:
    case FrameType::err:
      return length >= 1 && length <= max_frame_payload;
    case FrameType::eof:
      return length == 0;
    case FrameType::exit:
      return length == 1;
  }
  return false;
}

}  // namespace

std::vector<uint8_t> encode_data(std::span<const uint8_t> payload) { return encode_carried(FrameType::data, payload); }
std::vector<uint8_t> encode_eof() { return encode(FrameType::eof, {}); }
std::vector<uint8_t> encode_err(std::span<const uint8_t> payload) { return encode_carried(FrameType::err, payload); }

std::vector<uint8_t> encode_exit(uint8_t status) {
  const uint8_t payload[] = {status};
  return encode(FrameType::exit, payload);
}

int exit_status(const Frame& frame) {
  if (frame.type != FrameType::exit || frame.payload.size() != 1) throw std::invalid_argument("not an EXIT frame");
  return frame.payload[0];
}

void FrameReader::feed(std::span<const uint8_t> bytes) {
  if (_failed) throw MalformedFrame("the frame stream was refused before");
  const auto refuse = [this](const char* why) {
    _failed = true;
    _partial.clear();
    throw MalformedFrame(why);
  };
  while (!bytes.empty()) {
    if (_ended) refuse("bytes after the last frame");
    // The header first, then exactly the length it gives.
    if (_partial.size() < frame_header) {
      const size_t take = std::min(frame_header - _partial.size(), bytes.size());
      _partial.insert(_partial.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(take));
      bytes = bytes.subspan(take);
      if (_partial.size() < frame_header) return;
      const uint8_t raw = _partial[0];
      if (raw < static_cast<uint8_t>(FrameType::data) || raw > static_cast<uint8_t>(FrameType::exit)) refuse("a frame of an unknown type");
      const auto type = static_cast<FrameType>(raw);
      if (!sends(_from, type)) refuse("a frame of a type this side does not send");
      if (!length_fits(type, length_of(_partial))) refuse("a frame of the wrong length");
    }
    const uint32_t length = length_of(_partial);
    const size_t wanted = frame_header + length - _partial.size();
    const size_t take = std::min(wanted, bytes.size());
    _partial.insert(_partial.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(take));
    bytes = bytes.subspan(take);
    if (_partial.size() < frame_header + length) return;
    Frame frame;
    frame.type = static_cast<FrameType>(_partial[0]);
    frame.payload.assign(_partial.begin() + frame_header, _partial.end());
    _partial.clear();
    _ended = frame.type == FrameType::eof || frame.type == FrameType::exit;
    _ready.push_back(std::move(frame));
  }
}

std::optional<Frame> FrameReader::next() {
  if (_ready.empty()) return std::nullopt;
  Frame frame = std::move(_ready.front());
  _ready.pop_front();
  return frame;
}

}  // namespace ilmarinen::ssh
