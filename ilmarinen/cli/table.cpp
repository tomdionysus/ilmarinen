//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/table.h"

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <utility>

namespace ilmarinen::cli {
namespace {

constexpr std::string_view between = "  ";
constexpr std::string_view cut_short = "...";

struct Character {
  char32_t code;
  // In bytes.
  size_t length;
};

// The character at `at`. A byte that is no part of one stands for itself.
Character character_at(std::string_view text, size_t at) {
  const auto byte = [&](size_t i) { return static_cast<uint8_t>(text[i]); };
  const uint8_t first = byte(at);
  const size_t length = first < 0x80 ? 1 : first >= 0xc2 && first < 0xe0 ? 2 : first >= 0xe0 && first < 0xf0 ? 3 : first >= 0xf0 && first < 0xf5 ? 4 : 0;
  if (length == 1) return {first, 1};
  if (length == 0 || at + length > text.size()) return {0xfffd, 1};
  char32_t code = first & (0x7fU >> length);
  for (size_t i = 1; i < length; ++i) {
    if ((byte(at + i) & 0xc0) != 0x80) return {0xfffd, 1};
    code = (code << 6) | (byte(at + i) & 0x3fU);
  }
  return {code, length};
}

struct Range {
  char32_t first;
  char32_t last;
};

// Marks drawn over the character before them, and characters not drawn.
constexpr Range unseen[] = {{0x300, 0x36f},   {0x483, 0x489},   {0x591, 0x5bd},   {0x610, 0x61a},   {0x64b, 0x65f},   {0x1ab0, 0x1aff}, {0x1dc0, 0x1dff},
                            {0x200b, 0x200f}, {0x202a, 0x202e}, {0x2060, 0x206f}, {0x20d0, 0x20ff}, {0xfe00, 0xfe0f}, {0xfe20, 0xfe2f}, {0xfeff, 0xfeff}};
// Unicode's East Asian wide and full width blocks, and pictographs.
constexpr Range wide[] = {{0x1100, 0x115f}, {0x2e80, 0x303e}, {0x3041, 0xa4cf},   {0xa960, 0xa97f},   {0xac00, 0xd7a3},   {0xf900, 0xfaff},  {0xfe30, 0xfe6f},
                          {0xff00, 0xff60}, {0xffe0, 0xffe6}, {0x1f300, 0x1f64f}, {0x1f680, 0x1f6ff}, {0x1f900, 0x1f9ff}, {0x20000, 0x3fffd}};

template <size_t count>
bool within(const Range (&ranges)[count], char32_t code) {
  return std::any_of(std::begin(ranges), std::end(ranges), [&](const Range& each) { return code >= each.first && code <= each.last; });
}

size_t columns_of(char32_t code) { return within(unseen, code) ? 0 : within(wide, code) ? 2 : 1; }

// The length of the escape sequence at `at`, or none: a CSI up to its final
// byte, an OSC up to its BEL or ST, or an escape and the byte after it.
size_t escape_at(std::string_view text, size_t at) {
  if (text[at] != '\x1b') return 0;
  if (at + 1 >= text.size()) return 1;
  if (text[at + 1] == '[') {
    for (size_t end = at + 2; end < text.size(); ++end)
      if (text[end] >= 0x40 && text[end] <= 0x7e) return end + 1 - at;
    return text.size() - at;
  }
  if (text[at + 1] == ']') {
    for (size_t end = at + 2; end < text.size(); ++end) {
      if (text[end] == '\a') return end + 1 - at;
      if (text[end] == '\x1b' && end + 1 < text.size() && text[end + 1] == '\\') return end + 2 - at;
    }
    return text.size() - at;
  }
  return 2;
}

// gh's rule: columns narrower than an even share keep their width, the others
// share what is left, and what that leaves goes to the first that need it.
std::vector<size_t> widths_of(const std::vector<std::vector<std::string>>& rows, size_t width) {
  const size_t count = rows.front().size();
  std::vector<size_t> longest(count, 0);
  for (const auto& row : rows)
    for (size_t at = 0; at < count; ++at) longest[at] = std::max(longest[at], shown_width(row[at]));

  std::vector<size_t> out(count, 0);
  const auto left = [&] {
    size_t used = between.size() * (count - 1);
    for (const size_t each : out) used += each;
    return width > used ? width - used : 0;
  };
  const auto undecided = [&] { return static_cast<size_t>(std::count(out.begin(), out.end(), size_t{0})); };

  const size_t even = left() / count;
  for (size_t at = 0; at < count; ++at)
    if (longest[at] < even) out[at] = longest[at];
  if (const size_t sharing = undecided(); sharing > 0) {
    const size_t share = left() / sharing;
    for (size_t at = 0; at < count; ++at)
      if (out[at] == 0) out[at] = std::min(longest[at], share);
  }
  size_t over = left();
  for (size_t at = 0; at < count && over > 0; ++at) {
    const size_t more = std::min(over, longest[at] - out[at]);
    out[at] += more;
    over -= more;
  }
  return out;
}

std::string counted(int64_t count, const std::string& unit) { return "about " + std::to_string(count) + " " + unit + (count == 1 ? "" : "s") + " ago"; }

// `text` without what a control character would do to a terminal.
void show(std::string& out, std::string_view text, const Character& what) {
  const auto code = what.code;
  if (code < 0x20 || code == 0x7f)
    out += {'^', static_cast<char>(code ^ 0x40)};
  else if (code >= 0x80 && code < 0xa0)
    // The one character form of an escape and the one after it.
    out += {'^', '[', static_cast<char>(code - 0x40)};
  else if (code == 0xfffd)
    out += "\xef\xbf\xbd";
  else
    out += text;
}

}  // namespace

std::string one_line(std::string_view text) {
  std::string out;
  bool space = false;
  for (size_t at = 0; at < text.size();) {
    const auto next = character_at(text, at);
    if (const auto code = next.code; code == ' ' || (code >= '\t' && code <= '\r')) {
      space = !out.empty();
    } else {
      if (space) out += ' ';
      space = false;
      show(out, text.substr(at, next.length), next);
    }
    at += next.length;
  }
  return out;
}

std::string many_lines(std::string_view text) {
  std::string out;
  for (size_t at = 0; at < text.size();) {
    const auto next = character_at(text, at);
    if (next.code == '\n' || next.code == '\t')
      out += text[at];
    else if (!text.substr(at).starts_with("\r\n"))
      show(out, text.substr(at, next.length), next);
    at += next.length;
  }
  return out;
}

size_t shown_width(std::string_view text) {
  size_t out = 0;
  for (size_t at = 0; at < text.size();) {
    if (const size_t escape = escape_at(text, at)) {
      at += escape;
      continue;
    }
    const auto next = character_at(text, at);
    out += columns_of(next.code);
    at += next.length;
  }
  return out;
}

std::string cut_to_width(std::string_view text, size_t width) {
  if (shown_width(text) <= width) return std::string(text);
  const std::string_view tail = width >= cut_short.size() + 2 ? cut_short : std::string_view();
  size_t used = tail.size();
  bool coloured = false, linked = false;
  std::string out;
  for (size_t at = 0; at < text.size();) {
    if (const size_t escape = escape_at(text, at)) {
      const auto sequence = text.substr(at, escape);
      if (sequence.starts_with("\x1b[") && sequence.ends_with('m')) coloured = sequence != "\x1b[0m" && sequence != "\x1b[m";
      if (sequence.starts_with("\x1b]8;")) linked = !sequence.starts_with("\x1b]8;;\x1b") && !sequence.starts_with("\x1b]8;;\a");
      out += sequence;
      at += escape;
      continue;
    }
    const auto next = character_at(text, at);
    const size_t more = columns_of(next.code);
    if (used + more > width) break;
    out += text.substr(at, next.length);
    used += more;
    at += next.length;
  }
  out += tail;
  if (linked) out += "\x1b]8;;\x1b\\";
  if (coloured) out += "\x1b[0m";
  // A wide character left out can leave a column over.
  return out + std::string(width - used, ' ');
}

std::string laid_out(const std::vector<std::vector<std::string>>& rows, size_t width) {
  std::string out;
  if (rows.empty()) return out;
  if (rows.front().empty()) return std::string(rows.size(), '\n');
  const auto widths = widths_of(rows, width);
  for (const auto& row : rows) {
    for (size_t column = 0; column < row.size(); ++column) {
      const auto shown = cut_to_width(row[column], widths[column]);
      if (column > 0) out += between;
      out += shown;
      if (column + 1 < row.size()) out += std::string(widths[column] - shown_width(shown), ' ');
    }
    out += "\n";
  }
  return out;
}

Table::Table(std::vector<std::string> headings) {
  if (headings.empty()) throw std::logic_error("a table has columns");
  _rows.push_back(std::move(headings));
}

void Table::row(std::vector<std::string> values) {
  if (values.size() != _rows.front().size()) throw std::logic_error("a row has a value for each column");
  for (auto& each : values) each = one_line(each);
  _rows.push_back(std::move(values));
}

std::string Table::text(std::optional<size_t> width) const {
  std::string out;
  if (!width) {
    for (size_t at = 1; at < _rows.size(); ++at) {
      for (size_t column = 0; column < _rows[at].size(); ++column) out += (column ? "\t" : "") + _rows[at][column];
      out += "\n";
    }
    return out;
  }
  return laid_out(_rows, *width);
}

std::string how_long_ago(std::chrono::seconds ago) {
  constexpr int64_t minute = 60, hour = 60 * minute, day = 24 * hour, month = 30 * day, year = 365 * day;
  const int64_t past = ago.count();
  if (past < minute) return "less than a minute ago";
  if (past < hour) return counted(past / minute, "minute");
  if (past < day) return counted(past / hour, "hour");
  if (past < month) return counted(past / day, "day");
  if (past < year) return counted(past / month, "month");
  return counted(past / year, "year");
}

}  // namespace ilmarinen::cli
