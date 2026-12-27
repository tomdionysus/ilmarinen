//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The lease that keeps two nodes from doing one piece of background work at
// once, as a port. It saves double work and guards nothing: a holder may lose
// it without knowing, so what is done under it must be safe done twice.
//
// Contract. take() and give_up() answer on the caller's executor exactly once,
// never inline, within `within`; standing() waits on nothing. Thread-safe.
// What take() is asked of outlives every lease it gave.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "dagda/context.h"

namespace ilmarinen::repo {

struct LeaseStanding {
  bool holds = false;
  // Why it does not.
  std::string why;
};

struct LeaseGivenUp {
  bool given_up = false;
  // Why not: it then ends by itself.
  std::string why;
};

// A lease this node was given. Dropped without give_up(), it ends by itself.
class HeldLease {
 public:
  virtual ~HeldLease() = default;
  // Whether it is still this node's, as far as this node knows now.
  virtual LeaseStanding standing() const = 0;
  // Lets it go, so that another node may take it at once.
  virtual void give_up(std::chrono::milliseconds within, boost::asio::any_io_executor executor, std::function<void(LeaseGivenUp)> done) = 0;
};

struct LeaseTaken {
  enum class Outcome : uint8_t {
    // This node's: `lease` is set.
    held,
    // Another node holds it, and does the work.
    held_elsewhere,
    // Decided on a record that was behind, and no longer is: asking again now
    // decides it.
    ask_again,
    // Nobody is known to hold it, and this node may not: nothing was given to
    // anyone to do.
    unavailable,
  };
  Outcome outcome = Outcome::unavailable;
  std::shared_ptr<HeldLease> lease;
  // Every outcome but `held`.
  std::string why;
};

class WorkLeases {
 public:
  virtual ~WorkLeases() = default;
  virtual void take(const std::string& name, std::chrono::milliseconds within, boost::asio::any_io_executor executor, std::function<void(LeaseTaken)> done) = 0;
};

// Over Dagda's leases, in one scope. They have no term: a holder absent past
// the absence window loses it. `context` outlives it.
class DagdaWorkLeases final : public WorkLeases {
 public:
  DagdaWorkLeases(dagda::Context& context, std::string scope) : _context(context), _scope(std::move(scope)) {}
  void take(const std::string& name, std::chrono::milliseconds within, boost::asio::any_io_executor executor, std::function<void(LeaseTaken)> done) override;

 private:
  dagda::Context& _context;
  const std::string _scope;
};

}  // namespace ilmarinen::repo
