//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Another time source's time, moved on by a jump where a test chooses: a call
// runs out of its limit at a known step, whatever the speed of the threads it
// runs on, and with no waiting. A wait placed before a jump still ends when
// the source under it says so; one placed after it counts the jump.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <utility>

#include "dannan/contract/time_source.h"

namespace ilmarinen::testing {

class JumpingTime final : public dannan::contract::TimeSource {
 public:
  // `under` outlives this.
  explicit JumpingTime(const dannan::contract::TimeSource& under) : _under(under) {}

  void jump(std::chrono::milliseconds by) { _ahead_ms.fetch_add(by.count()); }

  dannan::contract::TimePoint now() const noexcept override { return _under.now() + _ahead(); }
  std::chrono::milliseconds wake_within(std::chrono::milliseconds remaining) const noexcept override { return _under.wake_within(remaining); }
  uint64_t watch(std::function<void()> moved) const override { return _under.watch(std::move(moved)); }
  uint64_t wake_at(dannan::contract::TimePoint at, std::function<void()> moved) const override { return _under.wake_at(at - _ahead(), std::move(moved)); }
  void unwatch(uint64_t id) const noexcept override { _under.unwatch(id); }

 private:
  std::chrono::milliseconds _ahead() const noexcept { return std::chrono::milliseconds(_ahead_ms.load()); }

  const dannan::contract::TimeSource& _under;
  std::atomic<int64_t> _ahead_ms{0};
};

}  // namespace ilmarinen::testing
