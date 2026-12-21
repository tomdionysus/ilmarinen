//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// `--jq` (TODO/2026-12-14-ilm.md, "Where ilm is not gh"), against jq's manual:
// - what the subset has gives the results jq gives, in jq's order;
// - what it has not is refused by name when the filter is read, with the place;
// - `?`, `try` and `//` catch what fails in their own filter and nothing that
//   fails after it;
// - a result is printed as gh prints one: text bare, null as nothing, keys in
//   order;
// - a filter past its bounds is refused, never followed.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ilmarinen/cli/jq.h"

namespace ilmarinen::cli {
namespace {

dannan::json::value json(const std::string& text) {
  std::string why;
  auto out = dannan::json::parse(text, &why);
  if (!out) ADD_FAILURE() << text << ": " << why;
  return out.value_or(nullptr);
}

// Every result on its line, then what went wrong, if anything did.
std::string run(const std::string& filter, const std::string& input = "null") {
  std::string out;
  try {
    Jq(filter).run(json(input), [&out](const dannan::json::value& v) { out += jq_line(v, false); });
  } catch (const JqError& error) {
    out += std::string("! ") + error.what();
  }
  return out;
}

struct Case {
  std::string filter;
  std::string input;
  std::string wanted;
};

void expect(const std::vector<Case>& cases) {
  for (const auto& each : cases) EXPECT_EQ(run(each.filter, each.input), each.wanted) << each.filter << " on " << each.input;
}

TEST(CliJq, Paths) {
  expect({
      {"", R"({"a":1})", "{\"a\":1}\n"},
      {".", R"([1,2])", "[1,2]\n"},
      {".a.b", R"({"a":{"b":3}})", "3\n"},
      {".a.b", R"({"a":null})", "\n"},
      {R"(."a b"."c")", R"({"a b":{"c":1}})", "1\n"},
      {R"(.["a"]["b"])", R"({"a":{"b":4}})", "4\n"},
      {".[\"a\"].b", R"({"a":{"b":4}})", "4\n"},
      {".[1]", "[5,6]", "6\n"},
      {".[-1]", "[5,6]", "6\n"},
      {".[2]", "[5,6]", "\n"},
      {".a[0].b", R"({"a":[{"b":7}]})", "7\n"},
      {".[.k]", R"({"k":"v","v":9})", "9\n"},
      {".if", R"({"if":2})", "2\n"},
      {".[1:3]", "[0,1,2,3]", "[1,2]\n"},
      {".[:-1]", "[0,1,2]", "[0,1]\n"},
      {".[-2:]", R"("abcd")", "cd\n"},
      {".[1:2]", "\"h\u00e9llo\"", "\u00e9\n"},
      {".[5:2]", "[0,1,2]", "[]\n"},
      {".[]", "[1,[2]]", "1\n[2]\n"},
      {".[].n", R"([{"n":1},{"n":2}])", "1\n2\n"},
      {".a[]", R"({"a":{"z":1,"b":2}})", "2\n1\n"},
      {"..", "[[1]]", "[[1]]\n[1]\n1\n"},
      {".. | numbers", R"({"b":[2],"a":1})", "1\n2\n"},
  });
}

TEST(CliJq, PipesCommasAndWhatBindsTighter) {
  expect({
      {".a | .b", R"({"a":{"b":1}})", "1\n"},
      {".a, .b | . + 1", R"({"a":1,"b":2})", "2\n3\n"},
      {"(.a, .b) as $x | $x * 10", R"({"a":1,"b":2})", "10\n20\n"},
      {"1 as $x | 2 as $y | [$x, $y, $x]", "null", "[1,2,1]\n"},
      {"1 as $x | (2 as $x | $x), $x", "null", "2\n1\n"},
      {"1 + 2 * 3", "null", "7\n"},
      {"(1 + 2) * 3", "null", "9\n"},
      {"10 - 2 - 3", "null", "5\n"},
      {"-(1) + 3", "null", "2\n"},
      {"1 + 1 == 2 and true", "null", "true\n"},
      {"false and error(\"no\"), (true or error(\"no\"))", "null", "false\ntrue\n"},
      {"[.[] | -.]", "[1,-2]", "[-1,2]\n"},
      {"[(1,2) + (10,20)]", "null", "[11,12,21,22]\n"},
      {". # what follows is a note\n| 1", "null", "1\n"},
  });
}

TEST(CliJq, NumbersStayWhole) {
  expect({
      {".", "9223372036854775807", "9223372036854775807\n"},
      {".", "18446744073709551615", "18446744073709551615\n"},
      {". + 1", "41", "42\n"},
      {"7 / 2, 6 / 2, 7 % 3, -7 % 3, 5 % -3", "null", "3.5\n3\n1\n-1\n2\n"},
      {". * 2", "4611686018427387904", "9223372036854775808\n"},
      {"0.125, 1.0, 1e3, 1e-7", "null", "0.125\n1\n1000\n1e-07\n"},
      {"[.[] | floor, ceil, round]", "[1.5]", "[1,2,2]\n"},
      {"1 / 0", "null", "! cannot divide number (1) by: number (0)"},
      {"1 % 0", "null", "! cannot divide number (1) by: number (0)"},
  });
}

TEST(CliJq, TheOtherArithmetic) {
  expect({
      {". + null", R"({"a":1})", "{\"a\":1}\n"},
      {R"("a" + "b")", "null", "ab\n"},
      {"[1] + [2]", "null", "[1,2]\n"},
      {"{a:1,b:1} + {b:2}", "null", "{\"a\":1,\"b\":2}\n"},
      {"[1,2,1,3] - [1]", "null", "[2,3]\n"},
      {"{a:{b:1}} * {a:{c:2}}", "null", "{\"a\":{\"b\":1,\"c\":2}}\n"},
      {R"("a, b" / ", ")", "null", "[\"a\",\"b\"]\n"},
      {"{} + 1", "null", "! cannot add: object ({}) and number (1)"},
  });
}

TEST(CliJq, ComparisonFollowsJqsOrder) {
  expect({
      {"sort", R"([{},[],"a",1,true,false,null])", "[null,false,true,1,\"a\",[],{}]\n"},
      {"1 == 1.0, 1 != 2, \"a\" < \"b\", 2 <= 1, [1,2] > [1], {a:2} < {b:1}", "null", "true\ntrue\ntrue\nfalse\ntrue\ntrue\n"},
      {"null < false", "null", "true\n"},
  });
}

TEST(CliJq, ChoosingAndWhatIsMissing) {
  expect({
      {"if . > 1 then \"big\" elif . == 1 then \"one\" else \"small\" end", "1", "one\n"},
      {"if . then 1 end", "false", "false\n"},
      {"if (true, false) then 1 else 2 end", "null", "1\n2\n"},
      {".a // \"none\"", R"({"a":null})", "none\n"},
      {".a // .b // 3", R"({"b":2})", "2\n"},
      {"(false, 1, null, 2) // 9", "null", "1\n2\n"},
      {"(1 | error) // 5", "null", "5\n"},
      {"empty // 5", "null", "5\n"},
      {"[.[] | select(.on) | .n]", R"([{"on":true,"n":1},{"on":false,"n":2},{"n":3}])", "[1]\n"},
  });
}

TEST(CliJq, AnErrorIsCaughtWhereItWasAskedFor) {
  expect({
      {"[.[] | .a?]", R"([{"a":1},2])", "[1]\n"},
      {"try error(\"x\") catch .", "null", "x\n"},
      {"try error({a:1}) catch .a", "null", "1\n"},
      {"try .a catch \"caught\"", "1", "caught\n"},
      {"[(1, error(\"x\"), 3)?]", "null", "[1]\n"},
      // What fails after the body is not the body's.
      {"try 1 catch 2 | error(\"after\")", "null", "! error: after"},
      {"(1 // 2) | error(\"after\")", "null", "! error: after"},
      {"1, error(\"x\")", "null", "1\n! error: x"},
      {".a", "[1]", "! expected an object but got: array ([1])"},
      {".[]", "3", "! cannot iterate over: number (3)"},
  });
}

TEST(CliJq, StringsAndFormats) {
  expect({
      {R"("\(.a) is \(.b + 1)!")", R"({"a":"x","b":1})", "x is 2!\n"},
      {R"("a\t\"b\"\u00e9\\")", "null", "a\t\"b\"\u00e9\\\n"},
      {R"j("\("in \("deeper")")")j", "null", "in deeper\n"},
      {R"j("\(1,2)-\(3)")j", "null", "1-3\n2-3\n"},
      {R"("\( 1 ) after")", "null", "1 after\n"},
      {"@csv", R"(["a\"b",1,null,true])", "\"a\"\"b\",1,,true\n"},
      {"@tsv", R"(["a\tb",1,null])", "a\\tb\t1\t\n"},
      {"@json", R"({"b":1,"a":"x"})", "{\"a\":\"x\",\"b\":1}\n"},
      {"@text", "[1]", "[1]\n"},
      {"@html", R"("<a href='x'>&\"")", "&lt;a href=&#39;x&#39;&gt;&amp;&quot;\n"},
      {"@uri", "\"a b/\u00e9~\"", "a%20b%2F%C3%A9~\n"},
      {"@sh", R"(["it's",1])", "'it'\\''s' 1\n"},
      {"@base64", R"("a")", "YQ==\n"},
      {"@base64", R"("ab")", "YWI=\n"},
      {"@base64", R"("abc")", "YWJj\n"},
      {"@base64", R"("")", "\n"},
      {R"(@uri "q=\(.)&x")", R"("a&b")", "q=a%26b&x\n"},
  });
}

