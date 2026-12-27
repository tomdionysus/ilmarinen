//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

// When a call made of several steps ends. A caller gives a call one deadline
// (discipline: every wait has one); a call that hands that same deadline to
// each of its steps in turn can take as many times over. A CallLimit is taken
// once, as the call starts, and each step is given what is left of it; a step
// reached with nothing left is not begun, and the call fails saying so.
//
// A value: copied into the steps' callbacks. Its time source outlives them.

#include <chrono>
#include <optional>

#include "dannan/contract/time_source.h"

namespace ilmarinen::limit {

class CallLimit {
 public:
  CallLimit(const dannan::contract::TimeSource& time, std::chrono::milliseconds deadline) : _time(&time), _until(time.now() + deadline) {}

  // What is left, in whole milliseconds; none once less than one is.
  std::optional<std::chrono::milliseconds> left() const {
    const auto out = std::chrono::duration_cast<std::chrono::milliseconds>(_until - _time->now());
    if (out <= std::chrono::milliseconds::zero()) return std::nullopt;
    return out;
  }

 private:
  const dannan::contract::TimeSource* _time;
  std::chrono::steady_clock::time_point _until;
};

}  // namespace ilmarinen::limit
