//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Answers laid out for a person (TODO/2026-12-14-ilm.md, "Conformance to
// gh": output).

#include <gtest/gtest.h>

#include "ilmarinen/cli/printing.h"

namespace ilmarinen::cli {
namespace {

using namespace std::string_view_literals;

TEST(CliPrinting, JsonIsIndentedByTwoSpaces) {
  EXPECT_EQ(indented(R"({"a":[1,{"b":null}],"c":{ },"d":[]})"), "{\n  \"a\": [\n    1,\n    {\n      \"b\": null\n    }\n  ],\n  \"c\": {},\n  \"d\": []\n}\n");
  EXPECT_EQ(indented(" 12 \n"), "12\n");
  EXPECT_EQ(indented(""), "");
}

TEST(CliPrinting, NumbersAndStringsAreKeptByteForByte) {
  EXPECT_EQ(indented(R"([1.10,18446744073709551616,"a: {b}, \\\" [c]"])"), "[\n  1.10,\n  18446744073709551616,\n  \"a: {b}, \\\\\\\" [c]\"\n]\n");
}

TEST(CliPrinting, WhatIsNotJsonDoesNotBreakIt) {
  EXPECT_EQ(indented("\"a\\"), "\"a\\\n");
  EXPECT_EQ(indented("]"), "\n]\n");
  EXPECT_EQ(indented("["), "[\n  \n");
}

TEST(CliPrinting, EscapesAndBinaryAreKnown) {
  EXPECT_TRUE(has_escapes("a\x1b[1m"));
  EXPECT_FALSE(has_escapes("a\n"));
  EXPECT_TRUE(is_binary("a\0b"sv));
  EXPECT_FALSE(is_binary("a\tb\r\n\xc3\xa9 \x1b[1m"));
}

// The forge's text in a value, its keys too, with each escape shown as "^[".
TEST(CliPrinting, AValuesEscapesCanBeShown) {
  const auto held = dannan::json::parse(R"({"\u001bk":["a\u001b]0;b",1,null,{"c":"\u001b"}],"d":true})").value();
  EXPECT_EQ(json_text(escapes_shown(held)), R"({"^[k":["a^[]0;b",1,null,{"c":"^["}],"d":true})");
  const auto clean = dannan::json::parse(R"({"k":["a",1.5,null]})").value();
  EXPECT_EQ(escapes_shown(clean), clean);
}

}  // namespace
}  // namespace ilmarinen::cli
