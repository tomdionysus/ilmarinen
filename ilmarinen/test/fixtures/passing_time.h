//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

// A steady time that moves on by `each` whenever it is asked, as if every step
// of a call had taken that long: a call of several steps meets its limit
// after a known number of them, with no waiting and nothing slow made.

#include <atomic>
#include <chrono>

#include "dannan/contract/time_source.h"

namespace ilmarinen::testing {

class PassingTime final : public dannan::contract::TimeSource {
 public:
  explicit PassingTime(std::chrono::milliseconds each) : _each(each) {}
  dannan::contract::TimePoint now() const noexcept override { return dannan::contract::TimePoint(std::chrono::hours(1)) + _each * _looks.fetch_add(1); }

 private:
  const std::chrono::milliseconds _each;
  mutable std::atomic<int64_t> _looks{0};
};

}  // namespace ilmarinen::testing
