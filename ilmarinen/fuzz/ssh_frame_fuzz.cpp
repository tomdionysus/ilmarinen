//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The ilmarinen-ssh/1 frames as either side might send them. The first byte
// chooses the sender and the piece size; the rest is fed in those pieces.
// Only MalformedFrame may escape the reader; it never holds more than one
// frame's bytes, hands back only frames its sender sends and of their
// lengths, nothing after the last, and each frame encoded again is the
// bytes it was read from.

#include <algorithm>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/fuzz/seeds.h"
#include "ilmarinen/ssh/frame.h"

namespace {

using namespace ilmarinen::ssh;

[[noreturn]] void fail(const char* what) { throw std::logic_error(std::string("ssh_frame: ") + what); }

std::vector<uint8_t> encoded(const Frame& frame) {
  switch (frame.type) {
    case FrameType::data:
      return encode_data(frame.payload);
    case FrameType::err:
      return encode_err(frame.payload);
    case FrameType::eof:
      if (!frame.payload.empty()) fail("an EOF with data");
      return encode_eof();
    case FrameType::exit:
      return encode_exit(static_cast<uint8_t>(exit_status(frame)));
  }
  fail("a frame of an unknown type");
}

void check(std::span<const uint8_t> data) {
  if (data.empty()) return;
  const Sender from = (data[0] & 1) != 0 ? Sender::daemon : Sender::helper;
  const size_t piece = 1 + (data[0] >> 1);
  const auto wire = data.subspan(1);
  FrameReader reader(from);
  std::vector<uint8_t> again;
  bool ended = false;
  try {
    for (size_t at = 0; at < wire.size(); at += piece) {
      reader.feed(wire.subspan(at, std::min(piece, wire.size() - at)));
      if (reader.pending() > frame_header + max_frame_payload) fail("more than one frame's bytes held");
      while (auto frame = reader.next()) {
        if (ended) fail("a frame after the last");
        if (frame->type == FrameType::eof && from != Sender::helper) fail("an EOF from the daemon");
        if ((frame->type == FrameType::err || frame->type == FrameType::exit) && from != Sender::daemon) fail("ERR or EXIT from the helper");
        ended = frame->type == FrameType::eof || frame->type == FrameType::exit;
        const auto bytes = encoded(*frame);
        again.insert(again.end(), bytes.begin(), bytes.end());
      }
    }
  } catch (const MalformedFrame&) {
    return;
  } catch (const std::invalid_argument&) {
    fail("a frame read that cannot be written");
  }
  if (ended != reader.ended()) fail("ended() is not the last frame read");
  if (again.size() + reader.pending() != wire.size() || !std::equal(again.begin(), again.end(), wire.begin())) fail("encoded again, different bytes");
}

const dannan::fuzz::Registration registration("ssh_frame", check, [] {
  const auto seed = [](uint8_t first, std::initializer_list<std::vector<uint8_t>> frames) {
    std::string out(1, static_cast<char>(first));
    for (const auto& frame : frames) out.append(frame.begin(), frame.end());
    return out;
  };
  const std::vector<uint8_t> text{'0', '0', '0', '0'};
  return ilmarinen::fuzz::seeds({
      seed(0x00, {encode_data(text), encode_eof()}),
      seed(0x07, {encode_data(text), encode_err(text), encode_exit(128)}),
      seed(0x01, {encode_exit(0), encode_exit(1)}),
  });
});

}  // namespace