TEST(CliJq, ArraysAndObjectsMade) {
  expect({
      {"[.[] | {n: .name, id}]", R"([{"name":"a","id":1}])", "[{\"id\":1,\"n\":\"a\"}]\n"},
      {"{(.k): 1, \"b c\": 2, \"x\\(1)\": 3}", R"({"k":"a"})", "{\"a\":1,\"b c\":2,\"x1\":3}\n"},
      {"1 as $v | {$v, \"a\"}", R"({"a":5})", "{\"a\":5,\"v\":1}\n"},
      {"{a: (1,2)}", "null", "{\"a\":1}\n{\"a\":2}\n"},
      {"{a: 1 | . + 1, b: 3}", "null", "{\"a\":2,\"b\":3}\n"},
      {"{if: 1}", "null", "{\"if\":1}\n"},
      {"[], {}", "null", "[]\n{}\n"},
      {"{(1): 2}", "null", "! expected a string for an object's key but got: number (1)"},
  });
}

TEST(CliJq, Functions) {
  expect({
      {"length", R"("h\u00e9")", "2\n"},
      {"[.[] | length]", R"([null,[1],{"a":1},-3])", "[0,1,1,3]\n"},
      {"keys", R"({"b":1,"a":2})", "[\"a\",\"b\"]\n"},
      {"keys", "[7,8]", "[0,1]\n"},
      {"map(. + 1)", "[1,2]", "[2,3]\n"},
      {"map_values(. + 1)", R"({"a":1})", "{\"a\":2}\n"},
      {"map_values(empty)", R"({"a":1})", "{}\n"},
      {"has(\"a\"), has(\"b\")", R"({"a":null})", "true\nfalse\n"},
      {"has(0), has(1)", "[1]", "true\nfalse\n"},
      {"contains(\"b\")", R"("abc")", "true\n"},
      {"contains({a:[\"x\"]})", R"({"a":["xy"],"b":1})", "true\n"},
      {"contains([1])", "[2]", "false\n"},
      {"inside([1,2])", "[1]", "true\n"},
      {"add", "[1,2,3]", "6\n"},
      {"add", R"(["a","b"])", "ab\n"},
      {"add", "[]", "\n"},
      {"add(.[].n)", R"([{"n":1},{"n":2}])", "3\n"},
      {"any, all", "[true,false]", "true\nfalse\n"},
      {"any, all", "[]", "false\ntrue\n"},
      {"any(. > 1), all(. > 0)", "[1,2]", "true\ntrue\n"},
      {"sort_by(.n) | map(.s)", R"([{"n":2,"s":"b"},{"n":1,"s":"a"},{"n":2,"s":"c"}])", "[\"a\",\"b\",\"c\"]\n"},
      {"group_by(.n) | map(length)", R"([{"n":2},{"n":1},{"n":2}])", "[1,2]\n"},
      {"unique", "[2,1,2]", "[1,2]\n"},
      {"unique_by(.n) | length", R"([{"n":1},{"n":1}])", "1\n"},
      {"min, max", "[2,1,3]", "1\n3\n"},
      {"min_by(.n).s, max_by(.n).s", R"([{"n":2,"s":"b"},{"n":1,"s":"a"}])", "a\nb\n"},
      {"max", "[]", "\n"},
      {"to_entries", R"({"a":1})", "[{\"key\":\"a\",\"value\":1}]\n"},
      {"from_entries", R"([{"name":"a","value":false},{"key":"b","value":2}])", "{\"a\":false,\"b\":2}\n"},
      {"with_entries(select(.value > 1))", R"({"a":1,"b":2})", "{\"b\":2}\n"},
      {"flatten", "[1,[2,[3]]]", "[1,2,3]\n"},
      {"flatten(1)", "[1,[2,[3]]]", "[1,2,[3]]\n"},
      {"reverse", "[1,2]", "[2,1]\n"},
      {"first, last", "[1,2,3]", "1\n3\n"},
      {"first(.[]), [limit(2; .[])]", "[1,2,3]", "1\n[1,2]\n"},
      {"[limit(0; error(\"x\"))]", "null", "[]\n"},
      {"first(1, error(\"x\")), 5", "null", "1\n5\n"},
      {"[range(3)], [range(1; 3)], [range(5; 0; -2)]", "null", "[0,1,2]\n[1,2]\n[5,3,1]\n"},
      {"join(\", \")", R"(["a",1,null,true])", "a, 1, , true\n"},
      {"split(\",\")", R"("a,b,")", "[\"a\",\"b\",\"\"]\n"},
      {"split(\"\")", R"("ab")", "[\"a\",\"b\"]\n"},
      {"startswith(\"a\"), endswith(\"a\")", R"("ab")", "true\nfalse\n"},
      {"ltrimstr(\"a\"), rtrimstr(\"b\"), ltrimstr(\"x\")", R"("ab")", "b\na\nab\n"},
      {"ascii_downcase, ascii_upcase", R"("aB\u00e9")", "ab\u00e9\nAB\u00e9\n"},
      {"trim", R"("  a ")", "a\n"},
      {"[.[] | type]", R"([null,true,1,"a",[],{}])", "[\"null\",\"boolean\",\"number\",\"string\",\"array\",\"object\"]\n"},
      {"[.[] | tostring]", R"(["a",1,[2]])", "[\"a\",\"1\",\"[2]\"]\n"},
      {"tonumber", R"("42")", "42\n"},
      {"tonumber", R"("x")", "! cannot be read as a number: string (\"x\")"},
      {"tojson | fromjson", R"({"a":[1]})", "{\"a\":[1]}\n"},
      {"[.[] | strings], [.[] | scalars], [.[] | iterables], [.[] | values]", R"(["a",null,[]])", "[\"a\"]\n[\"a\",null]\n[[]]\n[\"a\",[]]\n"},
      {"not", "null", "true\n"},
      {"\"a\" | in({a:1})", "null", "true\n"},
  });
}

