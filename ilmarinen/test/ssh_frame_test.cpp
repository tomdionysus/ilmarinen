//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The ilmarinen-ssh/1 frames between the forced command and the daemon (plan
// TODO/2026-12-07-ssh.md, "The helper"): one type byte, a 4-byte big-endian
// length and at most 64 KiB of data; DATA and EOF from the helper, DATA, ERR
// and EXIT (the status, one byte, last) from the daemon; anything else
// refused. The plan's tests: frame bounds, and the exit status carried.

#include <gtest/gtest.h>

#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "ilmarinen/ssh/frame.h"

namespace ilmarinen::ssh {
namespace {

using ByteVector = std::vector<uint8_t>;

ByteVector bytes(std::string_view text) { return ByteVector(text.begin(), text.end()); }

ByteVector header(uint8_t type, uint32_t length) {
  return {type, static_cast<uint8_t>(length >> 24), static_cast<uint8_t>(length >> 16), static_cast<uint8_t>(length >> 8), static_cast<uint8_t>(length)};
}

ByteVector concat(std::initializer_list<ByteVector> parts) {
  ByteVector out;
  for (const auto& part : parts) out.insert(out.end(), part.begin(), part.end());
  return out;
}

std::vector<Frame> read_all(FrameReader& reader, std::span<const uint8_t> wire) {
  reader.feed(wire);
  std::vector<Frame> out;
  while (auto frame = reader.next()) out.push_back(std::move(*frame));
  return out;
}

TEST(SshFrame, TheWireFormIsTypeLengthData) {
  EXPECT_EQ(encode_data(bytes("abc")), concat({header(1, 3), bytes("abc")}));
  EXPECT_EQ(encode_eof(), header(2, 0));
  EXPECT_EQ(encode_err(bytes("no")), concat({header(3, 2), bytes("no")}));
  EXPECT_EQ(encode_exit(128), concat({header(4, 1), ByteVector{128}}));
}

TEST(SshFrame, TheHelpersFramesAreReadBack) {
  FrameReader reader(Sender::helper);
  const auto frames = read_all(reader, concat({encode_data(bytes("0014command=ls-refs")), encode_data(bytes("0000")), encode_eof()}));
  ASSERT_EQ(frames.size(), 3u);
  EXPECT_EQ(frames[0], (Frame{FrameType::data, bytes("0014command=ls-refs")}));
  EXPECT_EQ(frames[1], (Frame{FrameType::data, bytes("0000")}));
  EXPECT_EQ(frames[2], (Frame{FrameType::eof, {}}));
  EXPECT_TRUE(reader.ended());
}

TEST(SshFrame, TheDaemonsFramesAreReadBack) {
  FrameReader reader(Sender::daemon);
  const auto frames = read_all(reader, concat({encode_data(bytes("pack")), encode_err(bytes("remote: hi\n")), encode_exit(0)}));
  ASSERT_EQ(frames.size(), 3u);
  EXPECT_EQ(frames[0], (Frame{FrameType::data, bytes("pack")}));
  EXPECT_EQ(frames[1], (Frame{FrameType::err, bytes("remote: hi\n")}));
  EXPECT_EQ(frames[2], (Frame{FrameType::exit, ByteVector{0}}));
  EXPECT_TRUE(reader.ended());
}

TEST(SshFrame, TheExitStatusIsCarried) {
  for (const int status : {0, 1, 128, 255}) {
    FrameReader reader(Sender::daemon);
    const auto frames = read_all(reader, encode_exit(static_cast<uint8_t>(status)));
    ASSERT_EQ(frames.size(), 1u);
    EXPECT_EQ(exit_status(frames[0]), status);
  }
}

TEST(SshFrame, FramesArriveInPiecesOfAnySize) {
  const ByteVector wire = concat({encode_data(bytes("hello")), encode_err(bytes("e")), encode_data(ByteVector(1000, 7)), encode_exit(3)});
  FrameReader whole(Sender::daemon);
  const auto expected = read_all(whole, wire);
  FrameReader bytewise(Sender::daemon);
  std::vector<Frame> got;
  for (const uint8_t byte : wire) {
    const ByteVector one{byte};
    for (auto& frame : read_all(bytewise, one)) got.push_back(std::move(frame));
  }
  EXPECT_EQ(got, expected);
  EXPECT_EQ(got.size(), 4u);
}

TEST(SshFrame, SixtyFourKibibytesIsTheLargestPayload) {
  EXPECT_EQ(max_frame_payload, 65536u);
  const ByteVector largest(max_frame_payload, 'x');
  FrameReader reader(Sender::helper);
  const auto frames = read_all(reader, encode_data(largest));
  ASSERT_EQ(frames.size(), 1u);
  EXPECT_EQ(frames[0].payload.size(), max_frame_payload);
  EXPECT_THROW(encode_data(ByteVector(max_frame_payload + 1, 'x')), std::invalid_argument);
  EXPECT_THROW(encode_err(ByteVector(max_frame_payload + 1, 'x')), std::invalid_argument);
}

TEST(SshFrame, ALengthPastTheLargestIsRefusedFromItsHeader) {
  // Refused on the header alone, before any of the claimed data is held.
  FrameReader reader(Sender::helper);
  EXPECT_THROW(reader.feed(header(1, max_frame_payload + 1)), MalformedFrame);
  FrameReader huge(Sender::daemon);
  EXPECT_THROW(huge.feed(header(1, 0xffffffffu)), MalformedFrame);
}

TEST(SshFrame, EmptyDataIsNeitherWrittenNorRead) {
  EXPECT_THROW(encode_data(ByteVector{}), std::invalid_argument);
  EXPECT_THROW(encode_err(ByteVector{}), std::invalid_argument);
  FrameReader helper(Sender::helper);
  EXPECT_THROW(helper.feed(header(1, 0)), MalformedFrame);
  FrameReader daemon(Sender::daemon);
  EXPECT_THROW(daemon.feed(header(3, 0)), MalformedFrame);
}

TEST(SshFrame, EofAndExitHaveTheirOwnLengths) {
  FrameReader eof(Sender::helper);
  EXPECT_THROW(eof.feed(concat({header(2, 1), ByteVector{0}})), MalformedFrame);
  for (const uint32_t length : {0u, 2u}) {
    FrameReader exit(Sender::daemon);
    EXPECT_THROW(exit.feed(concat({header(4, length), ByteVector(length, 0)})), MalformedFrame);
  }
}

TEST(SshFrame, UnknownTypesAreRefused) {
  for (const int type : {0, 5, 0x7f, 0xff}) {
    SCOPED_TRACE(type);
    FrameReader reader(Sender::daemon);
    EXPECT_THROW(reader.feed(concat({header(static_cast<uint8_t>(type), 1), ByteVector{0}})), MalformedFrame);
  }
}

TEST(SshFrame, EachSideSendsOnlyItsOwnTypes) {
  FrameReader from_helper(Sender::helper);
  EXPECT_THROW(from_helper.feed(encode_err(bytes("x"))), MalformedFrame);
  FrameReader exit_from_helper(Sender::helper);
  EXPECT_THROW(exit_from_helper.feed(encode_exit(0)), MalformedFrame);
  FrameReader from_daemon(Sender::daemon);
  EXPECT_THROW(from_daemon.feed(encode_eof()), MalformedFrame);
}

TEST(SshFrame, NothingFollowsTheLastFrame) {
  FrameReader helper(Sender::helper);
  EXPECT_THROW(helper.feed(concat({encode_eof(), encode_data(bytes("x"))})), MalformedFrame);
  FrameReader daemon(Sender::daemon);
  EXPECT_THROW(daemon.feed(concat({encode_exit(0), ByteVector{1}})), MalformedFrame);
  FrameReader twice(Sender::daemon);
  EXPECT_THROW(twice.feed(concat({encode_exit(0), encode_exit(1)})), MalformedFrame);
}

TEST(SshFrame, AReaderThatRefusedIsSpent) {
  FrameReader reader(Sender::helper);
  EXPECT_THROW(reader.feed(header(9, 1)), MalformedFrame);
  EXPECT_THROW(reader.feed(encode_data(bytes("x"))), MalformedFrame);
}

TEST(SshFrame, OnlyOneFramesBytesAreHeld) {
  FrameReader reader(Sender::helper);
  const ByteVector wire = encode_data(ByteVector(max_frame_payload, 'x'));
  reader.feed(std::span(wire).first(wire.size() - 1));
  EXPECT_EQ(reader.pending(), wire.size() - 1);
  EXPECT_FALSE(reader.next().has_value());
  EXPECT_FALSE(reader.ended());
}

}  // namespace
}  // namespace ilmarinen::ssh
