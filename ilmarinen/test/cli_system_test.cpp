//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The real side of `ilm`'s ports (cli/system.h): files replaced whole and for
// their owner alone, streams read and written to their ends, programs run
// without a shell, and one HTTP exchange that follows no redirect
// (TODO/2026-12-14-ilm.md, "Ports").

#include <fcntl.h>
#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/write.hpp>
#include <csignal>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#include "dannan/contract/time_source.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/listen/connector.h"
#include "dannan/storage/file_system.h"
#include "dannan/test/fixtures/temp_dir.h"
#include "ilmarinen/cli/system.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

// An environment that sets nothing.
const testing::FakeEnvironment unset;

namespace fs = std::filesystem;
using boost::asio::ip::tcp;

struct Pipe {
  Pipe() {
    if (::pipe(ends) != 0) throw std::runtime_error("pipe failed");
  }
  ~Pipe() {
    ::close(ends[0]);
    finish();
  }
  Pipe(const Pipe&) = delete;
  Pipe& operator=(const Pipe&) = delete;
  void write(const std::string& text) { ASSERT_EQ(::write(ends[1], text.data(), text.size()), static_cast<ssize_t>(text.size())); }
  void finish() {
    if (ends[1] >= 0) ::close(ends[1]);
    ends[1] = -1;
  }
  int ends[2] = {-1, -1};
};

TEST(CliDiskFiles, AFileNotThereIsNothing) {
  dannan::test::TempDir directory;
  dannan::storage::PosixFileSystem disk;
  DiskFiles files(disk);
  EXPECT_EQ(files.read(directory.path() / "none", 100), std::nullopt);
  EXPECT_EQ(files.read(directory.path() / "none" / "below", 100), std::nullopt);
}

TEST(CliDiskFiles, AFileIsReplacedWholeForItsOwnerAlone) {
  dannan::test::TempDir directory;
  dannan::storage::PosixFileSystem disk;
  DiskFiles files(disk);
  const auto path = directory.path() / "ilm" / "hosts.yml";
  files.replace(path, "first, and longer");
  files.replace(path, "second");
  EXPECT_EQ(files.read(path, 6), "second");
  EXPECT_EQ(fs::status(path).permissions(), fs::perms::owner_read | fs::perms::owner_write);
  EXPECT_EQ(fs::status(path.parent_path()).permissions(), fs::perms::owner_all);
}

TEST(CliDiskFiles, OneLongerThanTheLimitFailsNamingItAndNotItsContents) {
  dannan::test::TempDir directory;
  dannan::storage::PosixFileSystem disk;
  DiskFiles files(disk);
  const auto path = directory.path() / "hosts.yml";
  files.replace(path, "ilm_secret");
  try {
    files.read(path, 9);
    FAIL() << "it was read";
  } catch (const std::runtime_error& e) {
    const std::string text = e.what();
    EXPECT_NE(text.find(path.string()), std::string::npos) << text;
    EXPECT_EQ(text.find("ilm_secret"), std::string::npos) << text;
  }
}

TEST(CliDiskFiles, ALinkedFileIsReplacedWhereItPoints) {
  dannan::test::TempDir directory;
  dannan::storage::PosixFileSystem disk;
  DiskFiles files(disk);
  const auto kept = directory.path() / "dotfiles" / "config.yml";
  const auto link = directory.path() / "config.yml";
  files.replace(kept, "old");
  fs::create_symlink(kept, link);
  files.replace(link, "new");
  EXPECT_TRUE(fs::is_symlink(link));
  EXPECT_EQ(files.read(kept, 100), "new");
}

TEST(CliDiskFiles, ANewFileIsItsOwnersAloneAndHoldsWhatWasKept) {
  dannan::test::TempDir directory;
  dannan::storage::PosixFileSystem disk;
  DiskFiles files(disk);
  const auto path = directory.path() / "token.txt";
  auto made = files.create(path);
  EXPECT_EQ(fs::status(path).permissions(), fs::perms::owner_read | fs::perms::owner_write) << "before anything is in it";
  made->keep("ilm_made\n");
  made.reset();
  EXPECT_EQ(files.read(path, 100), "ilm_made\n");
  EXPECT_EQ(fs::status(path).permissions(), fs::perms::owner_read | fs::perms::owner_write);
  EXPECT_THROW(files.create(directory.path() / "none" / "token.txt"), std::runtime_error);
}

