//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A streamed answer and its backpressure (design, sections 4.5 and 6.4: a
// clone's pack streamed, never held whole; discipline 5), over any transport:
// smart HTTP's exchange and SSH's stream (6.3) each give it an AnswerWriter.
// A sans-IO command writes its response to a sink as it is made, which cannot
// wait; the bytes go to the outbox, which writes them one piece at a time.
// The command makes bytes only when given the stored ranges it asked for, so
// the outbox holds the reads back instead (gated()): a read is let go only
// while fewer than `high_water` bytes wait to be written. What waits is then
// bounded by `high_water` and what the command makes from the reads already
// in flight, which its own bound (ReaderLimits::in_flight) caps.
//
// The answer's head goes with the first bytes, or at end() when there were
// none. A write the client does not take fails the outbox: the reads held
// back, and every later one, fail at once, so the command ends rather than
// waiting for its deadline. abort() cuts the stream without ending the
// answer, so a client reading a raw pack sees it cut short. The writer is
// let go once the answer ends, fails or is aborted.
//
// Thread-safe: append() from whichever thread the command runs on, and the
// writer's completions from its own. Lock order: the outbox's lock is never
// held while the writer or a held-back read is called.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "ilmarinen/repo/serve.h"

namespace ilmarinen::repo {

// Where an answer's bytes go: the port the outbox writes through. begin and
// write complete once each, with false when the client will take no more;
// the outbox calls one at a time and nothing after a false.
class AnswerWriter {
 public:
  virtual ~AnswerWriter() = default;
  // The answer's head (HTTP's status and headers; nothing on a stream).
  virtual void begin(std::function<void(bool ok)> done) = 0;
  virtual void write(std::string bytes, std::function<void(bool ok)> done) = 0;
  // The answer is complete.
  virtual void end() = 0;
  // The stream is cut: the answer is not ended.
  virtual void abort() = 0;
};

class Outbox : public std::enable_shared_from_this<Outbox> {
 public:
  Outbox(std::shared_ptr<AnswerWriter> writer, size_t high_water, size_t write_bytes = size_t{1} << 18);

  // The answer's next bytes.
  void append(std::string_view bytes);
  // `go` once fewer than high_water bytes wait, at once (inline) if they do
  // now: true, or false once the outbox has failed.
  void when_room(std::function<void(bool ok)> go);
  // Ends the answer once everything appended is written.
  void end();
  // Cuts the stream: what waits is dropped and the answer is not ended.
  void abort();

  bool failed() const;
  // Bytes appended so far.
  uint64_t appended() const;

  // `source` with each read held back until there is room, and failed once
  // the outbox has.
  static RangeSource gated(RangeSource source, std::shared_ptr<Outbox> outbox);

 private:
  void pump();
  void wrote(bool ok);

  const size_t _high_water;
  const size_t _write_bytes;
  mutable dannan::contract::Mutex _mutex;
  std::deque<std::string> _pending DANNAN_GUARDED_BY(_mutex);
  // Bytes appended and not yet written; of them, those in the write under way.
  size_t _waiting DANNAN_GUARDED_BY(_mutex) = 0;
  size_t _in_write DANNAN_GUARDED_BY(_mutex) = 0;
  uint64_t _appended DANNAN_GUARDED_BY(_mutex) = 0;
  std::vector<std::function<void(bool)>> _held DANNAN_GUARDED_BY(_mutex);
  bool _began DANNAN_GUARDED_BY(_mutex) = false;
  bool _writing DANNAN_GUARDED_BY(_mutex) = false;
  bool _ending DANNAN_GUARDED_BY(_mutex) = false;
  bool _ended DANNAN_GUARDED_BY(_mutex) = false;
  bool _failed DANNAN_GUARDED_BY(_mutex) = false;
  // Held until the answer ends, fails or is aborted.
  std::shared_ptr<AnswerWriter> _writer DANNAN_GUARDED_BY(_mutex);
};

}  // namespace ilmarinen::repo
