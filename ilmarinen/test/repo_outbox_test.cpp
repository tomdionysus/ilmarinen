//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The outbox (design 4.5 and 6.4, discipline 5) over any writer, so smart
// HTTP and SSH (design 6.3) share one backpressure: the answer's head goes
// with its first bytes, or at its end when there are none; pieces are
// written one at a time, each up to the write size; a read is held back
// while high water waits and let go when a write takes it below; a write the
// client does not take fails every held read and every later one; abort()
// tells the writer to cut the stream rather than end the answer.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "ilmarinen/repo/outbox.h"

namespace ilmarinen::repo {
namespace {

// Records what the outbox asks of it; each begin and write completes only
// when the test says.
struct FakeWriter : AnswerWriter {
  std::vector<std::string> calls;
  std::function<void(bool)> pending;

  void begin(std::function<void(bool ok)> done) override {
    calls.emplace_back("begin");
    pending = std::move(done);
  }
  void write(std::string bytes, std::function<void(bool ok)> done) override {
    calls.push_back("write " + bytes);
    pending = std::move(done);
  }
  void end() override { calls.emplace_back("end"); }
  void abort() override { calls.emplace_back("abort"); }

  // The last call, or nothing.
  std::string last() const { return calls.empty() ? std::string() : calls.back(); }

  // Completes the begin or write under way.
  void complete(bool ok = true) {
    if (!pending) {
      ADD_FAILURE() << "nothing is being written";
      return;
    }
    auto done = std::move(pending);
    pending = nullptr;
    done(ok);
  }
};

TEST(OutboxTest, TheHeadGoesWithTheFirstBytesAndPiecesAreWrittenOneAtATime) {
  auto writer = std::make_shared<FakeWriter>();
  auto outbox = std::make_shared<Outbox>(writer, 1000, 4);
  EXPECT_TRUE(writer->calls.empty()) << "no head before any bytes";
  outbox->append("ab");
  outbox->append("cd");
  outbox->append("ef");
  EXPECT_EQ(writer->calls, (std::vector<std::string>{"begin"}));
  writer->complete();
  EXPECT_EQ(writer->last(), "write abcd") << "pieces joined up to the write size";
  outbox->end();
  writer->complete();
  EXPECT_EQ(writer->last(), "write ef");
  writer->complete();
  EXPECT_EQ(writer->calls, (std::vector<std::string>{"begin", "write abcd", "write ef", "end"}));
  EXPECT_EQ(outbox->appended(), 6u);
  EXPECT_FALSE(outbox->failed());
}

TEST(OutboxTest, AnAnswerOfNothingIsItsHeadAndItsEnd) {
  auto writer = std::make_shared<FakeWriter>();
  auto outbox = std::make_shared<Outbox>(writer, 1000);
  outbox->end();
  writer->complete();
  EXPECT_EQ(writer->calls, (std::vector<std::string>{"begin", "end"}));
}

TEST(OutboxTest, AReadIsHeldBackWhileHighWaterWaits) {
  auto writer = std::make_shared<FakeWriter>();
  auto outbox = std::make_shared<Outbox>(writer, 4, 2);
  outbox->append("abcd");
  std::vector<bool> let_go;
  outbox->when_room([&](bool ok) { let_go.push_back(ok); });
  EXPECT_TRUE(let_go.empty()) << "four bytes wait, at high water";
  writer->complete();  // the head
  EXPECT_TRUE(let_go.empty());
  writer->complete();  // "abcd" written
  EXPECT_EQ(let_go, (std::vector<bool>{true}));
  outbox->when_room([&](bool ok) { let_go.push_back(ok); });
  EXPECT_EQ(let_go, (std::vector<bool>{true, true})) << "nothing waits: at once";
}

TEST(OutboxTest, AWriteNotTakenFailsEveryHeldReadAndEveryLaterOne) {
  auto writer = std::make_shared<FakeWriter>();
  auto outbox = std::make_shared<Outbox>(writer, 2);
  outbox->append("abc");
  std::vector<bool> let_go;
  outbox->when_room([&](bool ok) { let_go.push_back(ok); });
  writer->complete();       // the head
  writer->complete(false);  // the client does not take the write
  EXPECT_EQ(let_go, (std::vector<bool>{false}));
  EXPECT_TRUE(outbox->failed());
  outbox->when_room([&](bool ok) { let_go.push_back(ok); });
  EXPECT_EQ(let_go, (std::vector<bool>{false, false}));
  outbox->append("more");
  outbox->end();
  EXPECT_EQ(writer->calls, (std::vector<std::string>{"begin", "write abc"})) << "nothing after the failure, and no end";
}

TEST(OutboxTest, AbortCutsTheStreamRatherThanEndingTheAnswer) {
  auto writer = std::make_shared<FakeWriter>();
  auto outbox = std::make_shared<Outbox>(writer, 2);
  outbox->append("abc");
  std::vector<bool> let_go;
  outbox->when_room([&](bool ok) { let_go.push_back(ok); });
  outbox->abort();
  EXPECT_EQ(let_go, (std::vector<bool>{false}));
  EXPECT_EQ(writer->calls, (std::vector<std::string>{"begin", "abort"}));
  outbox->end();
  EXPECT_EQ(writer->last(), "abort") << "an aborted answer is never ended";
}

TEST(OutboxTest, AGatedReadWaitsForRoomAndFailsOnceTheClientStopsReading) {
  boost::asio::io_context io;
  auto writer = std::make_shared<FakeWriter>();
  auto outbox = std::make_shared<Outbox>(writer, 2);
  int asked = 0;
  RangeSource source = [&](const Range&, std::chrono::milliseconds, boost::asio::any_io_executor on, std::function<void(RangeRead)> done) {
    ++asked;
    boost::asio::post(on, [done = std::move(done)] { done(RangeRead{true, {1, 2, 3}, {}}); });
  };
  const auto gated = Outbox::gated(source, outbox);
  outbox->append("abc");
  std::vector<RangeRead> reads;
  gated(Range{}, std::chrono::seconds(1), io.get_executor(), [&](RangeRead read) { reads.push_back(std::move(read)); });
  io.run();
  io.restart();
  EXPECT_EQ(asked, 0) << "held back at high water";
  writer->complete();  // the head
  writer->complete();  // "abc"
  io.run();
  io.restart();
  ASSERT_EQ(reads.size(), 1u);
  EXPECT_TRUE(reads[0].finished);
  outbox->append("abc");
  gated(Range{}, std::chrono::seconds(1), io.get_executor(), [&](RangeRead read) { reads.push_back(std::move(read)); });
  writer->complete(false);
  io.run();
  ASSERT_EQ(reads.size(), 2u);
  EXPECT_FALSE(reads[1].finished);
  EXPECT_EQ(reads[1].why, "the client is no longer reading");
  EXPECT_EQ(asked, 1);
}

}  // namespace
}  // namespace ilmarinen::repo
