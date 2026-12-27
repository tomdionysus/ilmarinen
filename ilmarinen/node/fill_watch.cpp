//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/fill_watch.h"

#include <limits>
#include <utility>

namespace ilmarinen::node {
namespace {

constexpr const char* control_check = "ilmarinen.control_store";
constexpr const char* data_check = "ilmarinen.data_store";

// Rounded down. Past what a product can hold, the limit is divided instead.
uint64_t percent_of(uint64_t used, uint64_t limit) {
  if (used <= std::numeric_limits<uint64_t>::max() / 100) return used * 100 / limit;
  const uint64_t part = limit / 100;
  return part == 0 ? std::numeric_limits<uint64_t>::max() : used / part;
}

// The least percent at which a level entered at `entered` is kept.
uint64_t kept_from(uint32_t entered) { return entered > fill_gap_percent ? entered - fill_gap_percent : 1; }

}  // namespace

FillWatch::FillWatch(std::string store, std::string setting, FillRule rule) : _store(std::move(store)), _setting(std::move(setting)), _rule(rule) {}

FillWatch::Level FillWatch::next(uint64_t percent) const {
  if (percent >= _rule.alarm_percent || (_level == Level::nearly_full && percent >= kept_from(_rule.alarm_percent))) return Level::nearly_full;
  if (percent >= _rule.warn_percent || (_level != Level::low && percent >= kept_from(_rule.warn_percent))) return Level::filling;
  return Level::low;
}

FillLook FillWatch::look(const StoreFill& fill) {
  FillLook out;
  if (!fill.used || !fill.limit || *fill.limit == 0) {
    if (!_unknown) out.line = FillLine{FillSeverity::warn, "how full " + _store + " is is not known, so nothing warns before its limit (" + _setting + ")"};
    _unknown = true;
    return out;
  }
  _unknown = false;
  const auto percent = percent_of(*fill.used, *fill.limit);
  const auto level = next(percent);
  const bool entered = level > _level;
  _level = level;
  if (level == Level::low) {
    out.health = dannan::status::Health::ready;
    return out;
  }
  out.health = dannan::status::Health::degraded;
  out.reason = _store + (level == Level::nearly_full ? " is nearly full: " : " is filling: ") + std::to_string(*fill.used) + " of " +
               std::to_string(*fill.limit) + " bytes, " + std::to_string(percent) + " percent; a node that reaches it refuses pushes, and " + _setting +
               " raises it";
  if (entered) out.line = FillLine{level == Level::nearly_full ? FillSeverity::error : FillSeverity::warn, out.reason};
  return out;
}

StoreWatch::StoreWatch(FillRule rule, Set set, Write write)
    : _control("the control store", "storage.control.limit", rule),
      _data("the data store", "storage.data.limit", rule),
      _set(std::move(set)),
      _write(std::move(write)) {}

void StoreWatch::look(const StoresFill& fill) {
  tell(control_check, _control.look(fill.control));
  tell(data_check, _data.look(fill.data));
}

void StoreWatch::tell(const char* check, const FillLook& look) const {
  if (look.health) _set(check, *look.health, look.reason);
  if (look.line) _write(look.line->severity, look.line->text);
}

}  // namespace ilmarinen::node
