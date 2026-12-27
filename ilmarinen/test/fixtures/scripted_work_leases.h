//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Work leases a test scripts: each take() is answered with the next answer
// put in, the last one again once they run out, and every lease given is one
// the test can end. Used from the test's own io context; not thread-safe.

#include <boost/asio/post.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/repo/work_leases.h"

namespace ilmarinen::testing {

class ScriptedWorkLeases final : public repo::WorkLeases {
 public:
  using Outcome = repo::LeaseTaken::Outcome;

  struct Answer {
    Outcome outcome = Outcome::held;
    std::string why = {};
    // The lease given stands for this many questions, then is lost.
    size_t stands_for = SIZE_MAX;
  };

  void answer(std::vector<Answer> answers) { _answers.assign(answers.begin(), answers.end()); }

  void take(const std::string& name, std::chrono::milliseconds, boost::asio::any_io_executor executor, std::function<void(repo::LeaseTaken)> done) override {
    asked.push_back(name);
    const auto next = _answers.empty() ? Answer{} : _answers.front();
    if (_answers.size() > 1) _answers.pop_front();
    repo::LeaseTaken taken{next.outcome, nullptr, next.why};
    if (next.outcome == Outcome::held) taken.lease = std::make_shared<Held>(given_up, next.stands_for);
    boost::asio::post(executor, [done = std::move(done), taken = std::move(taken)]() mutable { done(std::move(taken)); });
  }

  // The names asked for, in order.
  std::vector<std::string> asked;
  // Leases let go by their holder.
  const std::shared_ptr<size_t> given_up = std::make_shared<size_t>(0);

 private:
  class Held final : public repo::HeldLease {
   public:
    Held(std::shared_ptr<size_t> given_up, size_t stands_for) : _given_up(std::move(given_up)), _left(stands_for) {}
    repo::LeaseStanding standing() const override {
      if (_left == 0) return {false, "its term ended"};
      if (_left != SIZE_MAX) --_left;
      return {true, {}};
    }
    void give_up(std::chrono::milliseconds, boost::asio::any_io_executor executor, std::function<void(repo::LeaseGivenUp)> done) override {
      ++*_given_up;
      boost::asio::post(executor, [done = std::move(done)] { done({true, {}}); });
    }

   private:
    const std::shared_ptr<size_t> _given_up;
    mutable size_t _left;
  };

  std::deque<Answer> _answers;
};

}  // namespace ilmarinen::testing