TEST(CliDiskFiles, ANewFileNeverTakesANameThatIsTaken) {
  dannan::test::TempDir directory;
  dannan::storage::PosixFileSystem disk;
  DiskFiles files(disk);
  const auto held = directory.path() / "held", link = directory.path() / "link", dangling = directory.path() / "dangling";
  files.replace(held, "ilm_working\n");
  fs::create_symlink(held, link);
  fs::create_symlink(directory.path() / "nowhere", dangling);
  for (const auto& taken : {held, link, dangling}) EXPECT_THROW(files.create(taken), std::runtime_error) << taken;
  EXPECT_EQ(files.read(held, 100), "ilm_working\n");
  EXPECT_TRUE(fs::is_symlink(link));
  EXPECT_TRUE(fs::is_symlink(dangling));
  EXPECT_FALSE(fs::exists(directory.path() / "nowhere")) << "made through the link";
}

// An interrupted command leaves one behind, which only its user may remove.
TEST(CliDiskFiles, ATakenNameIsSaidToBeEmptyOnlyWhenItIs) {
  dannan::test::TempDir directory;
  dannan::storage::PosixFileSystem disk;
  DiskFiles files(disk);
  const auto empty = directory.path() / "one", held = directory.path() / "two", below = directory.path() / "three";
  files.replace(empty, "");
  files.replace(held, "ilm_working\n");
  fs::create_directory(below);
  const auto refusal = [&](const fs::path& path) -> std::string {
    try {
      files.create(path);
    } catch (const std::runtime_error& e) {
      return e.what();
    }
    return "made";
  };
  EXPECT_NE(refusal(empty).find("it is empty"), std::string::npos) << refusal(empty);
  EXPECT_NE(refusal(empty).find("you may remove it"), std::string::npos) << refusal(empty);
  EXPECT_TRUE(fs::exists(empty));
  for (const auto& path : {held, below}) {
    EXPECT_NE(refusal(path).find("already there"), std::string::npos) << refusal(path);
    EXPECT_EQ(refusal(path).find("empty"), std::string::npos) << refusal(path);
  }
}

TEST(CliDiskFiles, ANewFileNotKeptIsRemoved) {
  dannan::test::TempDir directory;
  dannan::storage::PosixFileSystem disk;
  DiskFiles files(disk);
  files.create(directory.path() / "token.txt").reset();
  EXPECT_FALSE(fs::exists(directory.path() / "token.txt"));
}

TEST(CliStreamTerminal, APipeIsNoTerminalAndHasNoWidth) {
  Pipe in;
  Pipe out;
  StreamTerminal terminal(in.ends[0], out.ends[1], out.ends[1], unset);
  EXPECT_FALSE(terminal.input_is_terminal());
  EXPECT_FALSE(terminal.output_is_terminal());
  EXPECT_EQ(terminal.width(), std::nullopt);
}

// A pipe or a terminal is no file: who reads those is not told by a mode.
TEST(CliStreamTerminal, AFileThatGroupOrOthersCanReadIsExposed) {
  dannan::test::TempDir directory;
  const int file = ::open((directory.path() / "out").c_str(), O_WRONLY | O_CREAT, 0600);
  ASSERT_GE(file, 0);
  const StreamTerminal terminal(-1, file, -1, unset);
  for (const auto& [mode, exposed] : {std::pair<mode_t, bool>{0600, false}, {0640, true}, {0604, true}, {0644, true}, {0622, false}}) {
    ASSERT_EQ(::fchmod(file, mode), 0);
    EXPECT_EQ(terminal.output_is_exposed(), exposed) << std::oct << mode;
  }
  ::close(file);
  Pipe out;
  EXPECT_FALSE(StreamTerminal(-1, out.ends[1], -1, unset).output_is_exposed());
  EXPECT_THROW(StreamTerminal(-1, -1, -1, unset).output_is_exposed(), std::runtime_error) << "what cannot be told is not taken for safe";
}

TEST(CliStreamTerminal, LinesAndThenTheRestAreRead) {
  Pipe in;
  StreamTerminal terminal(in.ends[0], -1, -1, unset);
  in.write("one\r\n\nthree\nfour\nfive");
  in.finish();
  EXPECT_EQ(terminal.read_line(5), "one");
  EXPECT_EQ(terminal.read_line(5), "");
  EXPECT_EQ(terminal.read_line(5), "three");
  EXPECT_EQ(terminal.read_all(100), "four\nfive");
  EXPECT_EQ(terminal.read_line(5), std::nullopt);
  EXPECT_EQ(terminal.read_all(5), "");
}

