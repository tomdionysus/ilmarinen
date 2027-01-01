//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/system.h"

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <ctime>
#include <exception>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <thread>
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

// What a program is started with in place of this one's own.
struct Given {
  std::optional<int> input = {};
  std::optional<int> output = {};
  const std::map<std::string, std::string>* environment = nullptr;
};

pid_t start(const std::vector<std::string>& words, const Given& given) {
  if (words.empty()) throw std::invalid_argument("no program to run");
  std::vector<char*> arguments;
  arguments.reserve(words.size() + 1);
  for (const auto& word : words) arguments.push_back(const_cast<char*>(word.c_str()));
  arguments.push_back(nullptr);
  std::vector<std::string> entries;
  std::vector<char*> variables;
  if (given.environment) {
    for (const auto& [name, value] : *given.environment) entries.push_back(name + "=" + value);
    for (auto& entry : entries) variables.push_back(entry.data());
    variables.push_back(nullptr);
  }
  posix_spawn_file_actions_t actions;
  int failed = ::posix_spawn_file_actions_init(&actions);
  if (failed != 0) throw std::runtime_error("cannot run " + words[0] + ": " + reason(failed));
  if (given.input) failed = ::posix_spawn_file_actions_adddup2(&actions, *given.input, STDIN_FILENO);
  if (failed == 0 && given.output) failed = ::posix_spawn_file_actions_adddup2(&actions, *given.output, STDOUT_FILENO);
  pid_t child = -1;
  if (failed == 0) failed = ::posix_spawnp(&child, arguments[0], &actions, nullptr, arguments.data(), given.environment ? variables.data() : environ);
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

// Both ends are closed in any program started, unless it is given one.
std::pair<int, int> open_pipe() {
  int ends[2] = {-1, -1};
  if (::pipe(ends) != 0) throw std::runtime_error("cannot run a program: " + reason(errno));
  for (const int fd : ends) ::fcntl(fd, F_SETFD, FD_CLOEXEC);
  return {ends[0], ends[1]};
}

// While one is held the keyboard's signals do not end this program, and a
// write that nobody will read fails instead of ending it.
class SignalsLeft {
 public:
  SignalsLeft() {
    struct sigaction ignored{};
    ignored.sa_handler = SIG_IGN;
    ::sigemptyset(&ignored.sa_mask);
    for (size_t i = 0; i < numbers.size(); ++i) ::sigaction(numbers[i], &ignored, &_before[i]);
  }
  ~SignalsLeft() {
    for (size_t i = 0; i < numbers.size(); ++i) ::sigaction(numbers[i], &_before[i], nullptr);
  }
  SignalsLeft(const SignalsLeft&) = delete;
  SignalsLeft& operator=(const SignalsLeft&) = delete;

 private:
  static constexpr std::array<int, 3> numbers{SIGINT, SIGQUIT, SIGPIPE};
  std::array<struct sigaction, 3> _before{};
};

// Named by its path: Dannan's file system removes by name.
class NewDiskFile : public NewFile {
 public:
  NewDiskFile(dannan::storage::FileSystem& files, std::filesystem::path path, std::unique_ptr<dannan::storage::File> file)
      : _files(files), _path(std::move(path)), _file(std::move(file)) {}
  ~NewDiskFile() override {
    // One that cannot be removed is let go: the failure that led here is what is told.
    if (!_kept) static_cast<void>(_files.remove(_path));
  }
  void keep(std::string_view contents) override {
    const auto check = [](const auto& result) {
      if (!result) throw std::runtime_error(dannan::storage::describe(result.error()));
    };
    check(_file->append({reinterpret_cast<const uint8_t*>(contents.data()), contents.size()}));
    check(_file->sync());
    check(_file->close());
    _kept = true;
  }

 private:
  dannan::storage::FileSystem& _files;
  std::filesystem::path _path;
  std::unique_ptr<dannan::storage::File> _file;
  bool _kept = false;
};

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

// Opened exclusively, which follows no symbolic link. Its name is made durable
// here, so that keep() has only the contents left to fail on.
std::unique_ptr<NewFile> DiskFiles::create(const std::filesystem::path& path) {
  auto opened = _files.open(path, dannan::storage::OpenMode::creating(true));
  if (!opened) {
    if (opened.error().kind == dannan::storage::ErrorClass::exists) {
      const auto there = _files.stat(path);
      const bool empty = there && there.value().type == dannan::storage::EntryType::file && there.value().size == 0;
      throw std::runtime_error(path.string() + " is already there, and is left as it was" +
                               (empty ? ": it is empty, as an interrupted command leaves it, and you may remove it if nothing is still writing it" : ""));
    }
    throw std::runtime_error(dannan::storage::describe(opened.error()));
  }
  auto out = std::make_unique<NewDiskFile>(_files, path, std::move(opened).value());
  const auto directory = path.has_parent_path() ? path.parent_path() : std::filesystem::path(".");
  if (const auto synced = _files.sync_directory(directory); !synced) throw std::runtime_error(dannan::storage::describe(synced.error()));
  return out;
}

bool colour_wanted(const dannan::config::Environment& environment, bool to_terminal) {
  if (const auto forced = environment.get("CLICOLOR_FORCE"); forced && *forced != "0") return true;
  if (const auto refused = environment.get("NO_COLOR"); refused && !refused->empty()) return false;
  if (environment.get("CLICOLOR") == "0") return false;
  return to_terminal;
}

StreamTerminal::StreamTerminal(int input, int output, int error, const dannan::config::Environment& environment)
    : _input(input), _output(output), _error(error), _environment(environment) {}

bool StreamTerminal::input_is_terminal() const { return ::isatty(_input) == 1; }

bool StreamTerminal::output_is_terminal() const { return ::isatty(_output) == 1; }

bool StreamTerminal::output_is_exposed() const {
  struct stat found{};
  if (::fstat(_output, &found) != 0) throw std::runtime_error("cannot write to standard output: " + reason(errno));
  return S_ISREG(found.st_mode) && (found.st_mode & (S_IRGRP | S_IROTH)) != 0;
}

std::optional<size_t> StreamTerminal::width() const {
  if (!output_is_terminal()) return std::nullopt;
  winsize size{};
  // A terminal that does not know its size is taken for 80 columns.
  if (::ioctl(_output, TIOCGWINSZ, &size) != 0 || size.ws_col == 0) return 80;
  return size.ws_col;
}

bool StreamTerminal::colour() const { return colour_wanted(_environment, output_is_terminal()); }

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

void SleepingPause::wait(std::chrono::milliseconds length) { std::this_thread::sleep_for(length); }

int ProcessRunner::run(const std::vector<std::string>& words) { return wait_for_end(start(words, {})); }

Runner::Ended ProcessRunner::capture(const std::vector<std::string>& words, size_t limit) {
  const auto [out, in] = open_pipe();
  Descriptor from(out);
  Descriptor to(in);
  const pid_t child = start(words, {.output = to.get()});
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

ProcessPager::~ProcessPager() { close(); }

void ProcessPager::start(const std::vector<std::string>& words, const std::map<std::string, std::string>& environment) {
  if (_child >= 0) throw std::logic_error("a pager is open already");
  const auto [out, in] = open_pipe();
  const Descriptor from(out);
  _to = in;
  try {
    _child = cli::start(words, {.input = from.get(), .environment = &environment});
  } catch (...) {
    close();
    throw;
  }
}

void ProcessPager::write(std::string_view text) {
  if (_to < 0) throw std::logic_error("no pager is open");
  const SignalsLeft left;
  const int failed = write_all(_to, text);
  if (failed == EPIPE) throw PagerClosed();
  if (failed != 0) throw std::runtime_error("cannot write to the pager: " + reason(failed));
}

void ProcessPager::finish() {
  if (_child < 0) return;
  const SignalsLeft left;
  close();
  wait_for_end(std::exchange(_child, -1));
}

void ProcessPager::close() {
  if (_to >= 0) ::close(_to);
  _to = -1;
}

std::map<std::string, std::string> SystemVariables::all() const {
  std::map<std::string, std::string> out;
  for (char** each = environ; each != nullptr && *each != nullptr; ++each) {
    const std::string_view entry(*each);
    const auto named = entry.find('=');
    if (named != std::string_view::npos && named > 0) out.insert_or_assign(std::string(entry.substr(0, named)), std::string(entry.substr(named + 1)));
  }
  return out;
}

SystemTimeZone::SystemTimeZone() {
  ::tzset();
  for (const char* name : {::tzname[0], ::tzname[1]}) {
    if (name && *name) _known.emplace_back(name);
  }
  for (int64_t year = 1970; year <= 2037; ++year) {
    for (const int64_t day : {int64_t{0}, int64_t{181}}) {
      // Days from 1970 to the year's first, by the Gregorian rule.
      const int64_t y = year - 1;
      const int64_t days = 365 * (year - 1970) + (y / 4 - 1969 / 4) - (y / 100 - 1969 / 100) + (y / 400 - 1969 / 400);
      auto zone = at((days + day) * 86400);
      if (std::find(_known.begin(), _known.end(), zone.abbreviation) == _known.end()) _known.push_back(std::move(zone.abbreviation));
    }
  }
}

TimeZone::Zone SystemTimeZone::at(int64_t unix_seconds) const {
  // Beyond what a struct tm's year holds, the zone at the edge, as Go keeps
  // the last rule for ever.
  constexpr int64_t edge = int64_t{1} << 55;
  const auto when = static_cast<std::time_t>(std::clamp(unix_seconds, -edge, edge));
  std::tm parts{};
  if (::localtime_r(&when, &parts) == nullptr) return Zone{0, "UTC"};
  return Zone{static_cast<int64_t>(parts.tm_gmtoff), parts.tm_zone ? parts.tm_zone : ""};
}

bool SystemTimeZone::knows(std::string_view abbreviation) const { return std::find(_known.begin(), _known.end(), abbreviation) != _known.end(); }

void ThreadStack::run(size_t bytes, const std::function<void()>& body) {
  struct Task {
    const std::function<void()>& body;
    std::exception_ptr thrown;
  } task{body, nullptr};
  const auto begin = [](void* given) -> void* {
    auto& its = *static_cast<Task*>(given);
    try {
      its.body();
    } catch (...) {
      its.thrown = std::current_exception();
    }
    return nullptr;
  };
  pthread_attr_t wanted;
  int failed = ::pthread_attr_init(&wanted);
  if (failed == 0) {
    pthread_t thread{};
    const size_t page = static_cast<size_t>(::sysconf(_SC_PAGESIZE));
    failed = ::pthread_attr_setstacksize(&wanted, bytes / page * page + page);
    if (failed == 0) failed = ::pthread_create(&thread, &wanted, begin, &task);
    ::pthread_attr_destroy(&wanted);
    if (failed == 0) failed = ::pthread_join(thread, nullptr);
  }
  if (failed != 0) throw std::runtime_error("cannot make a stack of " + std::to_string(bytes) + " bytes: " + reason(failed));
  if (task.thrown) std::rethrow_exception(task.thrown);
}

std::string program_path(const std::string& name) {
  std::error_code failed;
  const auto path = std::filesystem::read_symlink("/proc/self/exe", failed);
  return failed ? name : path.string();
}

}  // namespace ilmarinen::cli
