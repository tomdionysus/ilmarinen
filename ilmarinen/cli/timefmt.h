//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// jq's calendar, as gojq has it: the part of Go's time package its date
// functions reach (an instant in a location, Go's normalising Date, the
// broken-down fields and the ISO week), and timefmt-go's strftime and
// strptime over it, ported line for line so that every format, flag, width
// and refusal reads as gojq's does. The local zone is the TimeZone port; the
// rest is pure.
//
// The limits are Go's: seconds within int64, an instant no earlier than
// Go's absolute zero year (-292277022399), a strftime width of at most 1024.
// Where Go wraps an int past its range in Date, this refuses instead.

#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli::timefmt {

// What went wrong, in gojq's words.
class TimeError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// Go's *time.Location, as far as jq sees one.
struct Location {
  enum class Kind { utc, local, fixed };
  Kind kind = Kind::utc;
  std::string name;  // a fixed zone's
  int64_t east = 0;  // a fixed zone's

  static Location utc() { return {}; }
  static Location local() { return {Kind::local, {}, 0}; }
  static Location fixed(std::string name, int64_t east) { return {Kind::fixed, std::move(name), east}; }
};

// An instant, and where it is read.
struct Time {
  int64_t unix = 0;
  int32_t nanos = 0;  // 0 to 999999999
  Location where;
};

// An instant's fields where it is read.
struct Broken {
  int64_t year = 0;
  int month = 0;  // 1 to 12
  int day = 0;
  int hour = 0, minute = 0, second = 0;
  int32_t nanos = 0;
  int weekday = 0;  // 0 is Sunday
  int yearday = 0;  // 1 to 366
  std::string zone;
  int64_t east = 0;
};

Broken broken(const Time& t, const TimeZone& zone);

// gojq's epochToTime: seconds since 1970, fraction and all.
// Throws "number of seconds is out of range".
Time at_epoch(double seconds, const Location& where);

// Go's time.Date: every field may overflow into the next. `month` counts
// from 1. Throws "number is out of range" past Go's range.
Time date(int64_t year, int64_t month, int64_t day, int64_t hour, int64_t minute, int64_t second, int64_t nanos, const Location& where, const TimeZone& zone);

// timefmt.Format.
std::string format(const Time& t, std::string_view format, const TimeZone& zone);

// timefmt.Parse: UTC unless the text names a zone; a name the local zone
// has gone by is the local zone. Throws `failed to parse "..." with "...": ...`.
Time parse(std::string_view source, std::string_view format, const TimeZone& zone);

// Go's %q of a string.
std::string quoted(std::string_view text);

}  // namespace ilmarinen::cli::timefmt