TEST(CliStreamTerminal, ALastLineNeedsNoEnd) {
  Pipe in;
  StreamTerminal terminal(in.ends[0], -1, -1, unset);
  in.write("last");
  in.finish();
  EXPECT_EQ(terminal.read_line(5), "last");
  EXPECT_EQ(terminal.read_line(5), std::nullopt);
}

TEST(CliStreamTerminal, MoreThanTheLimitFails) {
  Pipe in;
  StreamTerminal terminal(in.ends[0], -1, -1, unset);
  in.write("sixsix\nmore");
  in.finish();
  EXPECT_THROW(terminal.read_line(5), std::runtime_error);
  Pipe other;
  StreamTerminal second(other.ends[0], -1, -1, unset);
  other.write("sixsix");
  other.finish();
  EXPECT_THROW(second.read_all(5), std::runtime_error);
}

TEST(CliStreamTerminal, EachStreamIsWrittenAsItIsGiven) {
  Pipe out;
  Pipe error;
  StreamTerminal terminal(-1, out.ends[1], error.ends[1], unset);
  terminal.out(std::string_view("a\0b", 3));
  terminal.error("why\n");
  // Both ends closed, so a stream nothing was written to ends the read below.
  out.finish();
  error.finish();
  char read[8] = {};
  EXPECT_EQ(::read(out.ends[0], read, sizeof read), 3);
  EXPECT_EQ(std::string(read, 3), std::string("a\0b", 3));
  EXPECT_EQ(::read(error.ends[0], read, sizeof read), 4);
  EXPECT_EQ(std::string(read, 4), "why\n");
}

// gh's rule: CLICOLOR_FORCE colours whatever else is set; NO_COLOR and CLICOLOR=0
// refuse it; otherwise a terminal has colour and anything else none.
TEST(CliStreamTerminal, ColourIsAsTheEnvironmentAndTheOutputSay) {
  testing::FakeEnvironment environment;
  EXPECT_FALSE(colour_wanted(environment, false));
  EXPECT_TRUE(colour_wanted(environment, true));
  environment.set = {{"NO_COLOR", "1"}};
  EXPECT_FALSE(colour_wanted(environment, true));
  environment.set = {{"NO_COLOR", ""}};
  EXPECT_TRUE(colour_wanted(environment, true));
  environment.set = {{"CLICOLOR", "0"}};
  EXPECT_FALSE(colour_wanted(environment, true));
  environment.set = {{"CLICOLOR", "1"}};
  EXPECT_FALSE(colour_wanted(environment, false));
  environment.set = {{"CLICOLOR_FORCE", "1"}, {"NO_COLOR", "1"}};
  EXPECT_TRUE(colour_wanted(environment, false));
  environment.set = {{"CLICOLOR_FORCE", "0"}};
  EXPECT_FALSE(colour_wanted(environment, false));
  Pipe out;
  EXPECT_FALSE(StreamTerminal(-1, out.ends[1], -1, unset).colour());
  environment.set = {{"CLICOLOR_FORCE", "1"}};
  EXPECT_TRUE(StreamTerminal(-1, out.ends[1], -1, environment).colour());
}

// The zone is the system's, as TZ names it: a POSIX rule here, three hours
// east and four in summer, so no zone database is needed.
TEST(CliSystemTimeZone, TheZoneIsTheOneTZNames) {
  const char* was = std::getenv("TZ");
  const std::optional<std::string> kept = was != nullptr ? std::optional<std::string>(was) : std::nullopt;
  ASSERT_EQ(::setenv("TZ", "XST-3XDT,M3.5.0,M10.5.0", 1), 0);
  {
    const SystemTimeZone zone;
    EXPECT_EQ(zone.at(0).east, 10800);
    EXPECT_EQ(zone.at(0).abbreviation, "XST");
    // 1970-07-01T00:00:00Z.
    EXPECT_EQ(zone.at(15638400).east, 14400);
    EXPECT_EQ(zone.at(15638400).abbreviation, "XDT");
    EXPECT_TRUE(zone.knows("XST"));
    EXPECT_TRUE(zone.knows("XDT"));
    EXPECT_FALSE(zone.knows("ABC"));
    // Beyond what the system's calendar holds, the answer is still an answer.
    EXPECT_NO_THROW((void)zone.at(INT64_MAX));
    EXPECT_NO_THROW((void)zone.at(INT64_MIN));
  }
  if (kept) {
    ::setenv("TZ", kept->c_str(), 1);
  } else {
    ::unsetenv("TZ");
  }
  ::tzset();
}

