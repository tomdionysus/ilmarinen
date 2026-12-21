//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Lists are written as `gh` writes them (TODO/2026-12-14-ilm.md, "Output"): a
// table on a terminal, cut to its width, and tab-separated lines otherwise.

#include <gtest/gtest.h>

#include "ilmarinen/cli/table.h"

namespace ilmarinen::cli {
namespace {

using namespace std::chrono_literals;

Table three() {
  Table out({"NAME", "ABOUT", "INFO"});
  out.row({"ada/engine", "Computes", "public"});
  out.row({"bob/x", "", "private"});
  return out;
}

TEST(CliTable, OffATerminalItIsTabsAndNoHeadings) { EXPECT_EQ(three().text(std::nullopt), "ada/engine\tComputes\tpublic\nbob/x\t\tprivate\n"); }

TEST(CliTable, OnATerminalItIsColumnsUnderHeadings) {
  EXPECT_EQ(three().text(80),
            "NAME        ABOUT     INFO\n"
            "ada/engine  Computes  public\n"
            "bob/x                 private\n");
}

// Short columns keep their width; the long one is cut to what is left.
TEST(CliTable, ALongColumnIsCutToTheWidth) {
  Table table({"A", "B"});
  table.row({"1", "abcdefghijklmnop"});
  EXPECT_EQ(table.text(13), "A  B\n1  abcdefg...\n");
  EXPECT_EQ(table.text(7), "A  B\n1  abcd\n");
  EXPECT_EQ(table.text(std::nullopt), "1\tabcdefghijklmnop\n");
}

TEST(CliTable, ATerminalTooNarrowForAnythingStillGetsItsRows) {
  Table table({"A", "B"});
  table.row({"one", "two"});
  EXPECT_EQ(table.text(0), "  \n  \n");
}

// A character is as wide as it is drawn, and is never cut in half.
TEST(CliTable, WidthIsWhatIsDrawn) {
  EXPECT_EQ(shown_width("abc"), 3U);
  EXPECT_EQ(shown_width("\xc3\xa9"), 1U);
  EXPECT_EQ(shown_width("e\xcc\x81"), 1U);
  EXPECT_EQ(shown_width("\xe6\x97\xa5\xe6\x9c\xac"), 4U);
  Table table({"A", "B"});
  table.row({"\xe6\x97\xa5\xe6\x9c\xac", "x"});
  table.row({"ab", "y"});
  EXPECT_EQ(table.text(80), "A     B\n\xe6\x97\xa5\xe6\x9c\xac  x\nab    y\n");
  Table narrow({"A"});
  narrow.row({"\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e"});
  EXPECT_EQ(narrow.text(3), "A\n\xe6\x97\xa5 \n");
}

// What the forge holds is other people's text: it cannot end a row, make a
// column or reach the terminal.
TEST(CliTable, AValueIsOneLineOfText) {
  Table table({"A", "B"});
  table.row({" a\tb\n\nc ", "\x1b]0;x\x07\x7f"});
  EXPECT_EQ(table.text(std::nullopt), "a b c\t^[]0;x^G^?\n");
  EXPECT_EQ(one_line("\xc2\x9b"
                     "1m"),
            "^[[1m");
}

// Text of many lines keeps them and its tabs, and nothing else that would do
// more to a terminal than be read.
TEST(CliTable, ManyLinesKeepTheirLinesAlone) {
  EXPECT_EQ(many_lines("# A\r\n\n\tb  c\n"), "# A\n\n\tb  c\n");
  EXPECT_EQ(many_lines("ab\rc\x1b[2J\x08\x7f"), "ab^Mc^[[2J^H^?");
  EXPECT_EQ(many_lines("\xc2\x9b"
                       "1m\xff\xe6\x97\xa5"),
            "^[[1m\xef\xbf\xbd\xe6\x97\xa5");
}

TEST(CliTable, HowLongAgoIsInGhsWords) {
  EXPECT_EQ(how_long_ago(59s), "less than a minute ago");
  EXPECT_EQ(how_long_ago(-5min), "less than a minute ago");
  EXPECT_EQ(how_long_ago(60s), "about 1 minute ago");
  EXPECT_EQ(how_long_ago(59min), "about 59 minutes ago");
  EXPECT_EQ(how_long_ago(1h), "about 1 hour ago");
  EXPECT_EQ(how_long_ago(47h), "about 1 day ago");
  EXPECT_EQ(how_long_ago(29 * 24h), "about 29 days ago");
  EXPECT_EQ(how_long_ago(30 * 24h), "about 1 month ago");
  EXPECT_EQ(how_long_ago(364 * 24h), "about 12 months ago");
  EXPECT_EQ(how_long_ago(800 * 24h), "about 2 years ago");
}

}  // namespace
}  // namespace ilmarinen::cli
