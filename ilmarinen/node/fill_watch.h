//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The warnings before a store's limit. A node whose store is full refuses
// every push, so it says so well before: each look at a store's used bytes and
// limit gives a level, and with it the node's health and, when a level is
// entered, one log line.
//
//   filling:     entered at FillRule::warn_percent, a warning
//   nearly full: entered at FillRule::alarm_percent, an error
//
// A level is left only fill_gap_percent below where it is entered, so a store
// at the edge does not log at every look. Both are degraded, never not ready: a
// full store still serves every fetch. A figure not published, or a limit of 0,
// is no level and sets no health: it is said once, and never read as empty or
// full.
//
// Contract. Pure: no clock, and waits on nothing. Not thread-safe: its owner
// looks from one executor (node/counters.h's).

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "dannan/status/readiness.h"

namespace ilmarinen::node {

// What a store holds and may hold, in bytes; absent when not known.
struct StoreFill {
  std::optional<uint64_t> used;
  std::optional<uint64_t> limit;
};

struct StoresFill {
  StoreFill control;
  StoreFill data;
};

// Percentages of the limit, 1 to 100, the warning below the alarm.
struct FillRule {
  uint32_t warn_percent = 75;
  uint32_t alarm_percent = 90;
};

inline constexpr uint32_t fill_gap_percent = 5;

enum class FillSeverity : uint8_t { warn, error };

struct FillLine {
  FillSeverity severity = FillSeverity::warn;
  std::string text;
};

struct FillLook {
  // None: not known.
  std::optional<dannan::status::Health> health;
  // Why, for a person; empty when ready.
  std::string reason;
  // Given when a level is entered, or when the figures stop being known.
  std::optional<FillLine> line;
};

// One store's level, from look to look.
class FillWatch {
 public:
  // `store` as an operator calls it, and the setting that raises its limit.
  FillWatch(std::string store, std::string setting, FillRule rule);

  FillLook look(const StoreFill& fill);

 private:
  enum class Level : uint8_t { low, filling, nearly_full };
  Level next(uint64_t percent) const;

  const std::string _store;
  const std::string _setting;
  const FillRule _rule;
  Level _level = Level::low;
  bool _unknown = false;
};

// Both stores' levels, given to the node's readiness and its log.
class StoreWatch {
 public:
  using Set = std::function<void(const std::string& check, dannan::status::Health health, const std::string& reason)>;
  using Write = std::function<void(FillSeverity severity, const std::string& text)>;

  StoreWatch(FillRule rule, Set set, Write write);

  void look(const StoresFill& fill);

 private:
  void tell(const char* check, const FillLook& look) const;

  FillWatch _control;
  FillWatch _data;
  const Set _set;
  const Write _write;
};

}  // namespace ilmarinen::node