TEST(CliSystemVariables, TheyAreAllThisProcessHas) {
  ASSERT_EQ(::setenv("ILM_TEST_VARIABLE", "a=b", 1), 0);
  ASSERT_EQ(::setenv("ILM_TEST_EMPTY", "", 1), 0);
  const auto held = SystemVariables().all();
  ::unsetenv("ILM_TEST_VARIABLE");
  ::unsetenv("ILM_TEST_EMPTY");
  ASSERT_TRUE(held.contains("ILM_TEST_VARIABLE") && held.contains("ILM_TEST_EMPTY"));
  EXPECT_EQ(held.at("ILM_TEST_VARIABLE"), "a=b");
  EXPECT_EQ(held.at("ILM_TEST_EMPTY"), "");
  EXPECT_FALSE(held.contains(""));
  EXPECT_FALSE(SystemVariables().all().contains("ILM_TEST_VARIABLE"));
}

struct CliProcessPager : ::testing::Test {
  dannan::test::TempDir directory;
  dannan::storage::PosixFileSystem disk;
  DiskFiles files{disk};
  ProcessPager pager;
  // A shell script as the pager; what it puts in $OUT is what `wrote` answers.
  void start(const std::string& script, std::map<std::string, std::string> environment = {}) {
    environment["OUT"] = (directory.path() / "out").string();
    environment["PATH"] = std::getenv("PATH");
    pager.start({"sh", "-c", script}, environment);
  }
  std::string wrote() { return files.read(directory.path() / "out", 100).value_or("nothing"); }
  // More than a pipe holds.
  const std::string much = std::string(size_t{4} << 20, 'x');
};

TEST_F(CliProcessPager, ReadsWhatIsWrittenAndIsWaitedFor) {
  start("cat > \"$OUT\"");
  pager.write("one\n");
  pager.write("two\n");
  pager.finish();
  EXPECT_EQ(wrote(), "one\ntwo\n");
  // Another may follow it.
  start("cat > \"$OUT\"");
  pager.write("three\n");
  pager.finish();
  EXPECT_EQ(wrote(), "three\n");
}

TEST_F(CliProcessPager, HasTheEnvironmentGivenAlone) {
  ::setenv("ILM_TEST_VARIABLE", "ours", 1);
  start("printf '%s|%s' \"$LESS\" \"${ILM_TEST_VARIABLE-none}\" > \"$OUT\"", {{"LESS", "F R=X"}});
  ::unsetenv("ILM_TEST_VARIABLE");
  pager.finish();
  EXPECT_EQ(wrote(), "F R=X|none");
}

TEST_F(CliProcessPager, OneLeftEarlyTakesNoMore) {
  start("exit 7");
  EXPECT_THROW(pager.write(much), PagerClosed);
  pager.finish();
}

TEST_F(CliProcessPager, OneThatIsNotThereCannotStart) {
  try {
    pager.start({"ilm-has-no-such-pager", "-R"}, {});
    ADD_FAILURE() << "it started";
  } catch (const std::runtime_error& error) {
    EXPECT_STREQ(error.what(), "cannot run ilm-has-no-such-pager: No such file or directory");
  }
  EXPECT_THROW(pager.start({}, {}), std::invalid_argument);
}

// The script interrupts this program once while it writes, with the pipe full,
// and once while it waits for the end.
TEST_F(CliProcessPager, AnInterruptWhileItIsWaitedForIsNotOurs) {
  const auto handlers = [] {
    std::vector<void (*)(int)> out;
    for (const int number : {SIGINT, SIGQUIT, SIGPIPE}) {
      struct sigaction now{};
      EXPECT_EQ(::sigaction(number, nullptr, &now), 0);
      out.push_back(now.sa_handler);
    }
    return out;
  };
  const auto before = handlers();
  start("head -c 1 > /dev/null; kill -INT $PPID; cat > /dev/null; kill -INT $PPID; echo done > \"$OUT\"");
  pager.write(much);
  pager.finish();
  EXPECT_EQ(wrote(), "done\n");
  EXPECT_EQ(handlers(), before);
}

