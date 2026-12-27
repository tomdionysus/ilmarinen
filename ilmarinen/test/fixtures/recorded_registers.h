//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The store's ports with a recorder in front of them: what each call was, when
// it began and the deadline it was given, on a clock that stands still but for
// `each`, taken by every round of calls as it is answered. Calls begun at one
// time are one round: the first of their answers moves the clock, and the rest
// find it moved. So a test asserts what each step of a call was given, whatever
// the machine does and however often the code looks at the time.
//
// A request's steps are the directory's and its shard's by turns, so both ports
// note theirs in one recorder: RecordedRegisters is the directory's port and the
// recorder itself, and RecordedShards the shards', noting in the one it is given.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/directory/registers.h"
#include "ilmarinen/repo/shard_spaces.h"

namespace ilmarinen::testing {

class StepRecorder {
 public:
  struct Step {
    // The call and the kind of key it is of, as "get user/".
    std::string what;
    dannan::contract::TimePoint began;
    std::chrono::milliseconds given;

    dannan::contract::TimePoint ends() const { return began + given; }
  };

  // Outlives every call noted in it.
  explicit StepRecorder(std::chrono::milliseconds each) : _each(each) {}
  StepRecorder(const StepRecorder&) = delete;
  StepRecorder& operator=(const StepRecorder&) = delete;

  // The clock what is under test is given.
  const dannan::contract::TimeSource& time() const { return _time; }

  // Time taken by a step that is no call of a recorded port's.
  void pass(std::chrono::milliseconds taken) { _time.advance(taken); }

  std::vector<Step> steps() const {
    dannan::contract::Lock lock(_mutex);
    return _steps;
  }
  // The rounds in order, each as the kinds of call it made.
  std::vector<std::set<std::string>> rounds() const { return rounds_of(steps()); }
  static std::vector<std::set<std::string>> rounds_of(const std::vector<Step>& steps) {
    std::vector<std::set<std::string>> out;
    std::optional<dannan::contract::TimePoint> began;
    for (const auto& step : steps) {
      if (began != step.began) out.emplace_back();
      began = step.began;
      out.back().insert(step.what);
    }
    return out;
  }

  // Notes a call as it begins, and gives what hears its answer.
  template <class Answer>
  std::function<void(Answer)> noted(const std::string& call, const std::string& key, std::chrono::milliseconds deadline, std::function<void(Answer)> done) {
    const auto began = _time.now();
    dannan::contract::Lock lock(_mutex);
    _steps.push_back({key.empty() ? call : call + " " + key.substr(0, key.find('/') == std::string::npos ? key.size() : key.find('/') + 1), began, deadline});
    return [this, began, done = std::move(done)](Answer answer) {
      if (first_of(began)) _time.advance(_each);
      done(std::move(answer));
    };
  }

 private:
  // Whether the round that began then has not been answered before.
  bool first_of(dannan::contract::TimePoint began) {
    dannan::contract::Lock lock(_mutex);
    if (_answered && *_answered >= began) return false;
    _answered = began;
    return true;
  }

  const std::chrono::milliseconds _each;
  dannan::test::SteppedTime _time;
  mutable dannan::contract::Mutex _mutex;
  std::vector<Step> _steps DANNAN_GUARDED_BY(_mutex);
  // When the last round answered began.
  std::optional<dannan::contract::TimePoint> _answered DANNAN_GUARDED_BY(_mutex);
};

class RecordedRegisters final : public StepRecorder, public directory::DirectoryRegisters {
 public:
  // `to` outlives this, and this every call made through it.
  RecordedRegisters(directory::DirectoryRegisters& to, std::chrono::milliseconds each) : StepRecorder(each), _to(to) {}

