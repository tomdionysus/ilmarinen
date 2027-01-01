//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/contract/completion.h"
#include "dannan/contract/time_source.h"
#include "dannan/http/client.h"

namespace ilmarinen::cli {

// What `ilm` reaches outside itself, each with one real adapter beside the
// program's root and a fake in the tests. The environment is Dannan's
// (dannan/config/config.h). A command runs on one thread and does one thing at
// a time, so each call here waits for its answer; none is thread-safe.

// The forge's HTTP API. Follows no redirect: a token is for the host it was
// given for. Waits on the network, at most the deadline.
class Requester {
 public:
  struct Allowance {
    std::chrono::milliseconds deadline;
    // The longest answer taken, in bytes.
    uint64_t answer;
  };
  virtual ~Requester() = default;
  virtual dannan::contract::Outcome<dannan::http::ClientResponse> send(dannan::http::ClientRequest request, const Allowance& allowance) = 0;
};

// Time let pass before something is asked again. Waits for all of it; what it
// stands on is read by the caller from its own steady time.
class Pause {
 public:
  virtual ~Pause() = default;
  virtual void wait(std::chrono::milliseconds length) = 0;
};

// A file just made, empty, and its owner's alone. Unless it is kept it is
// removed when this ends, so that what failed leaves nothing in the way.
class NewFile {
 public:
  virtual ~NewFile() = default;
  // Writes all of it, on the disk when this returns. Once.
  virtual void keep(std::string_view contents) = 0;
};

// The files a command reads and writes. Waits on the disk. Failures are
// std::runtime_error, naming the path and never what is in it.
class Files {
 public:
  virtual ~Files() = default;
  // All of a file; nothing when there is none. One longer than `limit` fails.
  virtual std::optional<std::string> read(const std::filesystem::path& path, size_t limit) = 0;
  // The whole file at once or not at all, its owner's alone to read.
  virtual void replace(const std::filesystem::path& path, std::string_view contents) = 0;
  // A new file. Fails when anything has the name, a symbolic link included, and
  // leaves that as it is.
  virtual std::unique_ptr<NewFile> create(const std::filesystem::path& path) = 0;
};

// The standard streams.
class Terminal {
 public:
  virtual ~Terminal() = default;
  virtual bool input_is_terminal() const = 0;
  virtual bool output_is_terminal() const = 0;
  // Whether standard output is a file that others than its owner can read, so
  // that no secret is put there. Throws std::runtime_error when it cannot be told.
  virtual bool output_is_exposed() const = 0;
  // Columns; nothing when standard output is no terminal.
  virtual std::optional<size_t> width() const = 0;
  // Whether what is printed may be coloured.
  virtual bool colour() const = 0;
  virtual void out(std::string_view text) = 0;
  virtual void error(std::string_view text) = 0;
  // Standard input to its end. More than `limit` fails (std::runtime_error).
  virtual std::string read_all(size_t limit) = 0;
  // A line of it, without its end; nothing at the end of input.
  virtual std::optional<std::string> read_line(size_t limit) = 0;
};

// Another program, which is git. Its arguments are passed as they are, never
// through a shell.
class Runner {
 public:
  struct Ended {
    int status = 0;
    std::string out;
  };
  virtual ~Runner() = default;
  // Runs it on this program's own streams, as `ilm repo clone` runs git.
  virtual int run(const std::vector<std::string>& words) = 0;
  // Runs it and takes its output, at most `limit` bytes.
  virtual Ended capture(const std::vector<std::string>& words, size_t limit) = 0;
};

// The pager reads no more: its user has seen enough. No std::runtime_error, so
// that nothing which turns those into a message takes it for a failure.
class PagerClosed : public std::exception {
 public:
  const char* what() const noexcept override { return "the pager was closed"; }
};

// A program that shows a long output a page at a time, on this program's own
// output. One is open at a time. Not thread-safe.
class Pager {
 public:
  virtual ~Pager() = default;
  // Starts it, with that environment and nothing else in it. Throws
  // std::runtime_error when it cannot be, and then none is open.
  virtual void start(const std::vector<std::string>& words, const std::map<std::string, std::string>& environment) = 0;
  // Waits for it to take the text, for as long as its user reads. Throws
  // PagerClosed when it takes no more.
  virtual void write(std::string_view text) = 0;
  // Tells it that there is no more, and waits for its user to leave it. How it
  // ended is nobody's concern.
  virtual void finish() = 0;
};

// The local time zone, as the system keeps it: what jq's localtime,
// strflocaltime and strptime's %Z read. Waits on nothing; thread-safe.
class TimeZone {
 public:
  struct Zone {
    int64_t east = 0;  // seconds east of UTC
    std::string abbreviation;
  };
  virtual ~TimeZone() = default;
  // The zone in force at an instant, in seconds since the Unix epoch.
  virtual Zone at(int64_t unix_seconds) const = 0;
  // Whether the zone is, or ever was, known by this abbreviation, as Go's
  // time package asks of its local zone when a time names one.
  virtual bool knows(std::string_view abbreviation) const = 0;
};

// Every environment variable at once, by name: what jq's `env` and `$ENV` are.
// One that is read by its name is read through Dannan's Environment. Waits on
// nothing; not to be read while another thread sets one.
class Variables {
 public:
  virtual ~Variables() = default;
  virtual std::map<std::string, std::string> all() const = 0;
};

// A stack as deep as what is run on it asks for.
class DeepStack {
 public:
  virtual ~DeepStack() = default;
  // Runs `body` on a stack of at least `bytes`, waits for it to end and hands
  // on what it throws. A stack that cannot be had is a std::runtime_error, and
  // then the body was not run.
  virtual void run(size_t bytes, const std::function<void()>& body) = 0;
};

// How far a filter may go before it is refused, each a setting.
struct JqLimits {
  size_t bytes = 0;        // its own length, and that of a string it makes by repeating one
  size_t depth = 0;        // levels of nesting in it
  size_t calls = 0;        // definitions called one inside another
  size_t value_depth = 0;  // levels of nesting in a value it makes
};

// Where a filter or a template runs: the wall clock for now, the local zone
// for the time of day there, the environment, a filter's stack, and its
// limits, read when a filter is made and not before, so that a setting that
// cannot be read stops nothing else.
struct Surroundings {
  const dannan::contract::WallClock& wall;
  const TimeZone& zone;
  const Variables& variables;
  DeepStack& stack;
  std::function<JqLimits()> jq_limits;
};

}  // namespace ilmarinen::cli