TEST(CliJq, WhatItHasNotIsRefusedByNameBeforeItRuns) {
  const auto why = [](const std::string& filter) {
    try {
      (void)Jq(filter);
    } catch (const JqError& error) {
      return std::string(error.what());
    }
    return std::string("read");
  };
  EXPECT_EQ(why(".a | test(\"x\")"), "failed to parse jq expression (line 1, column 6)\n    .a | test(\"x\")\n         ^  function not defined: test/1");
  EXPECT_EQ(why(".a\n| $x"), "failed to parse jq expression (line 2, column 3)\n    | $x\n      ^  variable not defined: $x");
  for (const auto& [filter, named] : std::vector<std::pair<std::string, std::string>>{
           {"def f: 1; f", "`def` is not supported"},
           {"reduce .[] as $x (0; . + $x)", "`reduce` is not supported"},
           {"foreach .[] as $x (0; 1)", "`foreach` is not supported"},
           {".a = 1", "assignment, `=`, is not supported"},
           {".a |= 1", "assignment, `|=`, is not supported"},
           {".a += 1", "assignment, `+=`, is not supported"},
           {".a //= 1", "assignment, `//=`, is not supported"},
           {". as [$a] | $a", "taking a value apart"},
           {"@base32", "format not defined: @base32"},
           {"$ENV", "variable not defined: $ENV"},
           {"length(1)", "function not defined: length/1"},
           {".a.", "unexpected end"},
           {".a b", "unexpected token \"b\""},
           {"[1", "unexpected end"},
           {"\"a", "a string that does not end"},
           {"\"\\q\"", "not well formed"},
           {"if 1 then 2", "unexpected end"},
           {"1 |", "unexpected end"},
           {")", "unexpected token \")\""},
       }) {
    EXPECT_NE(why(filter).find(named), std::string::npos) << filter << ": " << why(filter);
  }
}

