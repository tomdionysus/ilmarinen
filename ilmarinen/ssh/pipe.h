//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The byte stream an SSH session runs over (design, section 6.3;
// TODO/2026-12-07-ssh.md): the client's stdin, its stdout and stderr, and the
// exit status, as `ilmarinen-ssh serve` carries them between sshd and the
// daemon. The port the session is written against; the adapter is the
// upgraded connection's `ilmarinen-ssh/1` frames, and the tests' a fake.
//
// Contract. Every call completes once on the executor it was given, never
// inline. One read at a time, and one write (stdout or stderr) at a time;
// a read and a write may be under way together, the stream being full
// duplex. Each read and write has the pipe's no-progress deadline: one the
// stream has not taken, or not answered, by then fails. exit() is the last
// call, made once no write is under way; a read may be, and is abandoned.
// The pipe is its owner's, who closes the stream after exit().

#include <boost/asio/any_io_executor.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace ilmarinen::ssh {

struct PipeRead {
  // False when the stream broke or made no progress by its deadline.
  bool finished = false;
  // At least one byte; none once stdin has ended.
  std::string bytes;
  std::string why;
};

class Pipe {
 public:
  virtual ~Pipe() = default;
  // stdin's next bytes, at most `max`.
  virtual void read(size_t max, boost::asio::any_io_executor executor, std::function<void(PipeRead)> done) = 0;
  // `bytes` to stdout: true once the stream has taken them all, false when
  // it will take no more.
  virtual void write(std::string bytes, boost::asio::any_io_executor executor, std::function<void(bool ok)> done) = 0;
  // `bytes` to stderr, as write().
  virtual void error(std::string bytes, boost::asio::any_io_executor executor, std::function<void(bool ok)> done) = 0;
  // The session's exit status, last.
  virtual void exit(uint8_t status, boost::asio::any_io_executor executor, std::function<void(bool ok)> done) = 0;
};

}  // namespace ilmarinen::ssh
