//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <boost/asio/io_context.hpp>
#include <functional>
#include <map>
#include <memory>
#include <string>

#include "dannan/config/config.h"
#include "dannan/contract/time_source.h"
#include "dannan/dns/resolver.h"
#include "dannan/http/client.h"
#include "dannan/listen/connector.h"
#include "dannan/storage/file_system.h"
#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli {

// The real side of each port (cli/ports.h), made by the program's root alone.

// Over Dannan's HTTP client, which checks a certificate against the roots
// `trust` gives. The resolver is asked for at the first request and the roots
// at the first over TLS, so that a command that sends none needs neither DNS
// settings nor a bundle of roots. The context must be run by nothing else. All
// must outlive it.
class HttpRequester : public Requester {
 public:
  using Trust = std::function<std::shared_ptr<const dannan::listen::ClientTrust>()>;
  HttpRequester(boost::asio::io_context& context, std::function<dannan::dns::Resolver&()> resolver, Trust trust, dannan::http::ClientOptions options,
                const dannan::contract::TimeSource& time);
  dannan::contract::Outcome<dannan::http::ClientResponse> send(dannan::http::ClientRequest request, const Allowance& allowance) override;

 private:
  boost::asio::io_context& _context;
  std::function<dannan::dns::Resolver&()> _resolver;
  Trust _trust;
  dannan::http::ClientOptions _options;
  const dannan::contract::TimeSource& _time;
};

// A file that is a symbolic link is replaced where it points, so one kept
// elsewhere stays linked. `files` must outlive it.
class DiskFiles : public Files {
 public:
  explicit DiskFiles(dannan::storage::FileSystem& files);
  std::optional<std::string> read(const std::filesystem::path& path, size_t limit) override;
  void replace(const std::filesystem::path& path, std::string_view contents) override;
  std::unique_ptr<NewFile> create(const std::filesystem::path& path) override;

 private:
  dannan::storage::FileSystem& _files;
};

// Whether output may be coloured, by gh's rule: CLICOLOR_FORCE, unless "0",
// colours it whatever else is set; a non-empty NO_COLOR or CLICOLOR=0 refuses
// it; otherwise it is coloured where it goes to a terminal.
bool colour_wanted(const dannan::config::Environment& environment, bool to_terminal);

// Over three open descriptors, which stay their owner's, and the environment,
// which must outlive it, for colour. Nothing is held back on the way out. What could not be written to the output throws
// std::runtime_error; to the error stream it is let go, there being nowhere
// left to say so.
class StreamTerminal : public Terminal {
 public:
  StreamTerminal(int input, int output, int error, const dannan::config::Environment& environment);
  bool input_is_terminal() const override;
  bool output_is_terminal() const override;
  bool output_is_exposed() const override;
  std::optional<size_t> width() const override;
  bool colour() const override;
  void out(std::string_view text) override;
  void error(std::string_view text) override;
  std::string read_all(size_t limit) override;
  std::optional<std::string> read_line(size_t limit) override;

 private:
  // Takes in what there is; false at the end of input.
  bool fill();

  int _input;
  int _output;
  int _error;
  const dannan::config::Environment& _environment;
  // Read and not yet asked for.
  std::string _read;
};

// Finds the program on the PATH. A program ended by a signal has the status a
// shell gives it, 128 and the signal. Its error stream is always this
// program's own. Throws std::runtime_error when it cannot be run.
class ProcessRunner : public Runner {
 public:
  int run(const std::vector<std::string>& words) override;
  Ended capture(const std::vector<std::string>& words, size_t limit) override;
};

// Finds the program on the PATH, and gives it a pipe to read; its output and its
// error stream are this program's own. While this waits for it, an interrupt or
// a quit from the keyboard is the pager's, not this program's: `less` stops a
// search with it. One not finished is told that there is no more, and not waited for.
class ProcessPager : public Pager {
 public:
  ProcessPager() = default;
  ~ProcessPager() override;
  ProcessPager(const ProcessPager&) = delete;
  ProcessPager& operator=(const ProcessPager&) = delete;
  void start(const std::vector<std::string>& words, const std::map<std::string, std::string>& environment) override;
  void write(std::string_view text) override;
  void finish() override;

 private:
  void close();

  int _to = -1;
  pid_t _child = -1;
};

// The zone the system's TZ names, or its default, read once when made. The
// abbreviations it knows are the ones it shows on 1 January and 1 July of each
// year from 1970 to 2037, which covers every rule a zone has used since
// abbreviations settled, as Go asks of its Local zone.
class SystemTimeZone : public TimeZone {
 public:
  SystemTimeZone();
  Zone at(int64_t unix_seconds) const override;
  bool knows(std::string_view abbreviation) const override;

 private:
  std::vector<std::string> _known;
};

// This process's environment. An entry with no name is left out.
class SystemVariables : public Variables {
 public:
  std::map<std::string, std::string> all() const override;
};

// A thread of its own for each body, its stack as large as was asked; the
// pages of it are the system's until they are used.
class ThreadStack : public DeepStack {
 public:
  void run(size_t bytes, const std::function<void()>& body) override;
};

// This program's own path, for git to run it by; `name`, what it was started
// as, where the system does not say.
std::string program_path(const std::string& name);

}  // namespace ilmarinen::cli