  void open(std::string name, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Opened done) override {
    _to.open(std::move(name), deadline, std::move(executor), noted<dagda::SpaceOpened>("open", "", deadline, std::move(done)));
  }
  void commit(const dagda::heads::SpaceId& space, std::vector<dagda::heads::RegisterOp> ops, std::chrono::milliseconds deadline,
              boost::asio::any_io_executor executor, Committed done) override {
    _to.commit(space, std::move(ops), deadline, std::move(executor), noted<dagda::RegisterEvidence>("commit", "", deadline, std::move(done)));
  }
  void get(const dagda::heads::SpaceId& space, std::string key, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read done) override {
    auto told = noted<dagda::RegisterRead>("get", key, deadline, std::move(done));
    _to.get(space, std::move(key), deadline, std::move(executor), std::move(told));
  }
  void get_at(const dagda::heads::SpaceId& space, dagda::heads::HeadIdentity at, std::string key, std::chrono::milliseconds deadline,
              boost::asio::any_io_executor executor, Read done) override {
    auto told = noted<dagda::RegisterRead>("get", key, deadline, std::move(done));
    _to.get_at(space, at, std::move(key), deadline, std::move(executor), std::move(told));
  }
  void list(const dagda::heads::SpaceId& space, std::string prefix, std::optional<std::string> from, size_t most, std::chrono::milliseconds deadline,
            boost::asio::any_io_executor executor, Listed done) override {
    auto told = noted<dagda::RegisterList>("list", prefix, deadline, std::move(done));
    _to.list(space, std::move(prefix), std::move(from), most, deadline, std::move(executor), std::move(told));
  }

 private:
  directory::DirectoryRegisters& _to;
};

// The shards' calls, noted as "shard commit" and by the kind of key, as
// "lookup meta" and "list ref/".
class RecordedShards final : public repo::ShardSpaces {
 public:
  // Both outlive this, and this every call made through it.
  RecordedShards(repo::ShardSpaces& to, StepRecorder& steps) : _to(to), _steps(steps) {}

  void open(dagda::heads::SpaceSpec spec, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Opened done) override {
    _to.open(std::move(spec), deadline, std::move(executor), _steps.noted<dagda::SpaceOpened>("shard open", "", deadline, std::move(done)));
  }
  void caught_up(const dagda::heads::SpaceId& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, CaughtUp done) override {
    _to.caught_up(space, deadline, std::move(executor), _steps.noted<dagda::CaughtUp>("caught up", "", deadline, std::move(done)));
  }
  void converge(const dagda::heads::SpaceId& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Converged done) override {
    _to.converge(space, deadline, std::move(executor), _steps.noted<dagda::HeadReadEvidence>("converge", "", deadline, std::move(done)));
  }
  void commit(const dagda::heads::SpaceId& space, dagda::heads::MutationFactory mutation, std::chrono::milliseconds deadline,
              boost::asio::any_io_executor executor, Committed done) override {
    _to.commit(space, std::move(mutation), deadline, std::move(executor), _steps.noted<dagda::MutationEvidence>("shard commit", "", deadline, std::move(done)));
  }
  void lookup(const dagda::heads::Tree<repo::Entry>& tree, const dagda::heads::SpaceId& space, std::optional<dagda::heads::HeadIdentity> at, std::string key,
              std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Looked done) override {
    auto told = _steps.noted<dagda::HeadLookup<repo::Entry>>("lookup", kind_of(key), deadline, std::move(done));
    _to.lookup(tree, space, at, std::move(key), deadline, std::move(executor), std::move(told));
  }
  void list(const dagda::heads::Tree<repo::Entry>& tree, const dagda::heads::SpaceId& space, std::optional<dagda::heads::HeadIdentity> at, std::string prefix,
            std::optional<std::string> from, size_t most, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Listed done) override {
    auto told = _steps.noted<dagda::HeadListing<repo::Entry>>("list", kind_of(prefix), deadline, std::move(done));
    _to.list(tree, space, at, std::move(prefix), std::move(from), most, deadline, std::move(executor), std::move(told));
  }

 private:
  // A shard's key without the repository's own prefix.
  static std::string kind_of(const std::string& key) { return key.substr(key.find('/') + 1); }

  repo::ShardSpaces& _to;
  StepRecorder& _steps;
};

}  // namespace ilmarinen::testing