// More than any main thread is given by default, every page of it written
// and read back.
TEST(CliThreadStack, TheBodyHasTheStackItAskedFor) {
  constexpr size_t page = 4096;
  constexpr size_t asked = size_t{64} << 20;
  size_t reached = 0;
  const std::function<void(size_t)> down = [&](size_t left) {
    volatile char here[page];
    here[0] = 1;
    here[page - 1] = 1;
    if (left > page) down(left - page);
    // Still what was written, once the pages below have been.
    if (here[0] == 1 && here[page - 1] == 1) reached += page;
  };
  ThreadStack().run(asked, [&] { down(asked / 2); });
  EXPECT_EQ(reached, asked / 2);
}

TEST(CliThreadStack, WhatTheBodyThrowsIsHandedOn) {
  try {
    ThreadStack().run(size_t{1} << 20, [] { throw std::out_of_range("this one"); });
    ADD_FAILURE() << "nothing was thrown";
  } catch (const std::out_of_range& error) {
    EXPECT_STREQ(error.what(), "this one");
  }
}

TEST(CliThreadStack, AStackThatCannotBeHadIsRefusedAndTheBodyNotRun) {
  bool ran = false;
  EXPECT_THROW(ThreadStack().run(SIZE_MAX / 2, [&] { ran = true; }), std::runtime_error);
  EXPECT_FALSE(ran);
}

TEST(CliStreamTerminal, OutputThatCannotBeWrittenFails) {
  StreamTerminal terminal(-1, -1, -1, unset);
  EXPECT_THROW(terminal.out("lost"), std::runtime_error);
  EXPECT_NO_THROW(terminal.error("lost"));
}

TEST(CliProcessRunner, OutputIsTakenAndNoShellReadsTheArguments) {
  ProcessRunner runner;
  const auto ended = runner.capture({"printf", "%s|", "$HOME", "a b", "*"}, 100);
  EXPECT_EQ(ended.status, 0);
  EXPECT_EQ(ended.out, "$HOME|a b|*|");
}

TEST(CliProcessRunner, TheStatusIsTheProgramsOwn) {
  ProcessRunner runner;
  EXPECT_EQ(runner.run({"true"}), 0);
  EXPECT_EQ(runner.run({"sh", "-c", "exit 7"}), 7);
  EXPECT_EQ(runner.run({"sh", "-c", "kill -TERM $$"}), 128 + SIGTERM);
}

TEST(CliProcessRunner, OneThatIsNotThereIsNamed) {
  ProcessRunner runner;
  try {
    runner.run({"ilm-no-such-program"});
    FAIL() << "it ran";
  } catch (const std::runtime_error& e) {
    EXPECT_NE(std::string(e.what()).find("ilm-no-such-program"), std::string::npos) << e.what();
  }
}

// `yes` never ends by itself: to come back at all, it must have been stopped.
TEST(CliProcessRunner, OneThatSaysTooMuchIsStopped) {
  ProcessRunner runner;
  EXPECT_THROW(runner.capture({"yes"}, 1000), std::runtime_error);
}

// Answers one request on this machine with `answer`, keeping what was asked.
class OneAnswer {
 public:
  explicit OneAnswer(std::string answer) : _acceptor(_context, {boost::asio::ip::address_v4::loopback(), 0}) {
    _thread = std::thread([this, answer = std::move(answer)] {
      boost::system::error_code failed;
      tcp::socket socket(_context);
      _acceptor.accept(socket, failed);
      if (failed) return;
      boost::asio::read_until(socket, boost::asio::dynamic_buffer(asked), "\r\n\r\n", failed);
      boost::asio::write(socket, boost::asio::buffer(answer), failed);
    });
  }
  ~OneAnswer() { join(); }
  OneAnswer(const OneAnswer&) = delete;
  OneAnswer& operator=(const OneAnswer&) = delete;
  std::string url() { return "http://127.0.0.1:" + std::to_string(_acceptor.local_endpoint().port()) + "/x"; }
  void join() {
    if (!_thread.joinable()) return;
    // Lets go of one never asked; an answer already given is not touched.
    boost::system::error_code ignored;
    tcp::socket knock(_context);
    knock.connect(_acceptor.local_endpoint(), ignored);
    knock.close(ignored);
    _thread.join();
  }

