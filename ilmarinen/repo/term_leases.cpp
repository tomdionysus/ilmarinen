//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/term_leases.h"

#include <stdexcept>
#include <utility>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_wait.h"

namespace ilmarinen::repo {
namespace {

using dannan::contract::TimePoint;

class KeptLease final : public HeldLease, public std::enable_shared_from_this<KeptLease> {
 public:
  KeptLease(std::shared_ptr<TermLease> lease, const dannan::contract::TimeSource& time, std::chrono::milliseconds term, boost::asio::any_io_executor keeping,
            TimePoint asked)
      : _lease(std::move(lease)), _time(time), _term(term), _keeping(std::move(keeping)), _until(asked + term) {}
  ~KeptLease() override {
    if (_wait) _wait->cancel();
  }

  void keep() {
    dannan::contract::Lock lock(_mutex);
    renew_at(_until - _term / 2);
  }

  LeaseStanding standing() const override {
    if (auto why = _lease->lost(); !why.empty()) return {false, std::move(why)};
    dannan::contract::Lock lock(_mutex);
    if (!_ended.empty()) return {false, _ended};
    if (_time.now() >= _until) return {false, "its term ended"};
    return {true, {}};
  }

  void give_up(std::chrono::milliseconds within, boost::asio::any_io_executor executor, std::function<void(LeaseGivenUp)> done) override {
    {
      dannan::contract::Lock lock(_mutex);
      _ended = "it was given up";
      if (_wait) _wait->cancel();
    }
    _lease->give_up(within, std::move(executor), std::move(done));
  }

 private:
  void renew_at(TimePoint at) DANNAN_REQUIRES(_mutex) {
    _wait = dannan::contract::TimeWait::start(_keeping, _time, at, [weak = weak_from_this()] {
      if (auto self = weak.lock()) self->renew();
    });
  }

  void renew() {
    if (!standing().holds) return;
    const auto asked = _time.now();
    std::chrono::milliseconds left{0};
    {
      dannan::contract::Lock lock(_mutex);
      left = std::chrono::ceil<std::chrono::milliseconds>(_until - asked);
    }
    if (left.count() <= 0) return;
    _lease->renew(left, _keeping, [weak = weak_from_this(), asked](TermAnswer got) {
      if (auto self = weak.lock()) self->renewed(asked, got);
    });
  }

  void renewed(TimePoint asked, const TermAnswer& got) {
    dannan::contract::Lock lock(_mutex);
    if (!_ended.empty()) return;
    const auto now = _time.now();
    if (now >= _until) {
      _ended = "its term ended";
      return;
    }
    switch (got.outcome) {
      case TermAnswer::Outcome::granted:
        _until = asked + _term;
        return renew_at(_until - _term / 2);
      case TermAnswer::Outcome::held_elsewhere:
        _ended = "another node holds it: " + got.why;
        return;
      case TermAnswer::Outcome::unavailable:
        if (_until - now > _term / 8) renew_at(now + (_until - now) / 2);
        return;
    }
  }

  const std::shared_ptr<TermLease> _lease;
  const dannan::contract::TimeSource& _time;
  const std::chrono::milliseconds _term;
  const boost::asio::any_io_executor _keeping;
  mutable dannan::contract::Mutex _mutex;
  TimePoint _until DANNAN_GUARDED_BY(_mutex);
  // Why it stands no more, once it does not.
  std::string _ended DANNAN_GUARDED_BY(_mutex);
  std::shared_ptr<dannan::contract::TimeWait> _wait DANNAN_GUARDED_BY(_mutex);
};

}  // namespace

TermWorkLeases::TermWorkLeases(std::shared_ptr<TermLeases> leases, const dannan::contract::TimeSource& time, std::chrono::milliseconds term,
                               boost::asio::any_io_executor keeping)
    : _leases(std::move(leases)), _time(time), _term(term), _keeping(std::move(keeping)) {
  if (!_leases) throw std::invalid_argument("work leases: nothing to ask for them");
  if (_term.count() <= 0) throw std::invalid_argument("work leases: a term that is not positive");
}

void TermWorkLeases::take(const std::string& name, std::chrono::milliseconds within, boost::asio::any_io_executor executor,
                          std::function<void(LeaseTaken)> done) {
  const auto asked = _time.now();
  _leases->ask(name, _term, within, std::move(executor), [&time = _time, term = _term, keeping = _keeping, asked, done = std::move(done)](TermAnswer got) {
    using Outcome = LeaseTaken::Outcome;
    if (got.outcome == TermAnswer::Outcome::held_elsewhere) return done({Outcome::held_elsewhere, nullptr, got.why});
    if (got.outcome == TermAnswer::Outcome::unavailable) return done({Outcome::unavailable, nullptr, got.why});
    if (!got.lease) return done({Outcome::unavailable, nullptr, "it was granted with no lease"});
    if (time.now() >= asked + term) return done({Outcome::unavailable, nullptr, "its term ended before its answer came"});
    auto kept = std::make_shared<KeptLease>(std::move(got.lease), time, term, keeping, asked);
    kept->keep();
    done({Outcome::held, std::move(kept), {}});
  });
}

}  // namespace ilmarinen::repo
