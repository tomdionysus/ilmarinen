//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/system.h"

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <stdexcept>
#include <system_error>
#include <utility>

#include "dannan/identity/durable_file.h"

extern char** environ;

namespace ilmarinen::cli {
namespace {

constexpr size_t chunk_bytes = size_t{64} << 10;

std::string reason(int number) { return std::generic_category().message(number); }

class Descriptor {
 public:
  explicit Descriptor(int fd) : _fd(fd) {}
  ~Descriptor() { close(); }
  Descriptor(const Descriptor&) = delete;
  Descriptor& operator=(const Descriptor&) = delete;
  int get() const noexcept { return _fd; }
  void close() {
    if (_fd >= 0) ::close(_fd);
    _fd = -1;
  }

 private:
  int _fd;
};

// A descriptor shared with another program may have been made non-blocking.
void wait_for(int fd, short events) {
  pollfd ready{fd, events, 0};
  while (::poll(&ready, 1, -1) < 0 && errno == EINTR) {
  }
}

// What there is to read, at most a chunk, added to `out`; zero at the end,
// less than zero with errno set when it cannot be read.
ssize_t read_some(int fd, std::string& out) {
  const size_t before = out.size();
  out.resize(before + chunk_bytes);
  ssize_t got = 0;
  for (;;) {
    got = ::read(fd, out.data() + before, chunk_bytes);
    if (got >= 0) break;
    if (errno == EAGAIN || errno == EWOULDBLOCK) {
      wait_for(fd, POLLIN);
    } else if (errno != EINTR) {
      break;
    }
  }
  const int number = errno;
  out.resize(before + static_cast<size_t>(got > 0 ? got : 0));
  errno = number;
  return got;
}

// Zero, or the number of what stopped it.
int write_all(int fd, std::string_view text) {
  while (!text.empty()) {
    const ssize_t put = ::write(fd, text.data(), text.size());
    if (put >= 0) {
      text.remove_prefix(static_cast<size_t>(put));
    } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
      wait_for(fd, POLLOUT);
    } else if (errno != EINTR) {
      return errno;
    }
  }
  return 0;
}

// `output`, when it is one, becomes the program's standard output.
pid_t start(const std::vector<std::string>& words, std::optional<int> output) {
  if (words.empty()) throw std::invalid_argument("no program to run");
  std::vector<char*> arguments;
  arguments.reserve(words.size() + 1);
  for (const auto& word : words) arguments.push_back(const_cast<char*>(word.c_str()));
  arguments.push_back(nullptr);
  posix_spawn_file_actions_t actions;
  int failed = ::posix_spawn_file_actions_init(&actions);
  if (failed != 0) throw std::runtime_error("cannot run " + words[0] + ": " + reason(failed));
  if (output) failed = ::posix_spawn_file_actions_adddup2(&actions, *output, STDOUT_FILENO);
  pid_t child = -1;
  if (failed == 0) failed = ::posix_spawnp(&child, arguments[0], &actions, nullptr, arguments.data(), environ);
  ::posix_spawn_file_actions_destroy(&actions);
  if (failed != 0) throw std::runtime_error("cannot run " + words[0] + ": " + reason(failed));
  return child;
}

int wait_for_end(pid_t child) {
  int status = 0;
  while (::waitpid(child, &status, 0) < 0) {
    if (errno != EINTR) throw std::runtime_error("cannot wait for a program: " + reason(errno));
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

}  // namespace

HttpRequester::HttpRequester(boost::asio::io_context& context, std::function<dannan::dns::Resolver&()> resolver, dannan::http::ClientOptions options,
                             const dannan::contract::TimeSource& time)
    : _context(context), _resolver(std::move(resolver)), _options(std::move(options)), _time(time) {}

dannan::contract::Outcome<dannan::http::ClientResponse> HttpRequester::send(dannan::http::ClientRequest request, const Allowance& allowance) {
  auto options = _options;
  options.answer_limit = allowance.answer;
  options.redirects = 0;
  dannan::http::Client client(_context.get_executor(), _resolver(), std::move(options), &_time);
  std::optional<dannan::contract::Outcome<dannan::http::ClientResponse>> out;
  client.send(std::move(request), allowance.deadline, _context.get_executor(),
              [&out](dannan::contract::Outcome<dannan::http::ClientResponse> answer) { out.emplace(std::move(answer)); });
  _context.restart();
  while (!out && _context.run_one() != 0) {
  }
  if (!out) throw std::logic_error("the HTTP client ended without an answer");
  return std::move(*out);
}

DiskFiles::DiskFiles(dannan::storage::FileSystem& files) : _files(files) {}

std::optional<std::string> DiskFiles::read(const std::filesystem::path& path, size_t limit) {
  Descriptor file(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
  if (file.get() < 0) {
    if (errno == ENOENT || errno == ENOTDIR) return std::nullopt;
    throw std::runtime_error("cannot read " + path.string() + ": " + reason(errno));
  }
  std::string out;
  for (;;) {
    const ssize_t got = read_some(file.get(), out);
    if (got < 0) throw std::runtime_error("cannot read " + path.string() + ": " + reason(errno));
    if (out.size() > limit) throw std::runtime_error("cannot read " + path.string() + ": it is longer than " + std::to_string(limit) + " bytes");
    if (got == 0) return out;
  }
}

void DiskFiles::replace(const std::filesystem::path& path, std::string_view contents) {
  std::error_code ignored;
  auto real = std::filesystem::weakly_canonical(path, ignored);
  dannan::identity::durable_replace_file(ignored ? path : real, contents, _files, 0700, 0600);
}

StreamTerminal::StreamTerminal(int input, int output, int error) : _input(input), _output(output), _error(error) {}

bool StreamTerminal::input_is_terminal() const { return ::isatty(_input) == 1; }

bool StreamTerminal::output_is_terminal() const { return ::isatty(_output) == 1; }

std::optional<size_t> StreamTerminal::width() const {
  if (!output_is_terminal()) return std::nullopt;
  winsize size{};
  // A terminal that does not know its size is taken for 80 columns.
  if (::ioctl(_output, TIOCGWINSZ, &size) != 0 || size.ws_col == 0) return 80;
  return size.ws_col;
}

void StreamTerminal::out(std::string_view text) {
  if (const int failed = write_all(_output, text); failed != 0) throw std::runtime_error("cannot write to standard output: " + reason(failed));
}

void StreamTerminal::error(std::string_view text) { write_all(_error, text); }

bool StreamTerminal::fill() {
  const ssize_t got = read_some(_input, _read);
  if (got < 0) throw std::runtime_error("cannot read standard input: " + reason(errno));
  return got > 0;
}

std::string StreamTerminal::read_all(size_t limit) {
  bool more = true;
  while (more && _read.size() <= limit) more = fill();
  if (_read.size() > limit) throw std::runtime_error("standard input is longer than " + std::to_string(limit) + " bytes");
  return std::exchange(_read, {});
}

std::optional<std::string> StreamTerminal::read_line(size_t limit) {
  size_t searched = 0;
  size_t end = std::string::npos;
  bool more = true;
  while ((end = _read.find('\n', searched)) == std::string::npos && more && _read.size() <= limit) {
    searched = _read.size();
    more = fill();
  }
  if (end == std::string::npos && _read.empty()) return std::nullopt;
  std::string line = _read.substr(0, end);
  if (line.size() > limit) throw std::runtime_error("a line of standard input is longer than " + std::to_string(limit) + " bytes");
  _read.erase(0, end == std::string::npos ? end : end + 1);
  if (line.ends_with('\r')) line.pop_back();
  return line;
}

int ProcessRunner::run(const std::vector<std::string>& words) { return wait_for_end(start(words, std::nullopt)); }

Runner::Ended ProcessRunner::capture(const std::vector<std::string>& words, size_t limit) {
  int ends[2] = {-1, -1};
  if (::pipe(ends) != 0) throw std::runtime_error("cannot run a program: " + reason(errno));
  Descriptor from(ends[0]);
  Descriptor to(ends[1]);
  for (const int fd : ends) ::fcntl(fd, F_SETFD, FD_CLOEXEC);
  const pid_t child = start(words, to.get());
  to.close();
  Ended ended;
  ssize_t got = 0;
  while ((got = read_some(from.get(), ended.out)) > 0 && ended.out.size() <= limit) {
  }
  const int number = errno;
  if (got != 0) ::kill(child, SIGTERM);
  from.close();
  ended.status = wait_for_end(child);
  if (got < 0) throw std::runtime_error("cannot read what " + words[0] + " says: " + reason(number));
  if (got > 0) throw std::runtime_error(words[0] + " said more than " + std::to_string(limit) + " bytes");
  return ended;
}

std::string program_path(const std::string& name) {
  std::error_code failed;
  const auto path = std::filesystem::read_symlink("/proc/self/exe", failed);
  return failed ? name : path.string();
}

}  // namespace ilmarinen::cli
