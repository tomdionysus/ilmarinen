//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/api/times.h"

#include <chrono>
#include <cstdio>
#include <limits>

namespace ilmarinen::api {

namespace {

constexpr int64_t ns_per_second = 1'000'000'000;

}  // namespace

std::string rfc3339(int64_t ns) {
  using namespace std::chrono;
  const sys_seconds at{seconds(ns >= 0 ? ns / ns_per_second : -((-ns + ns_per_second - 1) / ns_per_second))};
  const auto day = floor<days>(at);
  const year_month_day date{day};
  const hh_mm_ss time{at - day};
  char text[32];
  std::snprintf(text, sizeof(text), "%04d-%02u-%02uT%02lld:%02lld:%02lldZ", static_cast<int>(date.year()), static_cast<unsigned>(date.month()),
                static_cast<unsigned>(date.day()), static_cast<long long>(time.hours().count()), static_cast<long long>(time.minutes().count()),
                static_cast<long long>(time.seconds().count()));
  return text;
}

std::optional<int64_t> parse_rfc3339(std::string_view text) {
  using namespace std::chrono;
  // "YYYY-MM-DDTHH:MM:SSZ": digits where digits go, each separator where it goes.
  constexpr std::string_view shape = "dddd-dd-ddTdd:dd:ddZ";
  if (text.size() != shape.size()) return std::nullopt;
  for (size_t i = 0; i < shape.size(); ++i) {
    const bool digit = text[i] >= '0' && text[i] <= '9';
    if (shape[i] == 'd' ? !digit : text[i] != shape[i]) return std::nullopt;
  }
  const auto number = [&](size_t from, size_t length) {
    int out = 0;
    for (size_t i = from; i < from + length; ++i) out = out * 10 + (text[i] - '0');
    return out;
  };
  const year_month_day date{year{number(0, 4)}, month{static_cast<unsigned>(number(5, 2))}, day{static_cast<unsigned>(number(8, 2))}};
  const int hour = number(11, 2), minute = number(14, 2), second = number(17, 2);
  if (!date.ok() || date.year() < year{1970} || hour > 23 || minute > 59 || second > 59) return std::nullopt;
  const auto at = sys_days(date) + hours(hour) + minutes(minute) + seconds(second);
  const auto since_epoch = static_cast<int64_t>(at.time_since_epoch().count());
  // int64 nanoseconds end within 2262-04-11T23:47:16Z; a later time is refused, not wrapped.
  if (since_epoch > std::numeric_limits<int64_t>::max() / ns_per_second) return std::nullopt;
  return since_epoch * ns_per_second;
}

}  // namespace ilmarinen::api
