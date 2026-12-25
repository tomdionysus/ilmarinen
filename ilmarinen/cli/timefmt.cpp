//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/timefmt.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>
#include <utility>

#include "ilmarinen/cli/civil.h"

namespace ilmarinen::cli::timefmt {
namespace {

constexpr int64_t day_seconds = 86400;
// The first second of Go's absolute zero year, -292277022399: before it Go's
// calendar wraps, and gojq refuses the epoch.
constexpr int64_t earliest = -9223372028715408000;
// Past this many years either way no second fits int64.
constexpr int64_t most_years = 300000000000;

constexpr std::array<std::string_view, 12> long_months{"January", "February", "March",     "April",   "May",      "June",
                                                       "July",    "August",   "September", "October", "November", "December"};
constexpr std::array<std::string_view, 12> short_months{"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
constexpr std::array<std::string_view, 7> long_weekdays{"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
constexpr std::array<std::string_view, 7> short_weekdays{"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
constexpr std::array<std::string_view, 2> meridians{"AM", "PM"};

// Towards minus infinity, and what that leaves, in [0, b); b is positive.
int64_t floor_div(int64_t a, int64_t b) { return a / b - (a % b < 0 ? 1 : 0); }
int64_t floor_mod(int64_t a, int64_t b) { return a % b + (a % b < 0 ? b : 0); }

[[noreturn]] void out_of_range() { throw TimeError("number is out of range"); }

int64_t sum(int64_t a, int64_t b) {
  int64_t out = 0;
  if (__builtin_add_overflow(a, b, &out)) out_of_range();
  return out;
}
int64_t difference(int64_t a, int64_t b) {
  int64_t out = 0;
  if (__builtin_sub_overflow(a, b, &out)) out_of_range();
  return out;
}

// Whole days and the seconds past them. Each unit is divided into days before
// it is added, never multiplied into seconds, so a large hour that a large day
// takes back is counted exactly, and only what is out of range overflows.
struct Elapsed {
  int64_t days = 0;
  int64_t seconds = 0;  // under a day for each unit added

  void add(int64_t count, int64_t unit) {
    const int64_t in_a_day = day_seconds / unit;
    days = sum(days, floor_div(count, in_a_day));
    seconds += floor_mod(count, in_a_day) * unit;
  }
  int64_t total() const {
    int64_t whole = sum(days, floor_div(seconds, day_seconds));
    int64_t rest = floor_mod(seconds, day_seconds);
    // Both parts on one side of zero, so the first is in range if the sum is.
    if (whole < 0 && rest > 0) {
      ++whole;
      rest -= day_seconds;
    }
    int64_t out = 0;
    if (__builtin_mul_overflow(whole, day_seconds, &out)) out_of_range();
    return sum(out, rest);
  }
};

[[noreturn]] void fail(std::string why) { throw TimeError(std::move(why)); }

struct Zone {
  std::string name;
  int64_t east = 0;
};

Zone zone_of(const Time& t, const TimeZone& zone) {
  switch (t.where.kind) {
    case Location::Kind::fixed:
      return {t.where.name, t.where.east};
    case Location::Kind::local: {
      auto at = zone.at(t.unix);
      return {std::move(at.abbreviation), at.east};
    }
    case Location::Kind::utc:
      break;
  }
  return {"UTC", 0};
}

// Go's ISOWeek: the year and week of the Thursday of the week.
std::pair<int64_t, int> iso_week(const Broken& b) {
  int d = 4 - b.weekday;
  if (d == 4) d = -3;
  const int64_t thursday = days_from_civil(b.year, static_cast<unsigned>(b.month), static_cast<unsigned>(b.day)) + d;
  const Civil c = civil_from_days(thursday);
  return {c.year, static_cast<int>((thursday - days_from_civil(c.year, 1, 1)) / 7 + 1)};
}

// --- Go's %q ---

// Go's strconv.IsPrint above ASCII: not the controls, the spaces but U+0020,
// the line and paragraph separators, the format characters, private use or
// noncharacters. Unassigned code points are printed: the Unicode tables come
// later.
bool printable(uint32_t code) {
  struct Span {
    uint32_t first, last;
  };
  constexpr std::array<Span, 28> hidden{{
      {0x80, 0xA0},       {0xAD, 0xAD},       {0x600, 0x605},     {0x61C, 0x61C},     {0x6DD, 0x6DD},     {0x70F, 0x70F},     {0x890, 0x891},
      {0x8E2, 0x8E2},     {0x1680, 0x1680},   {0x180E, 0x180E},   {0x2000, 0x200F},   {0x2028, 0x202F},   {0x205F, 0x2064},   {0x2066, 0x206F},
      {0x3000, 0x3000},   {0xE000, 0xF8FF},   {0xFDD0, 0xFDEF},   {0xFEFF, 0xFEFF},   {0xFFF9, 0xFFFB},   {0x110BD, 0x110BD}, {0x110CD, 0x110CD},
      {0x13430, 0x1343F}, {0x1BCA0, 0x1BCA3}, {0x1D173, 0x1D17A}, {0xE0001, 0xE0001}, {0xE0020, 0xE007F}, {0xF0000, 0xFFFFD}, {0x100000, 0x10FFFD},
  }};
  if ((code & 0xFFFE) == 0xFFFE) return false;
  return std::none_of(hidden.begin(), hidden.end(), [code](const Span& s) { return code >= s.first && code <= s.last; });
}

void escaped(std::string& out, std::string_view text, char quote) {
  for (size_t i = 0; i < text.size();) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (c < 0x80) {
      switch (c) {
        case '\a':
          out += "\\a";
          break;
        case '\b':
          out += "\\b";
          break;
        case '\f':
          out += "\\f";
          break;
        case '\n':
          out += "\\n";
          break;
        case '\r':
          out += "\\r";
          break;
        case '\t':
          out += "\\t";
          break;
        case '\v':
          out += "\\v";
          break;
        case '\\':
          out += "\\\\";
          break;
        default:
          if (c == static_cast<unsigned char>(quote)) {
            out += '\\';
            out += static_cast<char>(c);
          } else if (c < 0x20 || c == 0x7F) {
            std::array<char, 8> hex{};
            std::snprintf(hex.data(), hex.size(), "\\x%02x", c);
            out += hex.data();
          } else {
            out += static_cast<char>(c);
          }
      }
      ++i;
      continue;
    }
    const size_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 ? 2 : 0;
    uint32_t code = n == 4 ? c & 0x07U : n == 3 ? c & 0x0FU : c & 0x1FU;
    bool valid = n != 0 && c < 0xF5 && i + n <= text.size();
    for (size_t k = 1; valid && k < n; ++k) {
      const auto more = static_cast<unsigned char>(text[i + k]);
      valid = (more & 0xC0) == 0x80;
      code = code << 6 | (more & 0x3FU);
    }
    valid = valid && !(n == 3 && code < 0x800) && !(n == 4 && (code < 0x10000 || code > 0x10FFFF)) && !(code >= 0xD800 && code <= 0xDFFF);
    if (!valid) {
      std::array<char, 8> hex{};
      std::snprintf(hex.data(), hex.size(), "\\x%02x", c);
      out += hex.data();
      ++i;
      continue;
    }
    if (!printable(code)) {
      std::array<char, 12> hex{};
      std::snprintf(hex.data(), hex.size(), code > 0xFFFF ? "\\U%08x" : "\\u%04x", code);
      out += hex.data();
    } else {
      out.append(text.substr(i, n));
    }
    i += n;
  }
}

std::string quoted_rune(std::string_view rune) {
  std::string out = "'";
  escaped(out, rune, '\'');
  return out + "'";
}

// The character at `i`, whole; Go's replacement character where the bytes
// are not one.
std::string_view rune_at(std::string_view text, size_t i) {
  const auto c = static_cast<unsigned char>(text[i]);
  if (c < 0x80) return text.substr(i, 1);
  const size_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 ? 2 : 0;
  bool valid = n != 0 && c < 0xF5 && i + n <= text.size();
  for (size_t k = 1; valid && k < n; ++k) valid = (static_cast<unsigned char>(text[i + k]) & 0xC0) == 0x80;
  return valid ? text.substr(i, n) : std::string_view("\xEF\xBF\xBD");
}

// --- timefmt.Format ---

constexpr unsigned char padding_mask = 0x7F;
// ^paddingMask: no padding at all.
constexpr unsigned char unpadded = 0x80;

int or_else(int x, int y) { return x != 0 ? x : y; }

void append_int64(std::string& buf, int64_t num, int width, unsigned char padding) {
  if (padding == unpadded) {
    buf += std::to_string(num);
    return;
  }
  padding &= padding_mask;
  const size_t i = buf.size();
  for (; width > 1; --width) buf += static_cast<char>(padding);
  size_t j = buf.size();
  buf += std::to_string(num);
  const size_t k = std::min(buf.size() - j - 1, j - i);
  if (k > 0) {
    buf.erase(j - k, k);
    j -= k;
    if (buf[i] == '0' && buf[j] == '-') {
      buf[i] = '-';
      buf[j] = '0';
    }
  }
}

void append_int(std::string& buf, int64_t num, int width, unsigned char padding) {
  if (num < 0 || num >= 10000) {
    append_int64(buf, num, width, padding);
    return;
  }
  const int digits = num < 10 ? 1 : num < 100 ? 2 : num < 1000 ? 3 : 4;
  if (padding != unpadded) {
    padding &= padding_mask;
    for (; width > digits; --width) buf += static_cast<char>(padding);
  }
  buf += std::to_string(num);
}

void append_string(std::string& buf, std::string_view str, int width, unsigned char padding, bool upper, bool swap) {
  if (width > static_cast<int>(str.size()) && padding != unpadded) {
    padding = padding < unpadded ? ' ' : padding & padding_mask;
    for (width -= static_cast<int>(str.size()); width > 0; --width) buf += static_cast<char>(padding);
  }
  if (str.empty()) return;
  if (swap && static_cast<unsigned char>(str[std::min<size_t>(1, str.size() - 1)]) < 'a') {
    for (char c : str) buf += c >= 'A' && c <= 'Z' ? static_cast<char>(c + 0x20) : c;
    return;
  }
  if (swap || upper) {
    for (char c : str) buf += c >= 'a' && c <= 'z' ? static_cast<char>(c - 0x20) : c;
    return;
  }
  buf += str;
}

// What was asked from its last %, as it was written.
void append_last(std::string& buf, std::string_view format, int width, unsigned char padding) {
  const auto at = format.rfind('%');
  if (at != std::string_view::npos) append_string(buf, format.substr(at), width, padding, false, false);
}

// --- timefmt.Parse ---

std::string cannot_parse(char b) { return std::string("cannot parse \"%") + b + "\""; }
std::string expected(std::string_view rune) { return "expected " + quoted_rune(rune); }
std::string colons_of(int colons) { return std::string(":::z\"").substr(static_cast<size_t>(3 - colons)); }
std::string z_unparsed(int colons) { return "cannot parse \"%" + colons_of(colons); }
std::string z_without_colon(int colons) { return "expected ':' for \"%" + colons_of(colons); }

// parseInt: up to `size` digits within [lo, hi]; the end, or 0 for none.
std::pair<int64_t, size_t> digits(std::string_view s, size_t at, size_t size, int64_t lo, int64_t hi) {
  int64_t v = 0;
  size_t i = at;
  for (const size_t end = std::min(at + size, s.size()); i < end; ++i) {
    const auto d = static_cast<unsigned char>(s[i] - '0');
    if (d >= 10) break;
    v = v * 10 + d;
  }
  if (i == at || v < lo || hi < v) return {0, 0};
  return {v, i};
}

int64_t parse_int(std::string_view s, size_t& j, size_t size, int64_t lo, int64_t hi, char format) {
  const auto [v, end] = digits(s, j, size, lo, hi);
  if (end == 0) fail(cannot_parse(format));
  j = end;
  return v;
}

int64_t parse_int64(std::string_view s, size_t& j, int64_t most, char format) {
  int64_t v = 0;
  size_t i = j;
  for (; i < s.size(); ++i) {
    const auto d = static_cast<unsigned char>(s[i] - '0');
    if (d >= 10) break;
    v = v * 10 + d;
    if (v > most) fail(cannot_parse(format));
  }
  if (i == j) fail(cannot_parse(format));
  j = i;
  return v;
}

template <size_t N>
int64_t parse_any(std::string_view s, size_t& j, const std::array<std::string_view, N>& candidates, char format) {
  for (size_t i = 0; i < N; ++i) {
    const auto& xs = candidates[i];
    size_t at = j;
    bool same = true;
    for (size_t k = 0; same && k < xs.size(); ++k, ++at) {
      same = at < s.size() && (xs[k] == s[at] || (xs[k] | 0x20) == (s[at] | 0x20));
    }
    if (same) {
      j = at;
      return static_cast<int64_t>(i) + 1;
    }
  }
  fail(cannot_parse(format));
}

int parse_sign(std::string_view s, size_t& j) {
  if (j < s.size() && s[j] == '-') {
    ++j;
    return -1;
  }
  return 1;
}

// Go's parseSignedOffset: the length of a signed hour of at most 23, or 0.
size_t signed_offset(std::string_view value) {
  if (value.empty() || (value[0] != '-' && value[0] != '+')) return 0;
  size_t i = 1;
  int64_t x = 0;
  for (; i < value.size() && value[i] >= '0' && value[i] <= '9'; ++i) x = std::min<int64_t>(x * 10 + (value[i] - '0'), 1000);
  if (i == 1 || x > 23) return 0;
  return i;
}

// Go's parseTimeZone: the length of what looks like a zone's name, or 0.
size_t zone_length(std::string_view value) {
  if (value.size() < 3) return 0;
  if (value.size() >= 4 && (value.substr(0, 4) == "ChST" || value.substr(0, 4) == "MeST")) return 4;
  if (value.substr(0, 3) == "GMT") return value.size() == 3 ? 3 : 3 + signed_offset(value.substr(3));
  if (value[0] == '+' || value[0] == '-') return signed_offset(value);
  size_t upper = 0;
  while (upper < 6 && upper < value.size() && value[upper] >= 'A' && value[upper] <= 'Z') ++upper;
  switch (upper) {
    case 5:
      return value[4] == 'T' ? 5 : 0;
    case 4:
      return value[3] == 'T' || value.substr(0, 4) == "WITA" ? 4 : 0;
    case 3:
      return 3;
    default:
      return 0;
  }
}

// time.ParseInLocation("MST", name, Local).Location().
std::optional<Location> zone_named(const std::string& name, const TimeZone& zone) {
  if (name.starts_with("UTC")) return name.size() == 3 ? std::optional(Location::utc()) : std::nullopt;
  if (const auto n = zone_length(name); n == 0 || n != name.size()) return std::nullopt;
  if (zone.knows(name)) return Location::local();
  const int64_t east = name.size() > 3 && name.starts_with("GMT") ? std::stoll(name.substr(3)) * 3600 : 0;
  return Location::fixed(name, east);
}

Zone location_zone(const Location& where, const TimeZone& zone) { return zone_of(date(2000, 1, 1, 0, 0, 0, 0, where, zone), zone); }

Time parse_time(std::string_view source, std::string_view format, const TimeZone& zone) {
  int64_t year = 1900, month = 1, day = 0, hour = 0, minute = 0, second = 0, nanosecond = 0;
  int64_t week = 0, weekday = 0, yday = 0, ampm = 0, century = -1;
  int colons = 0, sign = 0, weekstart = -1;
  bool has_iso_year = false, has_unix = false, has_zone_name = false, has_zone_offset = false;
  std::string_view pending;
  Location loc = Location::utc();
  const size_t l = source.size();
  size_t j = 0;
  const auto skip_space = [&] {
    if (j < l && source[j] == ' ') ++j;
  };
  for (size_t i = 0; i < format.size(); ++i) {
    char b = format[i];
    if (b != '%') {
      if (j >= l || source[j] != b) fail(expected(rune_at(format, i)));
      ++j;
      continue;
    }
    if (++i == format.size()) fail("stray \"%\"");
    b = format[i];
  L:
    switch (b) {
      case 'G':
        has_iso_year = true;
        [[fallthrough]];
      case 'Y':
        sign = parse_sign(source, j);
        year = parse_int(source, j, 4, 0, 9999, b) * sign;
        break;
      case 'g':
        has_iso_year = true;
        [[fallthrough]];
      case 'y':
        year = parse_int(source, j, 2, 0, 99, b);
        year += year < 69 ? 2000 : 1900;
        break;
      case 'C':
        if (parse_sign(source, j) < 0) fail("negative century is not supported for \"%C\"");
        century = parse_int(source, j, 2, 0, 99, 'C');
        break;
      case 'm':
        month = parse_int(source, j, 2, 1, 12, 'm');
        break;
      case 'B':
        month = parse_any(source, j, long_months, 'B');
        break;
      case 'b':
      case 'h':
        month = parse_any(source, j, short_months, b);
        break;
      case 'A':
        weekday = parse_any(source, j, long_weekdays, 'A');
        break;
      case 'a':
        weekday = parse_any(source, j, short_weekdays, 'a');
        break;
      case 'w':
        weekday = parse_int(source, j, 1, 0, 6, 'w') + 1;
        break;
      case 'u':
        weekday = parse_int(source, j, 1, 1, 7, 'u') % 7 + 1;
        break;
      case 'V':
        week = parse_int(source, j, 2, 1, 53, b);
        weekstart = 4;
        weekday = weekday != 0 ? weekday : 2;
        break;
      case 'U':
        week = parse_int(source, j, 2, 0, 53, b);
        weekstart = 0;
        weekday = weekday != 0 ? weekday : 1;
        break;
      case 'W':
        week = parse_int(source, j, 2, 0, 53, b);
        weekstart = 1;
        weekday = weekday != 0 ? weekday : 2;
        break;
      case 'e':
        skip_space();
        [[fallthrough]];
      case 'd':
        day = parse_int(source, j, 2, 1, 31, b);
        break;
      case 'j':
        yday = parse_int(source, j, 3, 1, 366, 'j');
        break;
      case 'k':
        skip_space();
        [[fallthrough]];
      case 'H':
        hour = parse_int(source, j, 2, 0, 23, b);
        break;
      case 'l':
        skip_space();
        [[fallthrough]];
      case 'I':
        hour = parse_int(source, j, 2, 1, 12, b);
        if (hour == 12) hour = 0;
        break;
      case 'P':
      case 'p':
        ampm = parse_any(source, j, meridians, b);
        break;
      case 'M':
        minute = parse_int(source, j, 2, 0, 59, 'M');
        break;
      case 'S':
        second = parse_int(source, j, 2, 0, 60, 'S');
        break;
      case 's': {
        sign = parse_sign(source, j);
        // The last second of the year 2147483647, or the first of -2147483648.
        const int64_t most = sign < 0 ? 67768100567971200 : 67767976233532799;
        const int64_t unix = parse_int64(source, j, most, 's');
        const Broken t = broken(Time{sign * unix, 0, Location::utc()}, zone);
        year = t.year;
        month = t.month;
        day = t.day;
        hour = t.hour;
        minute = t.minute;
        second = t.second;
        has_unix = true;
        break;
      }
      case 'f': {
        const size_t start = j;
        int64_t micro = parse_int(source, j, 6, 0, 999999, 'f');
        for (size_t n = j - start; n < 6; ++n) micro *= 10;
        nanosecond = micro * 1000;
        break;
      }
      case 'Z': {
        if (j >= l) fail(cannot_parse('Z'));
        const size_t start = j;
        if (source[j] == '+' || source[j] == '-') {
          for (++j; j < l && static_cast<unsigned char>(source[j] - '0') < 10; ++j) {
          }
        } else if (j + 4 <= l && (source.substr(j, 4) == "ChST" || source.substr(j, 4) == "MeST")) {
          j += 4;
        } else {
          for (; j < l && static_cast<unsigned char>(source[j] - 'A') <= 'Z' - 'A'; ++j) {
          }
        }
        const std::string name(source.substr(start, j - start));
        const auto named = zone_named(name, zone);
        if (!named) fail(cannot_parse('Z'));
        loc = has_zone_offset ? Location::fixed(name, location_zone(loc, zone).east) : *named;
        has_zone_name = true;
        break;
      }
      case 'z': {
        if (j >= l) fail(z_unparsed(colons));
        sign = 1;
        switch (source[j]) {
          case '-':
            sign = -1;
            [[fallthrough]];
          case '+': {
            size_t at = j + 1;
            const auto [hours, after_hours] = digits(source, at, 2, 0, 23);
            j = after_hours;
            if (j != at + 2) fail(z_unparsed(colons));
            if (j >= l || source[j] != ':') {
              if (colons > 0 && colons < 3) fail(z_without_colon(colons));
            } else if (++j, colons == 0) {
              colons = 4;
            }
            at = j;
            const auto [minutes, after_minutes] = digits(source, at, 2, 0, 59);
            int64_t seconds = 0;
            j = after_minutes;
            if (j != at + 2) {
              if (colons > 0 && colons != 3) fail(z_unparsed(colons & 3));
              j = at;
            } else if (colons > 1) {
              if (j >= l || source[j] != ':') {
                if (colons < 3) fail(z_without_colon(colons));
              } else {
                at = j + 1;
                const auto [found, after_seconds] = digits(source, at, 2, 0, 59);
                seconds = found;
                j = after_seconds;
                if (j != at + 2) {
                  if (colons < 3) fail(z_unparsed(colons));
                  j = at - 1;
                }
              }
            }
            std::string name;
            if (has_zone_name) name = location_zone(loc, zone).name;
            loc = Location::fixed(std::move(name), sign * ((hours * 60 + minutes) * 60 + seconds));
            colons = 0;
            has_zone_offset = true;
            break;
          }
          case 'Z':
            loc = Location::utc();
            colons = 0;
            ++j;
            break;
          default:
            fail(z_unparsed(colons));
        }
        break;
      }
      case ':':
        if (!pending.empty()) {
          if (j >= l || source[j] != b) fail(expected(":"));
          ++j;
          break;
        }
        for (colons = 1; colons <= 3; ++colons) {
          if (++i == format.size()) break;
          b = format[i];
          if (b == 'z') goto L;
          if (b != ':' || colons == 3) break;
        }
        fail("expected 'z' after \"%" + std::string(":::\"").substr(static_cast<size_t>(3 - colons)));
      case 't':
      case 'n': {
        const size_t start = j;
        while (j < l && (source[j] == ' ' || (source[j] >= '\t' && source[j] <= '\r'))) ++j;
        if (start == j) fail(std::string("expected a space for \"%") + b + "\"");
        break;
      }
      case '%':
        if (j >= l || source[j] != b) fail(expected("%"));
        ++j;
        break;
      case 'c':
        pending = "a b e H:M:S Y";
        break;
      case '+':
        pending = "a b e H:M:S Z Y";
        break;
      case 'v':
        pending = "e-b-Y";
        break;
      case 'r':
        pending = "I:M:S p";
        break;
      case 'F':
        pending = "Y-m-d";
        break;
      case 'D':
      case 'x':
        pending = "m/d/y";
        break;
      case 'T':
      case 'X':
        pending = "H:M:S";
        break;
      case 'R':
        pending = "H:M";
        break;
      default:
        if (pending.empty()) fail("unexpected format \"%" + std::string(rune_at(format, i)) + "\"");
        if (j >= l || source[j] != b) fail(expected(std::string_view(&b, 1)));
        ++j;
    }
    if (!pending.empty()) {
      b = pending[0];
      pending.remove_prefix(1);
      goto L;
    }
  }
  if (j < l) fail("unparsed string " + quoted(source.substr(j)));
  if (ampm > 0) hour = hour % 12 + (ampm - 1) * 12;
  if (century >= 0) year = century * 100 + year % 100;
  const auto on_day = [&]() -> Time {
    if (has_iso_year) fail("use \"%Y\" to parse non-ISO year");
    if (has_unix) {
      Time t = date(year, month, day, hour, minute, second, nanosecond, Location::utc(), zone);
      t.where = loc;
      return t;
    }
    return date(year, month, day, hour, minute, second, nanosecond, loc, zone);
  };
  if (day > 0) return on_day();
  if (yday > 0) {
    if (has_iso_year) fail("use \"%Y\" to parse non-ISO year for \"%j\"");
    return date(year, 1, yday, hour, minute, second, nanosecond, loc, zone);
  }
  if (has_iso_year || weekstart >= 0) {
    if (has_iso_year && weekstart < 0) {
      weekstart = 4;
      week = 1;
      weekday = weekday != 0 ? weekday : 2;
    }
    if ((weekstart == 4) != has_iso_year) {
      if (has_iso_year) fail("use \"%Y\" to parse non-ISO year for \"%U\" or \"%W\"");
      fail("use \"%G\" to parse ISO year for \"%V\"");
    }
    if (weekstart > 0 && weekday == 1) ++week;
    const int before = broken(date(year, 1, -weekstart, 0, 0, 0, 0, Location::utc(), zone), zone).weekday;
    return date(year, 1, week * 7 - weekstart - before + weekday - 1, hour, minute, second, nanosecond, loc, zone);
  }
  day = 1;
  return on_day();
}

}  // namespace

Broken broken(const Time& t, const TimeZone& zone) {
  Zone z = zone_of(t, zone);
  // Apart, as the instant and its offset may pass int64 together.
  const int64_t past = floor_mod(t.unix, day_seconds) + floor_mod(z.east, day_seconds);
  const int64_t days = floor_div(t.unix, day_seconds) + floor_div(z.east, day_seconds) + past / day_seconds;
  const auto seconds = static_cast<int>(past % day_seconds);
  const Civil c = civil_from_days(days);
  Broken b;
  b.year = c.year;
  b.month = static_cast<int>(c.month);
  b.day = static_cast<int>(c.day);
  b.hour = seconds / 3600;
  b.minute = seconds % 3600 / 60;
  b.second = seconds % 60;
  b.nanos = t.nanos;
  b.weekday = static_cast<int>(floor_mod(days + 4, 7));
  b.yearday = static_cast<int>(days - days_from_civil(c.year, 1, 1) + 1);
  b.zone = std::move(z.name);
  b.east = z.east;
  return b;
}

Time at_epoch(double seconds, const Location& where) {
  const double whole = std::floor(seconds);
  if (!(whole >= -9223372036854775808.0 && whole < 9223372036854775808.0) || whole < static_cast<double>(earliest)) {
    throw TimeError("number of seconds is out of range");
  }
  auto unix = static_cast<int64_t>(whole);
  auto nanos = static_cast<int64_t>((seconds - whole) * 1e9);
  if (nanos >= 1000000000) {
    ++unix;
    nanos -= 1000000000;
  }
  return {unix, static_cast<int32_t>(nanos), where};
}

Time date(int64_t year, int64_t month, int64_t day, int64_t hour, int64_t minute, int64_t second, int64_t nanos, const Location& where, const TimeZone& zone) {
  // The month counts from 1: a multiple of 12 is the December before.
  const int64_t in_year = floor_mod(month, 12);
  const int64_t years = sum(year, floor_div(month, 12) - (in_year == 0 ? 1 : 0));
  if (years > most_years || years < -most_years) out_of_range();
  Elapsed wall;
  wall.days = days_from_civil(years, in_year == 0 ? 12 : static_cast<unsigned>(in_year), 1) - 1;
  wall.add(day, day_seconds);
  wall.add(hour, 3600);
  wall.add(minute, 60);
  wall.add(second, 1);
  wall.add(floor_div(nanos, 1000000000), 1);
  int64_t unix = 0;
  if (where.kind == Location::Kind::local) {
    // Go's Date: the offset at the wall time read as UTC, and if the
    // instant that gives lies in another offset's span, that one.
    const int64_t as_utc = wall.total();
    const int64_t utc = difference(as_utc, zone.at(as_utc).east);
    unix = difference(as_utc, zone.at(utc).east);
  } else {
    if (where.kind == Location::Kind::fixed) {
      wall.days = difference(wall.days, floor_div(where.east, day_seconds));
      wall.seconds -= floor_mod(where.east, day_seconds);
    }
    unix = wall.total();
  }
  return {unix, static_cast<int32_t>(floor_mod(nanos, 1000000000)), where};
}

std::string format(const Time& t, std::string_view format, const TimeZone& zone) {
  const Broken k = broken(t, zone);
  std::string buf;
  int width = 0, colons = 0;
  unsigned char padding = '0';
  std::string_view pending;
  bool upper = false, swap = false;
  const size_t size = format.size();
  for (size_t i = 0; i < size; ++i) {
    char b = format[i];
    if (b != '%') {
      buf += b;
      continue;
    }
    if (++i == size) {
      buf += '%';
      break;
    }
    b = format[i];
    width = 0;
    padding = '0';
    upper = false;
    swap = false;
  L:
    switch (b) {
      case '-':
        if (!pending.empty()) {
          buf += '-';
          break;
        }
        if (++i == size) {
          append_last(buf, format, width, padding);
          return buf;
        }
        padding = unpadded;
        b = format[i];
        goto L;
      case '_':
        if (++i == size) {
          append_last(buf, format, width, padding);
          return buf;
        }
        padding = ' ' | unpadded;
        b = format[i];
        goto L;
      case '^':
        if (++i == size) {
          append_last(buf, format, width, padding);
          return buf;
        }
        upper = true;
        b = format[i];
        goto L;
      case '#':
        if (++i == size) {
          append_last(buf, format, width, padding);
          return buf;
        }
        swap = true;
        b = format[i];
        goto L;
      case '0':
        if (++i == size) {
          append_last(buf, format, width, padding);
          return buf;
        }
        padding = '0' | unpadded;
        b = format[i];
        goto L;
      case '1':
      case '2':
      case '3':
      case '4':
      case '5':
      case '6':
      case '7':
      case '8':
      case '9':
        width = b & 0x0F;
        for (++i; i < size; ++i) {
          b = format[i];
          if (b < '0' || b > '9') break;
          width = std::min(width * 10 + (b & 0x0F), 1024);
        }
        if (padding == unpadded) padding = ' ' | unpadded;
        if (i == size) {
          append_last(buf, format, width, padding);
          return buf;
        }
        goto L;
      case 'Y':
        append_int(buf, k.year, or_else(width, 4), padding);
        break;
      case 'y':
        append_int(buf, std::abs(k.year % 100), std::max(width, 2), padding);
        break;
      case 'C': {
        int64_t c = k.year / 100;
        const bool z = k.year < 0 && c == 0;
        if (z) c = -1;
        append_int(buf, c, std::max(width, 2), padding);
        if (z) buf.back() = '0';
        break;
      }
      case 'g':
        append_int(buf, std::abs(iso_week(k).first % 100), std::max(width, 2), padding);
        break;
      case 'G':
        append_int(buf, iso_week(k).first, or_else(width, 4), padding);
        break;
      case 'm':
        append_int(buf, k.month, std::max(width, 2), padding);
        break;
      case 'B':
        append_string(buf, long_months.at(static_cast<size_t>(k.month - 1)), width, padding, upper, swap);
        break;
      case 'b':
      case 'h':
        append_string(buf, short_months.at(static_cast<size_t>(k.month - 1)), width, padding, upper, swap);
        break;
      case 'A':
        append_string(buf, long_weekdays.at(static_cast<size_t>(k.weekday)), width, padding, upper, swap);
        break;
      case 'a':
        append_string(buf, short_weekdays.at(static_cast<size_t>(k.weekday)), width, padding, upper, swap);
        break;
      case 'w':
        append_int(buf, k.weekday, width, padding);
        break;
      case 'u':
        append_int(buf, or_else(k.weekday, 7), width, padding);
        break;
      case 'V':
        append_int(buf, iso_week(k).second, std::max(width, 2), padding);
        break;
      case 'U':
        append_int(buf, (k.yearday + 6 - k.weekday) / 7, std::max(width, 2), padding);
        break;
      case 'W': {
        int week = k.yearday;
        if (k.weekday > 0) week -= k.weekday - 7;
        append_int(buf, week / 7, std::max(width, 2), padding);
        break;
      }
      case 'e':
        if (padding < unpadded) padding = ' ';
        [[fallthrough]];
      case 'd':
        append_int(buf, k.day, std::max(width, 2), padding);
        break;
      case 'j':
        append_int(buf, k.yearday, std::max(width, 3), padding);
        break;
      case 'k':
        if (padding < unpadded) padding = ' ';
        [[fallthrough]];
      case 'H':
        append_int(buf, k.hour, std::max(width, 2), padding);
        break;
      case 'l':
        if (padding < unpadded) padding = ' ';
        [[fallthrough]];
      case 'I':
        append_int(buf, or_else(k.hour % 12, 12), std::max(width, 2), padding);
        break;
      case 'P':
        swap = !upper && !swap;
        [[fallthrough]];
      case 'p':
        append_string(buf, k.hour < 12 ? "AM" : "PM", width, padding, upper, swap);
        break;
      case 'M':
        append_int(buf, k.minute, std::max(width, 2), padding);
        break;
      case 'S':
        append_int(buf, k.second, std::max(width, 2), padding);
        break;
      case 's':
        if (padding < unpadded) padding = ' ';
        append_int64(buf, t.unix, width, padding);
        break;
      case 'f':
        append_int(buf, k.nanos / 1000, or_else(width, 6), padding);
        break;
      case 'Z':
      case 'z': {
        if (b == 'Z' && !k.zone.empty()) {
          append_string(buf, k.zone, width, padding, upper, swap);
          break;
        }
        int64_t offset = k.east;
        const size_t start = buf.size();
        if (padding != unpadded) {
          for (; width > 1; --width) buf += static_cast<char>(padding & padding_mask);
        }
        const size_t j = buf.size();
        if (offset < 0) {
          buf += '-';
          offset = -offset;
        } else {
          buf += '+';
        }
        const size_t hours = buf.size();
        append_int(buf, offset / 3600, 2, padding);
        if (buf[hours] == ' ') std::swap(buf[hours - 1], buf[hours]);
        offset %= 3600;
        if (colons <= 2 || offset != 0) {
          if (colons != 0) buf += ':';
          append_int(buf, offset / 60, 2, '0');
          offset %= 60;
          if (colons == 2 || (colons == 3 && offset != 0)) {
            buf += ':';
            append_int(buf, offset, 2, '0');
          }
        }
        colons = 0;
        if (const size_t cut = std::min(buf.size() - j - 1, j - start); cut > 0) {
          buf.erase(j - cut, cut);
          if ((padding & padding_mask) == '0') std::swap(buf[start], buf[j - cut]);
        }
        break;
      }
      case ':':
        if (!pending.empty()) {
          buf += ':';
          break;
        }
        colons = 1;
        for (++i; i < size; ++i) {
          if (format[i] == ':') {
            ++colons;
            continue;
          }
          if (format[i] == 'z') {
            if (colons > 3) {
              ++i;
              break;
            }
            b = 'z';
            goto L;
          }
          break;
        }
        append_last(buf, format.substr(0, i), width, padding);
        --i;
        colons = 0;
        break;
      case 't':
        append_string(buf, "\t", width, padding, false, false);
        break;
      case 'n':
        append_string(buf, "\n", width, padding, false, false);
        break;
      case '%':
        append_string(buf, "%", width, padding, false, false);
        break;
      case 'c':
        pending = "a b e H:M:S Y";
        swap = false;
        break;
      case '+':
        pending = "a b e H:M:S Z Y";
        swap = false;
        break;
      case 'v':
        pending = "e-b-Y";
        swap = false;
        break;
      case 'r':
        pending = "I:M:S p";
        swap = false;
        break;
      case 'F':
        pending = "Y-m-d";
        break;
      case 'D':
      case 'x':
        pending = "m/d/y";
        break;
      case 'T':
      case 'X':
        pending = "H:M:S";
        break;
      case 'R':
        pending = "H:M";
        break;
      default:
        if (pending.empty()) append_last(buf, format.substr(0, i), width - 1, padding);
        buf += b;
    }
    if (!pending.empty()) {
      b = pending[0];
      pending.remove_prefix(1);
      width = 0;
      padding = '0';
      goto L;
    }
  }
  return buf;
}

Time parse(std::string_view source, std::string_view format, const TimeZone& zone) {
  try {
    return parse_time(source, format, zone);
  } catch (const TimeError& error) {
    throw TimeError("failed to parse " + quoted(source) + " with " + quoted(format) + ": " + error.what());
  }
}

std::string quoted(std::string_view text) {
  std::string out = "\"";
  escaped(out, text, '"');
  return out + "\"";
}

}  // namespace ilmarinen::cli::timefmt
