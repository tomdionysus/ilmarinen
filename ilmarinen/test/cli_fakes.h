//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/config/config.h"
#include "dannan/contract/time_source.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/cli/ports.h"

// The command line's ports, held in memory, for its tests.
namespace ilmarinen::cli::testing {

// 2026-12-16T12:00:00Z.
struct FakeWall final : dannan::contract::WallClock {
  uint64_t unix_ms() const noexcept override { return 1797422400000; }
};

// A zone whose rules are fixed: each starts at its instant and lasts until the
// next; before the first, the first. By default the zone gojq's own tests run
// in (TZ=Etc/GMT+7): seven hours west, named "-07".
struct FakeZone final : TimeZone {
  struct Rule {
    int64_t from = 0;
    Zone zone;
  };
  std::vector<Rule> rules{{0, {-25200, "-07"}}};
  Zone at(int64_t unix_seconds) const override {
    const Rule* found = &rules.front();
    for (const auto& rule : rules) {
      if (rule.from <= unix_seconds) found = &rule;
    }
    return found->zone;
  }
  bool knows(std::string_view abbreviation) const override {
    for (const auto& rule : rules) {
      if (rule.zone.abbreviation == abbreviation) return true;
    }
    return false;
  }
};

struct FakeVariables final : Variables {
  std::map<std::string, std::string> set;
  std::map<std::string, std::string> all() const override { return set; }
};

// The caller's own stack; `asked` keeps what each run wanted.
struct FakeStack final : DeepStack {
  std::vector<size_t> asked;
  void run(size_t bytes, const std::function<void()>& body) override {
    asked.push_back(bytes);
    body();
  }
};

// Little enough for the caller's own stack.
inline JqLimits few_jq_limits() { return {size_t{64} << 10, 100, 100, 100}; }

struct FakeEnvironment : dannan::config::Environment {
  std::map<std::string, std::string> set;
  std::optional<std::string> get(const std::string& name) const override {
    const auto found = set.find(name);
    return found == set.end() ? std::nullopt : std::optional(found->second);
  }
};

struct FakeFiles : Files {
  std::map<std::string, std::string> held;
  size_t written = 0;
  std::optional<std::string> read(const std::filesystem::path& path, size_t limit) override {
    const auto found = held.find(path.string());
    if (found == held.end()) return std::nullopt;
    if (found->second.size() > limit) throw std::runtime_error(path.string() + " is too long");
    return found->second;
  }
  void replace(const std::filesystem::path& path, std::string_view contents) override {
    ++written;
    held[path.string()] = std::string(contents);
  }
  // When set, a file made cannot be written.
  bool full = false;
  std::unique_ptr<NewFile> create(const std::filesystem::path& path) override {
    if (!held.emplace(path.string(), "").second) throw std::runtime_error(path.string() + " is already there");
    return std::make_unique<Made>(*this, path.string());
  }

 private:
  struct Made : NewFile {
    Made(FakeFiles& files, std::string path) : _files(files), _path(std::move(path)) {}
    ~Made() override {
      if (!_kept) _files.held.erase(_path);
    }
    void keep(std::string_view contents) override {
      if (_files.full) throw std::runtime_error("write " + _path + ": no space");
      _files.held[_path] = std::string(contents);
      _kept = true;
    }

   private:
    FakeFiles& _files;
    std::string _path;
    bool _kept = false;
  };
};

struct FakeTerminal : Terminal {
  bool in_terminal = false;
  bool out_terminal = false;
  bool out_exposed = false;
  bool colours = false;
  std::optional<size_t> columns;
  std::string input;
  std::string printed;
  std::string complained;
  bool input_is_terminal() const override { return in_terminal; }
  bool output_is_terminal() const override { return out_terminal; }
  bool output_is_exposed() const override { return out_exposed; }
  bool colour() const override { return colours; }
  std::optional<size_t> width() const override { return columns; }
  void out(std::string_view text) override { printed += text; }
  void error(std::string_view text) override { complained += text; }
  std::string read_all(size_t limit) override {
    if (input.size() > limit) throw std::runtime_error("standard input is too long");
    return std::exchange(input, {});
  }
  std::optional<std::string> read_line(size_t limit) override {
    if (input.empty()) return std::nullopt;
    const auto end = input.find('\n');
    std::string line = input.substr(0, end);
    if (line.size() > limit) throw std::runtime_error("the line is too long");
    input.erase(0, end == std::string::npos ? input.size() : end + 1);
    return line;
  }
};

// Keeps each wait, and moves `time` on by it.
struct FakePause final : Pause {
  explicit FakePause(dannan::test::SteppedTime& stepped) : time(stepped) {}
  dannan::test::SteppedTime& time;
  std::vector<std::chrono::milliseconds> waited;
  void wait(std::chrono::milliseconds length) override {
    waited.push_back(length);
    time.advance(length);
  }
};

// Answers each request from `answer`, and keeps what was asked.
struct FakeRequester : Requester {
  std::function<dannan::contract::Outcome<dannan::http::ClientResponse>(const dannan::http::ClientRequest&)> answer;
  std::vector<dannan::http::ClientRequest> asked;
  std::vector<Allowance> allowed;
  dannan::contract::Outcome<dannan::http::ClientResponse> send(dannan::http::ClientRequest request, const Allowance& allowance) override {
    asked.push_back(request);
    allowed.push_back(allowance);
    return answer(request);
  }
};

// Keeps what it was started with and what it read.
struct FakePager : Pager {
  std::vector<std::vector<std::string>> started;
  std::map<std::string, std::string> environment;
  std::string shown;
  size_t finished = 0;
  // When set, why it cannot start.
  std::optional<std::string> broken;
  // Its user leaves once this much has been shown.
  size_t enough = std::string::npos;
  void start(const std::vector<std::string>& words, const std::map<std::string, std::string>& given) override {
    if (broken) throw std::runtime_error(*broken);
    started.push_back(words);
    environment = given;
  }
  void write(std::string_view text) override {
    if (shown.size() >= enough) throw PagerClosed();
    shown += text;
  }
  void finish() override { ++finished; }
};

struct FakeRunner : Runner {
  std::vector<std::vector<std::string>> ran;
  std::deque<Ended> answers;
  int run(const std::vector<std::string>& words) override {
    ran.push_back(words);
    return next().status;
  }
  Ended capture(const std::vector<std::string>& words, size_t) override {
    ran.push_back(words);
    return next();
  }

 private:
  Ended next() {
    if (answers.empty()) return {};
    auto out = answers.front();
    answers.pop_front();
    return out;
  }
};

}  // namespace ilmarinen::cli::testing
