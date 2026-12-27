//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/work_leases.h"

#include <utility>

namespace ilmarinen::repo {

namespace {

using dagda::lease::Acquisition;

class DagdaHeldLease final : public HeldLease {
 public:
  DagdaHeldLease(dagda::Context& context, std::string scope, std::string name, dagda::lease::Lease lease)
      : _context(context), _scope(std::move(scope)), _name(std::move(name)), _lease(std::move(lease)) {}

  LeaseStanding standing() const override {
    const auto standing = _context.leases().standing(_scope, _name, _lease);
    return {standing.holds, standing.why};
  }

  void give_up(std::chrono::milliseconds within, boost::asio::any_io_executor executor, std::function<void(LeaseGivenUp)> done) override {
    _context.leases().release(_scope, _name, _lease, within, std::move(executor),
                              [done = std::move(done)](dagda::lease::Release released) { done({released.released, released.why}); });
  }

 private:
  dagda::Context& _context;
  const std::string _scope;
  const std::string _name;
  const dagda::lease::Lease _lease;
};

}  // namespace

void DagdaWorkLeases::take(const std::string& name, std::chrono::milliseconds within, boost::asio::any_io_executor executor,
                           std::function<void(LeaseTaken)> done) {
  _context.leases().acquire(_scope, name, within, std::move(executor), [&context = _context, scope = _scope, name, done = std::move(done)](Acquisition got) {
    using Outcome = LeaseTaken::Outcome;
    const auto why = std::string(dagda::lease::outcome_name(got.outcome)) + ": " + got.why;
    switch (got.outcome) {
      case Acquisition::Outcome::held:
      case Acquisition::Outcome::taken:
        if (!got.lease) return done({Outcome::unavailable, nullptr, "it was taken with no record"});
        return done({Outcome::held, std::make_shared<DagdaHeldLease>(context, scope, name, *got.lease), {}});
      case Acquisition::Outcome::held_elsewhere:
        return done({Outcome::held_elsewhere, nullptr, got.why});
      // Decided on this node's copy, which had not heard the record that
      // stands. That record is now its copy.
      case Acquisition::Outcome::lost:
        return done({got.lease ? Outcome::ask_again : Outcome::unavailable, nullptr, why});
      // Takeable, but this node's rank has not come (rank 0 never waits).
      case Acquisition::Outcome::waiting:
      case Acquisition::Outcome::failed:
        break;
    }
    done({Outcome::unavailable, nullptr, why});
  });
}

}  // namespace ilmarinen::repo
