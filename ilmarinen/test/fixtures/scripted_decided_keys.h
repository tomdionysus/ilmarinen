//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Decided keys in memory, for one thread: they decide as a cluster in one
// piece does, until the test says no half is in reach or loses an answer.

#include <boost/asio/post.hpp>
#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/directory/decided_keys.h"

namespace ilmarinen::test {

class ScriptedDecidedKeys final : public directory::DecidedKeys {
 public:
  using Bytes = directory::Bytes;
  enum class Lost { decided, undecided };

  void change(const std::string& key, std::optional<Bytes> expected, std::optional<Bytes> value, std::chrono::milliseconds,
              boost::asio::any_io_executor executor, std::function<void(directory::DecidedChange)> done) override {
    using Outcome = directory::DecidedChange::Outcome;
    directory::DecidedChange out;
    const auto stands = held(key);
    if (!cut_off.empty()) {
      out = {Outcome::refused, {}, cut_off};
    } else if (lose) {
      if (*lose == Lost::decided && stands == expected) hold(key, value);
      lose.reset();
      out = {Outcome::not_known, {}, "the answer was lost"};
      if (on_lost) on_lost();
    } else if (stands != expected) {
      out = {Outcome::declined, stands, "it holds something else"};
    } else {
      hold(key, value);
      out = {Outcome::applied, {}, {}};
    }
    std::function<void()> answer = [executor, out = std::move(out), done = std::move(done)] { boost::asio::post(executor, [out, done] { done(out); }); };
    if (keep_answers) return kept.push_back(std::move(answer));
    answer();
  }
  void read(const std::string& key, std::chrono::milliseconds within, boost::asio::any_io_executor executor,
            std::function<void(directory::DecidedRead)> done) override {
    reads.push_back(within);
    directory::DecidedRead out{cut_off.empty(), cut_off.empty() ? held(key) : std::nullopt, cut_off};
    boost::asio::post(executor, [out = std::move(out), done = std::move(done)]() mutable { done(std::move(out)); });
  }
  void held(const std::string& key, std::chrono::milliseconds, boost::asio::any_io_executor executor,
            std::function<void(directory::DecidedRead)> done) override {
    directory::DecidedRead out{unreadable.empty(), unreadable.empty() ? own(key) : std::nullopt, unreadable};
    boost::asio::post(executor, [out = std::move(out), done = std::move(done)]() mutable { done(std::move(out)); });
  }

  std::optional<Bytes> held(const std::string& key) const {
    const auto at = keys.find(key);
    return at == keys.end() ? std::nullopt : std::optional(at->second);
  }
  void hold(const std::string& key, const std::optional<Bytes>& value) {
    if (value) {
      keys[key] = *value;
    } else {
      keys.erase(key);
    }
  }

  std::map<std::string, Bytes> keys;
  // This node's own copy, where it is behind what is decided.
  std::optional<std::map<std::string, Bytes>> behind;
  // Why no deciding half is in reach; empty while one is.
  std::string cut_off;
  // Why this node cannot read what it holds; empty while it can.
  std::string unreadable;
  // The next change's answer is lost, the change decided or not.
  std::optional<Lost> lose;
  std::function<void()> on_lost;
  // While set, a change is decided and its answer kept in `kept` until called.
  bool keep_answers = false;
  std::vector<std::function<void()>> kept;
  // The time each read was given.
  std::vector<std::chrono::milliseconds> reads;

 private:
  std::optional<Bytes> own(const std::string& key) const {
    const auto& from = behind ? *behind : keys;
    const auto at = from.find(key);
    return at == from.end() ? std::nullopt : std::optional(at->second);
  }
};

}  // namespace ilmarinen::test
