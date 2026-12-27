//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The directory's register port with a recorder in front of it: what each call
// was, when it began and the deadline it was given, on a clock that stands
// still but for `each`, taken by every round of calls as it is answered. Calls
// begun at one time are one round: the first of their answers moves the clock,
// and the rest find it moved. So a test asserts what each step of a call was
// given, whatever the machine does and however often the code looks at the time.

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

namespace ilmarinen::testing {

class RecordedRegisters final : public directory::DirectoryRegisters {
 public:
  struct Step {
    // The call and the kind of key it is of, as "get user/".
    std::string what;
    dannan::contract::TimePoint began;
    std::chrono::milliseconds given;

    dannan::contract::TimePoint ends() const { return began + given; }
  };

  // `to` outlives this, and this every call made through it.
  RecordedRegisters(directory::DirectoryRegisters& to, std::chrono::milliseconds each) : _to(to), _each(each) {}

  // The clock the directory under test is given.
  const dannan::contract::TimeSource& time() const { return _time; }

  // Time taken by a step that is no call of the directory's.
  void pass(std::chrono::milliseconds taken) { _time.advance(taken); }

  std::vector<Step> steps() const {
    dannan::contract::Lock lock(_mutex);
    return _steps;
  }
  // The rounds in order, each as the kinds of call it made.
  std::vector<std::set<std::string>> rounds() const {
    std::vector<std::set<std::string>> out;
    std::optional<dannan::contract::TimePoint> began;
    for (const auto& step : steps()) {
      if (began != step.began) out.emplace_back();
      began = step.began;
      out.back().insert(step.what);
    }
    return out;
  }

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
  // Notes a call as it begins, and gives what hears its answer.
  template <class Answer>
  std::function<void(Answer)> noted(const std::string& call, const std::string& key, std::chrono::milliseconds deadline, std::function<void(Answer)> done) {
    const auto began = _time.now();
    dannan::contract::Lock lock(_mutex);
    _steps.push_back({key.empty() ? call : call + " " + key.substr(0, key.find('/') + 1), began, deadline});
    return [this, began, done = std::move(done)](Answer answer) {
      if (first_of(began)) _time.advance(_each);
      done(std::move(answer));
    };
  }
  // Whether the round that began then has not been answered before.
  bool first_of(dannan::contract::TimePoint began) {
    dannan::contract::Lock lock(_mutex);
    if (_answered && *_answered >= began) return false;
    _answered = began;
    return true;
  }

  directory::DirectoryRegisters& _to;
  const std::chrono::milliseconds _each;
  dannan::test::SteppedTime _time;
  mutable dannan::contract::Mutex _mutex;
  std::vector<Step> _steps DANNAN_GUARDED_BY(_mutex);
  // When the last round answered began.
  std::optional<dannan::contract::TimePoint> _answered DANNAN_GUARDED_BY(_mutex);
};

}  // namespace ilmarinen::testing