TEST(CliJq, AFilterPastItsBoundsIsRefused) {
  const auto repeated = [](const std::string& text, size_t times) {
    std::string out;
    for (size_t i = 0; i < times; ++i) out += text;
    return out;
  };
  for (const auto& filter :
       {repeated("(", 100000 / 2), repeated("[", 60000), repeated("-", 60000), repeated("if ", 20000), repeated("try ", 15000), "1" + repeated("+1", 30000),
        "." + repeated("[0]", 20000), "1" + repeated("|1", 30000), "1" + repeated("//1", 20000), "." + repeated("?", 60000), repeated("\"\\(", 20000)}) {
    EXPECT_THROW((void)Jq(filter), JqError) << filter.substr(0, 12);
  }
  EXPECT_EQ(run(repeated(" ", 64 * 1024 + 1)), "! the jq expression is longer than 64 KiB");
  // The filter is a level, and each bracket is one more.
  EXPECT_EQ(run(repeated("(", 255) + "1" + repeated(")", 255)), "1\n");
  EXPECT_THROW((void)Jq(repeated("(", 256) + "1" + repeated(")", 256)), JqError);
  EXPECT_THROW((void)Jq(repeated("{a:", 20000)), JqError);
}

TEST(CliJq, AResultIsLaidOutForATerminal) {
  EXPECT_EQ(jq_line(json(R"({"b":[1,2],"a":"x"})"), true), "{\n  \"a\": \"x\",\n  \"b\": [\n    1,\n    2\n  ]\n}\n");
  EXPECT_EQ(jq_line(json(R"("x")"), true), "x\n");
  EXPECT_EQ(jq_line(nullptr, true), "\n");
}

TEST(CliJq, ItsFunctionsAreListedForTheHelp) {
  const auto all = " " + jq_functions() + " ";
  EXPECT_NE(all.find(" select/1 "), std::string::npos);
  EXPECT_NE(all.find(" range/3 "), std::string::npos);
  EXPECT_EQ(all.find("test/1"), std::string::npos);
}

}  // namespace
}  // namespace ilmarinen::cli
