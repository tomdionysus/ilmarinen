//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ilmarinen::cli {

// A list as `gh` writes one: columns under headings for a terminal, the widest
// cut with "..." until a row fits; otherwise every value whole, tab-separated,
// with no headings, for a program to read. Pure; thread-safe for distinct
// tables.
class Table {
 public:
  explicit Table(std::vector<std::string> headings);

  // As many values as there are headings; each is put through one_line.
  void row(std::vector<std::string> values);

  // `width` is the terminal's columns; nothing when it is not for a terminal.
  std::string text(std::optional<size_t> width) const;

 private:
  // The headings first.
  std::vector<std::vector<std::string>> _rows;
};

// Text that stays where it is put: each run of white space is one space, none
// at the ends, and a control character is shown ("^[") in place of being sent.
std::string one_line(std::string_view text);

// Text of many lines as it is, but for a control character other than a line's
// end or a tab, which is shown as one_line shows it.
std::string many_lines(std::string_view text);

// The columns a terminal draws UTF-8 text in. An escape sequence (a colour, a
// link) is drawn in none.
size_t shown_width(std::string_view text);

// `text` cut to `width` columns, ending "..." where there is room for it, with
// a space for a wide character that would not fit; a colour or a link open
// where it is cut is closed after it.
std::string cut_to_width(std::string_view text, size_t width);

// Rows in columns to `width`, as a table is laid out on a terminal: two spaces
// between columns, the last unpadded, the widest cut until a row fits.
std::string laid_out(const std::vector<std::vector<std::string>>& rows, size_t width);

// "about 2 days ago".
std::string how_long_ago(std::chrono::seconds ago);

}  // namespace ilmarinen::cli
