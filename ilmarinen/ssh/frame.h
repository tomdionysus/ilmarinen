//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The ilmarinen-ssh/1 frames, carried both ways over the upgraded connection
// between the git account's forced command (the helper) and the node's own
// ilmarinend (plan TODO/2026-12-07-ssh.md, "The helper"). Each frame is one
// type byte, a 4-byte big-endian length and that many bytes, at most 64 KiB.
//
//   helper to daemon:  DATA (its standard input), EOF (empty, last)
//   daemon to helper:  DATA (standard output), ERR (standard error),
//                      EXIT (the status, one byte, last)
//
// DATA and ERR are never empty. FrameReader takes bytes as the stream gives
// them, in pieces of any size, and hands back whole frames; it is a parser
// of bytes from another process, holds at most one frame's bytes, refuses a
// length past the largest from the header alone, and refuses an unknown
// type, a type the other side does not send, a frame of the wrong length
// and anything after the last frame. After a refusal it is spent.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace ilmarinen::ssh {

inline constexpr size_t frame_header = 5;
inline constexpr size_t max_frame_payload = 65536;

enum class FrameType : uint8_t { data = 1, eof = 2, err = 3, exit = 4 };

// Who wrote the frames a reader reads.
enum class Sender : uint8_t { helper, daemon };

class MalformedFrame : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct Frame {
  FrameType type = FrameType::data;
  std::vector<uint8_t> payload;
  friend bool operator==(const Frame&, const Frame&) = default;
};

// Each frame's wire form. encode_data and encode_err throw
// std::invalid_argument for an empty payload or one past max_frame_payload.
std::vector<uint8_t> encode_data(std::span<const uint8_t> payload);
std::vector<uint8_t> encode_eof();
std::vector<uint8_t> encode_err(std::span<const uint8_t> payload);
std::vector<uint8_t> encode_exit(uint8_t status);

// The status an EXIT frame carries. Throws std::invalid_argument for any
// other frame.
int exit_status(const Frame& frame);

class FrameReader {
 public:
  explicit FrameReader(Sender from) : _from(from) {}

  // Takes the next bytes of the stream. Throws MalformedFrame for anything
  // the frames above do not allow; after that the reader is spent and
  // throws again.
  void feed(std::span<const uint8_t> bytes);
  // The next whole frame, if one has arrived.
  std::optional<Frame> next();
  // Bytes held towards a frame not yet whole.
  size_t pending() const noexcept { return _partial.size(); }
  // Whether the last frame (EOF from the helper, EXIT from the daemon) has
  // been read.
  bool ended() const noexcept { return _ended; }

 private:
  Sender _from;
  std::vector<uint8_t> _partial;
  std::deque<Frame> _ready;
  bool _ended = false;
  bool _failed = false;
};

}  // namespace ilmarinen::ssh