  std::string asked;

 private:
  boost::asio::io_context _context;
  tcp::acceptor _acceptor;
  std::thread _thread;
};

class CliHttpRequester : public ::testing::Test {
 protected:
  const dannan::contract::SteadyTimeSource time;
  dannan::crypto::openssl::SystemEntropy entropy;
  dannan::storage::PosixFileSystem disk;
  boost::asio::io_context context;
  std::optional<dannan::dns::Resolver> resolver;
  size_t roots_asked = 0;
  HttpRequester requester{context,
                          [this]() -> dannan::dns::Resolver& {
                            if (!resolver) {
                              // Never asked: the tests' hosts are addresses.
                              dannan::dns::ResolverOptions options;
                              options.servers = {{boost::asio::ip::address_v4::loopback(), 9}};
                              options.time = &time;
                              options.entropy = &entropy;
                              options.files = &disk;
                              resolver.emplace(context.get_executor(), options);
                            }
                            return *resolver;
                          },
                          [this]() -> std::shared_ptr<const dannan::listen::ClientTrust> {
                            ++roots_asked;
                            throw std::runtime_error("no roots");
                          },
                          {},
                          time};
};

TEST_F(CliHttpRequester, AnExchangeIsMadeAndTheNextOneAfterIt) {
  for (const std::string body : {"one", "two"}) {
    OneAnswer forge("HTTP/1.1 200 OK\r\nContent-Length: 3\r\nConnection: close\r\n\r\n" + body);
    const auto answer = requester.send({dannan::http::Verb::get, forge.url(), {}, ""}, {std::chrono::seconds(30), 100});
    ASSERT_TRUE(answer.ok()) << answer.message;
    EXPECT_EQ(answer.value.status, 200u);
    EXPECT_EQ(answer.value.body, body);
    forge.join();
    EXPECT_TRUE(forge.asked.starts_with("GET /x HTTP/1.1\r\n")) << forge.asked;
  }
}

TEST_F(CliHttpRequester, ARedirectIsTheAnswer) {
  OneAnswer forge("HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:9/\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
  const auto answer = requester.send({dannan::http::Verb::get, forge.url(), {}, ""}, {std::chrono::seconds(30), 100});
  ASSERT_TRUE(answer.ok()) << answer.message;
  EXPECT_EQ(answer.value.status, 302u);
}

TEST_F(CliHttpRequester, AnAnswerPastTheLimitFails) {
  OneAnswer forge("HTTP/1.1 200 OK\r\nContent-Length: 11\r\nConnection: close\r\n\r\n01234567890");
  const auto answer = requester.send({dannan::http::Verb::get, forge.url(), {}, ""}, {std::chrono::seconds(30), 10});
  EXPECT_FALSE(answer.ok());
  EXPECT_EQ(answer.fault, dannan::contract::Fault::invalid);
}

// A machine with no bundle of roots still runs every command that needs none.
TEST_F(CliHttpRequester, TheRootsAreAskedForByTlsAlone) {
  OneAnswer forge("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
  EXPECT_TRUE(requester.send({dannan::http::Verb::get, forge.url(), {}, ""}, {std::chrono::seconds(30), 100}).ok());
  EXPECT_EQ(roots_asked, 0u);
  EXPECT_THROW(requester.send({dannan::http::Verb::get, "https://127.0.0.1:9/", {}, ""}, {std::chrono::seconds(30), 100}), std::runtime_error);
  EXPECT_EQ(roots_asked, 1u);
}

TEST(CliHttpRequesterAlone, NothingIsResolvedBeforeTheFirstRequest) {
  const dannan::contract::SteadyTimeSource time;
  boost::asio::io_context context;
  bool asked = false;
  HttpRequester requester(
      context,
      [&]() -> dannan::dns::Resolver& {
        asked = true;
        throw std::runtime_error("no servers");
      },
      [] { return nullptr; }, {}, time);
  EXPECT_FALSE(asked);
  EXPECT_THROW(requester.send({dannan::http::Verb::get, "https://forge.example/", {}, ""}, {std::chrono::seconds(1), 10}), std::runtime_error);
  EXPECT_TRUE(asked);
}

}  // namespace
}  // namespace ilmarinen::cli
