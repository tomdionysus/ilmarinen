//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Work leases over leases that have a term, as a register's lease has
// (cluster design, 4.4): asked for once, then renewed for as long as the
// holder keeps it, since a run may outlast any term.
//
// The term is counted on this node's injected clock from the moment the lease,
// or its renewal, was asked for, never from the answer's arrival. It is
// renewed at half its term; a renewal that could not be had is asked for again
// at half of what is left, and no more once an eighth of the term is left. A
// lease that has ended here never stands again, whatever a late answer says.
//
// Thread-safe. The clock, the port and the executor outlive every lease given.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "dannan/contract/time_source.h"
#include "ilmarinen/repo/work_leases.h"

namespace ilmarinen::repo {

class TermLease;

struct TermAnswer {
  enum class Outcome : uint8_t {
    // Granted, or renewed, for the term from when it was asked.
    granted,
    // Another holds it.
    held_elsewhere,
    // Refused, or its end is not known: it may or may not be held, and is
    // never acted on.
    unavailable,
  };
  Outcome outcome = Outcome::unavailable;
  // Set when an asking is `granted`; a renewal leaves it empty.
  std::shared_ptr<TermLease> lease;
  // Every outcome but `granted`.
  std::string why;
};

// One grant. Its calls answer on the executor passed exactly once, never
// inline, within `within`; lost() waits on nothing. Dropped, it runs out.
class TermLease {
 public:
  virtual ~TermLease() = default;
  // Why it was lost to this node before its term ended; empty while it was not.
  virtual std::string lost() const = 0;
  virtual void renew(std::chrono::milliseconds within, boost::asio::any_io_executor executor, std::function<void(TermAnswer)> done) = 0;
  virtual void give_up(std::chrono::milliseconds within, boost::asio::any_io_executor executor, std::function<void(LeaseGivenUp)> done) = 0;
};

class TermLeases {
 public:
  virtual ~TermLeases() = default;
  virtual void ask(const std::string& name, std::chrono::milliseconds term, std::chrono::milliseconds within, boost::asio::any_io_executor executor,
                   std::function<void(TermAnswer)> done) = 0;
};

class TermWorkLeases final : public WorkLeases {
 public:
  // Renewals run on `keeping`. Null `leases`, or a term that is not positive,
  // throws std::invalid_argument.
  TermWorkLeases(std::shared_ptr<TermLeases> leases, const dannan::contract::TimeSource& time, std::chrono::milliseconds term,
                 boost::asio::any_io_executor keeping);
  void take(const std::string& name, std::chrono::milliseconds within, boost::asio::any_io_executor executor, std::function<void(LeaseTaken)> done) override;

 private:
  const std::shared_ptr<TermLeases> _leases;
  const dannan::contract::TimeSource& _time;
  const std::chrono::milliseconds _term;
  const boost::asio::any_io_executor _keeping;
};

}  // namespace ilmarinen::repo
