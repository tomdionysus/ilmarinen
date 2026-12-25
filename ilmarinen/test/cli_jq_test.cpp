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
// - a filter past its bounds is refused, never followed;
// - the environment is what the run is given, what `debug`, `stderr` and
//   `halt_error` write goes to the error stream, and a halt ends the program
//   with its status, past every `try` (TODO/2026-12-22-jq.md, step 7).

#include <gtest/gtest.h>

#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ilmarinen/cli/jq.h"
#include "ilmarinen/cli/system.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

dannan::json::value json(const std::string& text) {
  std::string why;
  auto out = dannan::json::parse(text, &why);
  if (!out) ADD_FAILURE() << text << ": " << why;
  return out.value_or(nullptr);
}

// Room for every case but those of the limits themselves.
constexpr JqLimits roomy{size_t{16} << 20, 10000, 10000, 100000};

// ThreadSanitizer keeps the calls in progress in an array of 65,536 and writes
// past its end unchecked (kShadowStackSize in its tsan_rtl), so a test that goes
// deeper is not run under it; a smaller one beside it is.
#ifdef __SANITIZE_THREAD__
#define SKIP_PAST_TSAN_CALLS(depth) GTEST_SKIP() << "ThreadSanitizer follows no more than 65,536 calls at once; this test needs " depth
#else
#define SKIP_PAST_TSAN_CALLS(depth) static_cast<void>(0)
#endif

// AddressSanitizer clears its marks as an error unwinds, but not with over 64
// MiB of stack in use, and then takes the unwinder's own writes for faults.
#ifdef __SANITIZE_ADDRESS__
#define SKIP_PAST_ASAN_STACK(used, smaller)                                                                    \
  GTEST_SKIP() << "AddressSanitizer reports falsely once an error is thrown with over 64 MiB of stack in use " \
                  "(github.com/google/sanitizers/issues/189); this test has " used " in use, and " smaller " stays under it"
#else
#define SKIP_PAST_ASAN_STACK(used, smaller) static_cast<void>(0)
#endif

// Every result on its line, then what went wrong, if anything did. Dates are
// read at 2026-12-16T12:00:00Z, in the zone gojq's own tests run in unless
// another is given.
std::string run(const std::string& filter, const std::string& input = "null", const testing::FakeZone& zone = {}, const JqLimits& limits = roomy) {
  std::string out;
  const testing::FakeWall wall;
  const testing::FakeVariables variables;
  ThreadStack stack;
  const Surroundings surroundings{wall, zone, variables, stack, [] { return roomy; }};
  try {
    Jq(filter, limits, stack)
        .run(
            json(input), surroundings, [](std::string_view text) { ADD_FAILURE() << "on the error stream: " << text; },
            [&out](const dannan::json::value& v) { out += jq_line(v, false); });
  } catch (const JqError& error) {
    out += std::string("! ") + error.what();
  }
  return out;
}

// A run by all it does: the results, what went to the error stream, and the
// status it ended with, 1 for a failure, whose message is then on that stream.
struct Ending {
  std::string printed;
  std::string complained;
  int status = 0;
  bool operator==(const Ending&) const = default;
};
void PrintTo(const Ending& ending, std::ostream* out) {
  *out << "printed " << ::testing::PrintToString(ending.printed) << ", complained " << ::testing::PrintToString(ending.complained) << ", status "
       << ending.status;
}

Ending ending(const std::string& filter, const std::string& input = "null") {
  const JqLimits& limits = roomy;
  Ending out;
  const testing::FakeWall wall;
  const testing::FakeZone zone;
  testing::FakeVariables variables;
  variables.set = {{"HOME", "/home/ada"}, {"EMPTY", ""}, {"PAIR", "a=b"}};
  ThreadStack stack;
  const Surroundings surroundings{wall, zone, variables, stack, [] { return roomy; }};
  try {
    Jq(filter, limits, stack)
        .run(
            json(input), surroundings, [&out](std::string_view text) { out.complained += text; },
            [&out](const dannan::json::value& v) { out.printed += jq_line(v, false); });
  } catch (const JqError& error) {
    out.complained += std::string("! ") + error.what();
    out.status = 1;
  } catch (const JqHalted& halted) {
    out.status = halted.status;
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
      {"@html", R"("<a href='x'>&\"")", "&lt;a href=&apos;x&apos;&gt;&amp;&quot;\n"},
      {"@uri", "\"a b/\u00e9~\"", "a%20b%2F%C3%A9~\n"},
      {"@sh", R"(["it's",1])", "'it'\\''s' 1\n"},
      {"@base64", R"("a")", "YQ==\n"},
      {"@base64", R"("ab")", "YWI=\n"},
      {"@base64", R"("abc")", "YWJj\n"},
      {"@base64", R"("")", "\n"},
      {R"(@uri "q=\(.)&x")", R"("a&b")", "q=a%26b&x\n"},
      // Made by addition, so the last filter's results change slowest.
      {R"j("\(1,2)-\(3,4)")j", "null", "1-3\n2-3\n1-4\n2-4\n"},
  });
}

// gojq's formats (func.go, funcFormat to funcToBase64d), row for row as its
// cli/test.yaml has them, then what its source says beside them.
TEST(CliJq, FormatsAsGojqHasThem) {
  expect({
      {R"j(format("html","uri","csv","tsv","sh","base64"))j", "[1,2,3]", "[1,2,3]\n%5B1%2C2%2C3%5D\n1,2,3\n1\t2\t3\n1 2 3\nWzEsMiwzXQ==\n"},
      {R"j(format("t"))j", "null", "! format not defined: @t"},
      {"@text", "null", "null\n"},
      {"@json", R"({"a":42})", "{\"a\":42}\n"},
      {R"j(@json "0\(.)1\(. + .)2\([2])3")j", "[1]", "0[1]1[1,1]2[2]3\n"},
      {"@html", R"j({"foo": "<div>&'\"</div>"})j", "{&quot;foo&quot;:&quot;&lt;div&gt;&amp;&apos;\\&quot;&lt;/div&gt;&quot;}\n"},
      {R"j(@html "x\(.)x\(.+.)x\("<>")x")j", R"(["<>"])", "x[&quot;&lt;&gt;&quot;]x[&quot;&lt;&gt;&quot;,&quot;&lt;&gt;&quot;]x&lt;&gt;x\n"},
      {"@uri", R"j([1, {"foo": "<div>&'\"()+</div>"}])j", "%5B1%2C%7B%22foo%22%3A%22%3Cdiv%3E%26%27%5C%22%28%29%2B%3C%2Fdiv%3E%22%7D%5D\n"},
      {R"j(@uri "q=\(.)&q=\(. + .)")j", R"(["<>", "{&}"])",
       "q=%5B%22%3C%3E%22%2C%22%7B%26%7D%22%5D&q=%5B%22%3C%3E%22%2C%22%7B%26%7D%22%2C%22%3C%3E%22%2C%22%7B%26%7D%22%5D\n"},
      {"@urid", R"j("%5B1%2C%7B%22foo%22%3A%22%3Cdiv%3E%26%27%5C%22%28%29%2B%3C%2Fdiv%3E%22%7D%5D")j", "[1,{\"foo\":\"<div>&'\\\"()+</div>\"}]\n"},
      {"@urid", R"("%5B1%2C%")", "! @urid cannot be applied to \"%5B1%2C%\": invalid URL escape \"%\""},
      {"@csv", R"j([1, "foo", null, "foo,\n\"bar\"\tbaz\u0000\\0"])j", "1,\"foo\",,\"foo,\n\"\"bar\"\"\tbaz\\0\\0\"\n"},
      {R"j(@csv "\(.),\(. + .),\([nan])")j", R"([1, "foo", null, 2])", "1,\"foo\",,2,1,\"foo\",,2,1,\"foo\",,2,\n"},
      {"@csv", "null", "! @csv cannot be applied to: null"},
      {"@csv", R"([1, "foo", null, {"foo":1}])", "! @csv cannot format an array including: object ({\"foo\":1})"},
      {"@tsv", R"j([1, "foo", null, "foo,\n\"bar\"\tbaz\u0000\\0"])j", "1\tfoo\t\tfoo,\\n\"bar\"\\tbaz\\0\\\\0\n"},
      {R"j(@tsv "\(.),\(. + .),\([nan])")j", R"([1, "foo", null, 2])", "1\tfoo\t\t2,1\tfoo\t\t2\t1\tfoo\t\t2,\n"},
      {"@tsv", "0", "! @tsv cannot be applied to: number (0)"},
      {"@tsv", R"([1, "foo", null, ["foo"]])", "! @tsv cannot format an array including: array ([\"foo\"])"},
      {"@sh", "null", "null\n"},
      {"@sh", "true", "true\n"},
      {"@sh", R"j([1, "f'o'o\u0000\\0", null, false])j", "1 'f'\\''o'\\''o\\0\\0' null false\n"},
      {"@sh", R"([{"foo": "<>"}])", "! @sh cannot format an array including: object ({\"foo\":\"<>\"})"},
      {"@base64", R"({"foo":"bar"})", "eyJmb28iOiJiYXIifQ==\n"},
      {R"j(@base64 "\(.),\(. + .),\(. + . + .)")j", "[1,2]", "WzEsMl0=,WzEsMiwxLDJd,WzEsMiwxLDIsMSwyXQ==\n"},
      {"@base64d", R"("eyJmb28iOiJiYXIifQ==")", "{\"foo\":\"bar\"}\n"},
      {"@base64d", R"("eyJmb28iOiJiYXIifQ")", "{\"foo\":\"bar\"}\n"},
      {"@base64d", R"("eyJmb28iOiJiYXIifQ=x=y")", "{\"foo\":\"bar\"}\n"},
      {"@base64d", R"(":")", "! @base64d cannot be applied to \":\": illegal base64 data at input byte 0"},
      {"@foo", "null", "! format not defined: @foo"},
      {"@0", "null", "! format not defined: @0"},
      {R"j(@foo?, @bar"\(0)"?, 1)j", "null", "1\n"},
  });
  expect({
      {"@base32", "null", "! format not defined: @base32"},
      {R"(@foo "as it is")", "null", "as it is\n"},
      {R"j(format(""))j", "null", "! format not defined: @"},
      {"format(1)", "null", "! format cannot be applied to: number (1)"},
      {R"j(format("text","json","urid","base64d"))j", R"("YQ")", "YQ\n\"YQ\"\nYQ\na\n"},
      {R"j(@urid "q=\(.)")j", R"("a+b%2b%C3%a9")", "q=a+b+\u00e9\n"},
      {"@urid", R"("a%zzz")", "! @urid cannot be applied to \"a%zzz\": invalid URL escape \"%zz\""},
      {"@urid", R"("%4")", "! @urid cannot be applied to \"%4\": invalid URL escape \"%4\""},
      // The plus is written %2B before the text is read.
      {"@urid", R"("%+a")", "! @urid cannot be applied to \"%+a\": invalid URL escape \"%%2\""},
      // A line's end is passed over; a space is not.
      {"@base64d", R"("YW\r\nJj\n")", "abc\n"},
      {"@base64d", R"("YW Jj")", "! @base64d cannot be applied to \"YW Jj\": illegal base64 data at input byte 2"},
      {"@base64d", R"("YWJjZ")", "! @base64d cannot be applied to \"YWJjZ\": illegal base64 data at input byte 4"},
      {"@base64d", R"("Y-_j")", "! @base64d cannot be applied to \"Y-_j\": illegal base64 data at input byte 1"},
      // Bits past the last byte are let be.
      {"@base64d", R"("YR")", "a\n"},
      {"@base64d", R"("")", "\n"},
      {R"j(try @base64d catch "caught")j", R"("*")", "caught\n"},
  });
}

// What @base64d and @urid make need not be UTF-8. A string holds it as it is,
// and each byte that begins no character is U+FFFD wherever characters are
// counted or JSON is written, as Go reads it.
TEST(CliJq, TextThatIsNotUtf8) {
  expect({
      {"@base64d", R"("/w==")", "\xff\n"},
      {"@urid", R"("%ff")", "\xff\n"},
      {"[@base64d]", R"("/w==")", "[\"\\ufffd\"]\n"},
      {"@base64d | {(.): 1}", R"("Yf9i")", "{\"a\\ufffdb\":1}\n"},
      {"@base64d | length, explode, (.[1:2] | @base64), (tojson | length)", R"("Yf9i")", "3\n[97,65533,98]\n/w==\n10\n"},
      {R"j(@base64d | match("b").offset, indices("b"), (. / "" | length))j", R"("Yf9i")", "2\n[2]\n3\n"},
      {R"j(@base64d | "\"\(.)\"" | fromjson | explode)j", R"("Yf9i")", "[97,65533,98]\n"},
      // A character cut short, one that begins in its middle, a surrogate.
      {"@base64d | length, explode", R"("4oI=")", "2\n[65533,65533]\n"},
      {"@base64d | length, explode, (.[0:1] | @base64)", R"("gGE=")", "2\n[65533,97]\ngA==\n"},
      {"@base64d | length", R"("7aCA")", "3\n"},
      {"@base64d | error", R"("/w==")", "! error: \xff"},
      {"@base64d | .a", R"("/w==")", "! expected an object but got: string (\"\\ufffd\")"},
      {"[.]", R"("\u007f\u00e9")", "[\"\\u007f\u00e9\"]\n"},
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

// The language beyond the first subset (TODO/2026-12-22-jq.md, step 1), as
// gojq v0.12.20, the jq gh runs, gives it.
TEST(CliJq, DefinitionsReductionsLabelsAndPatterns) {
  expect({
      // def: filter parameters are closures run where they are used, on the
      // input there; $parameters bind each value; scope is where it is written.
      {"def f: . + 1; 3 | f", "null", "4\n"},
      {"def f: 1; f", "null", "1\n"},
      {"def f(g): [g, g]; f(.a)", R"({"a":1})", "[1,1]\n"},
      {"def f($a; $b): $a + $b; f(1; 2)", "null", "3\n"},
      {"def f($a): $a * 10; f(1, 2)", "null", "10\n20\n"},
      {"def f($a): a + $a; f(.b)", R"({"b":3})", "6\n"},
      {"def f(g): 10 | g; 1 | f(. + 1)", "null", "11\n"},
      {"def f(x): x | x; 2 | f(. * 3)", "null", "18\n"},
      {"def fac: if . <= 1 then 1 else . * (. - 1 | fac) end; 5 | fac", "null", "120\n"},
      {"1 as $x | def f: $x; 2 as $x | f", "null", "1\n"},
      {"def length: 7; [1] | length", "null", "7\n"},
      {"def f: def g: 3; g * 2; f", "null", "6\n"},
      {"def f: 1; def f(a): 2; [f, f(0)]", "null", "[1,2]\n"},
      {"def f: 1; def g: f; def f: 2; [f, g]", "null", "[2,1]\n"},
      {"def r(f): def r2: ., (f | r2); r2; [limit(3; 1 | r(. * 2))]", "null", "[1,2,4]\n"},
      {"[.[] | def d: . * 2; d]", "[1,2]", "[2,4]\n"},
      // A definition that calls itself is bounded, and refused cleanly past
      // the bound, never by the stack (TODO/2026-12-22-jq.md, "Limits").
      {"def f($n): if $n == 0 then 0 else f($n - 1) + 1 end; f(999)", "null", "999\n"},
      {"def f: f; f", "null", "! a definition called past 10000 levels (see jq.max_calls in `ilm config`)"},
      // reduce and foreach.
      {"reduce .[] as $x (0; . + $x)", "[1,2,3]", "6\n"},
      {"reduce .[] as [$a, $b] (0; . + $a * $b)", "[[1,2],[3,4]]", "14\n"},
      {"reduce empty as $x (5; . + 1)", "null", "5\n"},
      {"reduce range(4) as $x ([]; . + [$x * 2])", "null", "[0,2,4,6]\n"},
      {"[foreach .[] as $x (0; . + $x)]", "[1,2,3]", "[1,3,6]\n"},
      {"[foreach .[] as $x (0; . + $x; [$x, .])]", "[1,2]", "[[1,1],[2,3]]\n"},
      {"[foreach range(5) as $x (0; . + 1; select(. % 2 == 0))]", "null", "[2,4]\n"},
      {"[foreach .[] as {a: $a} (0; . + $a)]", R"([{"a":1},{"a":2}])", "[1,3]\n"},
      // label and break: break stops the label's filter, and nothing outside it.
      {"[label $out | .[] | if . > 2 then ., break $out else . end]", "[1,2,3,4]", "[1,2,3]\n"},
      {"[label $f | range(10) | ., (select(. == 2) | break $f)]", "null", "[0,1,2]\n"},
      {"[(label $f | 1, break $f), 2]", "null", "[1,2]\n"},
      {"[label $a | label $b | 1, break $a, 2]", "null", "[1]\n"},
      // Taking a value apart, and ?// alternatives (each binds every variable
      // of every pattern, null where its own pattern has none).
      {". as [$a, $b] | $a + $b", "[1,2]", "3\n"},
      {". as [$a] | $a", "[]", "\n"},
      {". as {a: $x, b: [$y]} | [$x, $y]", R"({"a":1,"b":[2]})", "[1,2]\n"},
      {". as {$a} | $a", R"({"a":5})", "5\n"},
      {". as {$a, b: [$c]} | [$a, $c]", R"({"a":1,"b":[2]})", "[1,2]\n"},
      {R"(. as {"b c": $x} | $x)", R"({"b c":3})", "3\n"},
      {". as {(.k): $v} | $v", R"({"k":"z","z":8})", "8\n"},
      {". as [$a, [$b]] | {a: $a, b: $b}", "[1,[2]]", "{\"a\":1,\"b\":2}\n"},
      {".[] as [$a] ?// $a | $a", "[[1],2]", "1\n2\n"},
      {".[] as [$a] ?// $b | [$a, $b]", "[[1],2]", "[1,null]\n[null,2]\n"},
      {". as [$a] ?// $a | $a", "[[3]]", "[3]\n"},
      // Objects: shorthands, keys from strings with filters, keywords as keys,
      // and a value that is a pipe.
      {"1 as $x | {$x}", "null", "{\"x\":1}\n"},
      {"{a}", R"({"a":1,"b":2})", "{\"a\":1}\n"},
      {R"({"x"})", R"({"x":3})", "{\"x\":3}\n"},
      {R"jq({"a\(1)": 2})jq", "null", "{\"a1\":2}\n"},
      {"{(.k): 1}", R"({"k":"z"})", "{\"z\":1}\n"},
      {"{a: 1 | . + 1}", "null", "{\"a\":2}\n"},
      {"{if: 1, end: 2, reduce: 3}", "null", "{\"end\":2,\"if\":1,\"reduce\":3}\n"},
      // Comments run to the end of their line.
      {"1 # one\n+ 1", "null", "2\n"},
  });
}

// Paths, and assignment through them (TODO/2026-12-22-jq.md, step 2), as
// gojq v0.12.20 gives them.
TEST(CliJq, PathsAndAssignment) {
  expect({
      {"path(.a[0].b)", "null", "[\"a\",0,\"b\"]\n"},
      {"[path(..)]", R"({"a":1})", "[[],[\"a\"]]\n"},
      {"path(.a[1:2])", "null", "[\"a\",{\"end\":2,\"start\":1}]\n"},
      {"[path(.a, .b?, .[\"c\"])]", "{}", "[[\"a\"],[\"b\"],[\"c\"]]\n"},
      {"path(.a | select(.b == 1))", R"({"a":{"b":1}})", "[\"a\"]\n"},
      {"[path(if .a then .b else .c end)]", R"({"a":true})", "[[\"b\"]]\n"},
      {"path(first(.a, .b))", "null", "[\"a\"]\n"},
      {"path(.a // .b)", R"({"b":1})", "[\"b\"]\n"},
      {"path(getpath([\"a\", \"b\"]))", "null", "[\"a\",\"b\"]\n"},
      {"[paths]", R"({"a":[1]})", "[[\"a\"],[\"a\",0]]\n"},
      {"[paths(type == \"number\")]", R"({"a":[1]})", "[[\"a\",0]]\n"},
      {"path(1)", "null", "! invalid path against: number (1)"},
      {"path(.a | tostring)", R"({"a":1})", "! invalid path against: string (\"1\")"},
      {"getpath([\"a\", \"b\"])", R"({"a":{"b":1}})", "1\n"},
      {"getpath([\"x\", \"y\"])", "{}", "\n"},
      {"setpath([\"a\", 1]; 5)", "null", "{\"a\":[null,5]}\n"},
      {"delpaths([[\"a\"], [\"b\", 0]])", R"({"a":1,"b":[1,2]})", "{\"b\":[2]}\n"},
      {"del(.a, .b)", R"({"a":1,"b":2,"c":3})", "{\"c\":3}\n"},
      {"del(.[1, 2])", "[1,2,3,4]", "[1,4]\n"},
      {"del(.. | select(. == null))", R"([1,null,{"a":null}])", "[1,{}]\n"},
      {"pick(.a.b)", R"({"a":{"b":1,"c":2},"d":3})", "{\"a\":{\"b\":1}}\n"},
      {"[tostream]", R"({"a":[1,2]})", "[[[\"a\",0],1],[[\"a\",1],2],[[\"a\",1]],[[\"a\"]]]\n"},
      {"fromstream(tostream)", R"({"a":[1,{"b":2}]})", "{\"a\":[1,{\"b\":2}]}\n"},
      {"[1 | truncate_stream([[0], 1], [[1, 0], 2], [[1, 0]], [[1]])]", "null", "[[[0],2],[[0]]]\n"},
      // Assignment: `=` sets each path to each value of its right side, which
      // runs on the input; `|=` runs its right side on each path's value.
      {".a = 1", R"({"a":0})", "{\"a\":1}\n"},
      {".a = (1, 2)", "{}", "{\"a\":1}\n{\"a\":2}\n"},
      {"(.a, .b) = 1", "{}", "{\"a\":1,\"b\":1}\n"},
      {".a = .b", R"({"b":2})", "{\"a\":2,\"b\":2}\n"},
      {".a |= . + 1", R"({"a":1})", "{\"a\":2}\n"},
      {".[] |= . * 2", "[1,2]", "[2,4]\n"},
      {".a |= (1, 2)", "{}", "{\"a\":1}\n"},
      {".[] += 1", "[1,2]", "[2,3]\n"},
      {".a += .b", R"({"a":1,"b":2})", "{\"a\":3,\"b\":2}\n"},
      {".a -= 1 | .b *= 2 | .c /= 2 | .d %= 2", R"({"a":1,"b":2,"c":3,"d":5})", "{\"a\":0,\"b\":4,\"c\":1.5,\"d\":1}\n"},
      {".a //= 3", "{}", "{\"a\":3}\n"},
      {".a //= 3", R"({"a":1})", "{\"a\":1}\n"},
      {".a[1:3] = [\"x\"]", R"({"a":[1,2,3,4]})", "{\"a\":[1,\"x\",4]}\n"},
      {".[-1] = 5", "[1,2]", "[1,5]\n"},
      {".a.b.c = 1", "null", "{\"a\":{\"b\":{\"c\":1}}}\n"},
      {".a = 1 | .a", "null", "1\n"},
      {"[.[] | .x = 1]", "[{},{}]", "[{\"x\":1},{\"x\":1}]\n"},
      {".[536870912] = 1", "null", "! array index too large: 536870912"},
  });
}

// gojq v0.12.20's remaining builtins, at their arity (TODO/2026-12-22-jq.md,
// step 3): the C library's mathematics, the loops, search, the SQL-like ones
// and the strings'.
TEST(CliJq, TheRemainingBuiltins) {
  expect({
      {"[16 | sqrt], [27 | cbrt], [8 | log2], [100 | log10], [3 | exp2], [1 | exp10]", "null", "[4]\n[3]\n[3]\n[2]\n[8]\n[10]\n"},
      {"[0 | sin, cos, tan, asin, atan, sinh, cosh, tanh, asinh, atanh, erf, erfc, expm1, log1p, exp]", "null", "[0,1,0,0,0,0,1,0,0,0,0,1,0,0,1]\n"},
      {"[1 | acos, acosh, log, lgamma, gamma, j1 * 0], [0 | j0, j1]", "null", "[0,0,0,0,0,0]\n[1,0]\n"},
      {"[-1.5 | fabs, trunc, abs], [2.5 | rint, nearbyint], [1.5 | trunc]", "null", "[1.5,-1,1.5]\n[2,2]\n[1]\n"},
      {"[-5 | abs], [5 | tgamma], [8 | frexp, logb, significand], [3.5 | modf]", "null", "[5]\n[24]\n[[0.5,4],3,1]\n[[0.5,3]]\n"},
      {"[pow(2; 10), atan2(0; 1), copysign(1; -2), drem(10; 3), remainder(10; 4), fdim(5; 3), fmax(1; 2), fmin(1; 2), fmod(7; 3), hypot(3; 4)]", "null",
       "[1024,0,-1,1,2,2,2,1,1,5]\n"},
      {"[ldexp(3; 2), scalb(3; 2), scalbln(3; 2), fma(2; 3; 4), jn(0; 0), (nextafter(1; 2) > 1), (nexttoward(1; 0) < 1), (yn(1; 1) < 0)]", "null",
       "[12,12,12,10,1,true,true,true]\n"},
      {"[1 | y0, y1 | . < 1]", "null", "[true,true]\n"},
      {"[nan], [nan | isnan], [1 | isnan], [infinite > 1e308], [infinite, -infinite, 1 | isinfinite]", "null",
       "[null]\n[true]\n[false]\n[true]\n[true,true,false]\n"},
      {"[1 | isfinite], [infinite | isfinite], [0, 1, infinite | isnormal]", "null", "[true]\n[false]\n[false,true,false]\n"},
      {"[.[] | finites], [.[] | normals]", "[1,0]", "[1,0]\n[1]\n"},
      {"\"a\" | sqrt", "null", "! sqrt cannot be applied to: string (\"a\")"},
      {"\"a\" | abs", "null", "! cannot negate: string (\"a\")"},
      // The loops, which run as loops, so a long one is no deeper.
      {"[recurse(if . < 8 then . * 2 else empty end)]", "2", "[2,4,8]\n"},
      {"[recurse(. * 2; . < 10)]", "2", "[2,4,8]\n"},
      {"[while(. < 8; . * 2)]", "1", "[1,2,4]\n"},
      {"until(. > 8; . * 2)", "1", "16\n"},
      {"[limit(3; repeat(. * 2))]", "1", "[1,2,4]\n"},
      {"[limit(1; 0 | until(. == 100000; . + 1))]", "null", "[100000]\n"},
      {"[while(. < 100000; . + 1)] | length", "0", "100000\n"},
      {"last(range(100000))", "null", "99999\n"},
      {"[skip(2; 1, 2, 3)], [nth(1; 1, 2, 3)], [nth(5; 1, 2)], [last(1, 2, 3)], [last(empty)]", "null", "[3]\n[2]\n[]\n[3]\n[]\n"},
      {"nth(1)", "[1,2,3]", "2\n"},
      {"try skip(-1; 1) catch \"refused\", try nth(-1; 1) catch \"refused\"", "null", "refused\nrefused\n"},
      {"isempty(empty), isempty(1, error(\"x\"))", "null", "true\nfalse\n"},
      {"all(.[]; . > 0), any(.[]; . > 1), all(.[]; . > 1), any(.[]; . > 2)", "[1,2]", "true\ntrue\nfalse\nfalse\n"},
      {"walk(if type == \"number\" then . + 1 else . end)", R"([1,{"a":2}])", "[2,{\"a\":3}]\n"},
      {"[combinations]", "[[1,2],[3,4]]", "[[1,3],[1,4],[2,3],[2,4]]\n"},
      {"[combinations(2)]", "[0,1]", "[[0,0],[0,1],[1,0],[1,1]]\n"},
      {"transpose", "[[1],[2,3]]", "[[1,2],[null,3]]\n"},
      // Search.
      {"bsearch(0), bsearch(2), bsearch(4)", "[1,2,3]", "-1\n1\n-4\n"},
      {"index(\", \"), rindex(\", \"), indices(\", \")", R"("a,b, cd, efg")", "3\n7\n[3,7]\n"},
      {"indices(1), indices([1,2]), index(1), rindex(1)", "[0,1,2,1,3,1,2]", "[1,3,5]\n[1,5]\n1\n5\n"},
      {"index(\"é\")", "\"aé\"", "1\n"},
      // The SQL-like ones.
      {"IN(1, 2), IN(3)", "2", "true\nfalse\n"},
      {"IN(.[]; 2, 3), IN(.[]; 5)", "[1,2]", "true\nfalse\n"},
      {"INDEX(.id)", R"([{"id":"a"},{"id":"b"}])", "{\"a\":{\"id\":\"a\"},\"b\":{\"id\":\"b\"}}\n"},
      {"INDEX(.[]; .id)", R"([{"id":"a"}])", "{\"a\":{\"id\":\"a\"}}\n"},
      {"JOIN({\"a\": 1}; .)", R"(["a","b"])", "[[\"a\",1],[\"b\",null]]\n"},
      {"[JOIN({\"a\": 1}; .[]; .)], [JOIN({\"a\": \"1\"}; .[]; .; add)]", R"(["a"])", "[[\"a\",1]]\n[\"a1\"]\n"},
      // The strings'.
      {"utf8bytelength", "\"aé\"", "3\n"},
      {"1 | utf8bytelength", "null", "! utf8bytelength cannot be applied to: number (1)"},
      {"explode, (explode | implode)", "\"aé\"", "[97,233]\naé\n"},
      {"trimstr(\"x\")", R"("xax")", "a\n"},
      {"[.[] | toboolean]", R"(["true","false",true])", "[true,false,true]\n"},
  });
}

// Step 4 (TODO/2026-12-22-jq.md): regular expressions as gojq v0.12.20 has
// them, Go's RE2 syntax by a Pike VM. The first rows are gojq's own tests
// (cli/test.yaml), output for output; then RE2's syntax as Go reads it, its
// refusals with Go's words, gojq's flags (g, i and m, which is Go's s; any
// other refused), offsets and lengths in code points, the empty matches gojq
// adds after a match, and a pattern a backtracking engine would never finish.
// What ignores case waits for Dannan's folding: CaseIgnoredAsGojqTestsIt.
TEST(CliJq, RegularExpressions) {
  expect({
      // gojq: match function.
      // gojq's rows (cli/test.yaml) with the i flag taken out; the rows
      // themselves wait for Dannan's fold_case (CaseIgnoredAsGojqTestsIt).
      {R"j([match("bcd")], [match("☆★"; "g")], (("","g") as $flag | [match("bcd"; $flag)]), [match("ABC.?D.?E"; "mg")], [match("A(?<bar>B(C)(.?D))(?<foo>.?E)")], [match("b(?<foo>c)(d)"; "gm")], [match("bc(c(.*))?d")])j",
       R"j("abcde☆★abcde☆★ABCDE☆ABC\nD\nE")j",
       R"j([{"captures":[],"length":3,"offset":1,"string":"bcd"}]
[{"captures":[],"length":2,"offset":5,"string":"☆★"},{"captures":[],"length":2,"offset":12,"string":"☆★"}]
[{"captures":[],"length":3,"offset":1,"string":"bcd"}]
[{"captures":[],"length":3,"offset":1,"string":"bcd"},{"captures":[],"length":3,"offset":8,"string":"bcd"}]
[{"captures":[],"length":5,"offset":14,"string":"ABCDE"},{"captures":[],"length":7,"offset":20,"string":"ABC\nD\nE"}]
[{"captures":[{"length":3,"name":"bar","offset":15,"string":"BCD"},{"length":1,"name":null,"offset":16,"string":"C"},{"length":1,"name":null,"offset":17,"string":"D"},{"length":1,"name":"foo","offset":18,"string":"E"}],"length":5,"offset":14,"string":"ABCDE"}]
[{"captures":[{"length":1,"name":"foo","offset":2,"string":"c"},{"length":1,"name":null,"offset":3,"string":"d"}],"length":3,"offset":1,"string":"bcd"},{"captures":[{"length":1,"name":"foo","offset":9,"string":"c"},{"length":1,"name":null,"offset":10,"string":"d"}],"length":3,"offset":8,"string":"bcd"}]
[{"captures":[{"length":0,"name":null,"offset":-1,"string":null},{"length":0,"name":null,"offset":-1,"string":null}],"length":3,"offset":1,"string":"bcd"}]
)j"},
      {R"j([test("xyz"), test("bcd"), test("efg"), test("☆★")])j", R"j("abcde☆★abcde☆★ABCDEFG")j", "[false,true,false,true]\n"},
      {R"j(capture("bcd"), capture("b(?<foo>c.?(?<bar>d..))"), [capture("(?<a>b(?<foo>c).?(?<bar>d..))"; "gm")])j", R"j("abcdeABCDEabcde")j",
       R"j({}
{"bar":"deA","foo":"cdeA"}
[{"a":"bcdeA","bar":"deA","foo":"c"}]
)j"},
      {R"j([match(["bcd"])], [match(["bcd", "g"])], [test(["bcD"]), test(["bcD", null])], capture(["b(?<foo>c)"]), [capture(["(?<foo>b)c", "g"])])j",
       R"j("abcdeABCDE")j",
       R"j([{"captures":[],"length":3,"offset":1,"string":"bcd"}]
[{"captures":[],"length":3,"offset":1,"string":"bcd"}]
[false,false]
{"foo":"c"}
[{"foo":"b"}]
)j"},
      {R"j(scan("abc"), scan("(b(c*)(d*))"))j", R"j("abcdeABCCDDEabcce")j",
       R"j(abc
abc
["bcd","c","d"]
["bcc","cc",""]
)j"},
      {R"j(split("a"), split("a+"), split("a+"; ""), split(""; ""))j", R"j("abaacaAad")j",
       R"j(["","b","","c","A","d"]
["abaacaAad"]
["","b","c","A","d"]
["","a","b","a","a","c","a","A","a","d",""]
)j"},
      {R"j([splits("a")], [splits("a+")], [splits("a+"; "")], [splits(""; "")])j", R"j("abaacaAad")j",
       R"j(["","b","","c","A","d"]
["","b","c","A","d"]
["","b","c","A","d"]
["","a","b","a","a","c","a","A","a","d",""]
)j"},
      {R"j(sub("a"; "b"), sub("aaa"; "b"), sub("a"; "b","c"), sub("a(?<a>.)"; "\(.a)b\(.a)"; "g"), sub("(?<foo>★)"; "\(.foo)☆\(.foo)"), sub("^"; "b"), sub("a"; empty))j",
       R"j("abc☆★☆ABC")j",
       R"j(bbc☆★☆ABC
abc☆★☆ABC
bbc☆★☆ABC
cbc☆★☆ABC
bbbc☆★☆ABC
abc☆★☆★☆ABC
babc☆★☆ABC
abc☆★☆ABC
)j"},
      {R"j(gsub("a"; "b"), gsub("a.c"; "b"), gsub("a"; "b","c"), gsub("a(?<a>..)"; "\(.a+.a)"), gsub("(?<foo>★)"; "\(.foo)☆\(.foo)"), gsub("^"; "a"), gsub("a"; empty))j",
       R"j("abcABC☆★☆ABCabc")j",
       R"j(bbcABC☆★☆ABCbbc
bABC☆★☆ABCb
bbcABC☆★☆ABCbbc
cbcABC☆★☆ABCcbc
bcbcABC☆★☆ABCbcbc
abcABC☆★☆★☆ABCabc
aabcABC☆★☆ABCabc
abcABC☆★☆ABCabc
)j"},
      {R"j([scan("(x)?a*")], [match("(a|)"; "g") | [.offset, .captures[0].offset]], [scan("[^a]*")])j", R"j("1a-A")j",
       R"j([[null],[null],[null],[null],[null]]
[[0,0],[1,1],[2,2],[3,3],[4,4]]
["1","","-A",""]
)j"},
      {R"j(match("x"; "g"))j", "{}", R"j(! match("x"; "g") cannot be applied to: object ({}))j"},
      {R"j(match("x"; "a"))j", R"j("")j", R"j(! unsupported regular expression flag: "a")j"},
      {R"j(match("["; "g"))j", R"j("")j", "! invalid regular expression \"[\": error parsing regexp: missing closing ]: `[`"},
      // gojq: test, capture, the array argument, scan.
      // gojq: split/2, splits, sub, gsub.
      // gojq: the empty matches, with assertions, captures and multibyte text.
      {R"j([match("a*"; "g").offset], [scan("[a-z]*")], gsub("[0-9]*"; "#"), split("-*"; ""), [splits("\\s*")])j", R"j("a1b-c d")j",
       R"j([0,1,2,3,4,5,6,7]
["a","","b","","c","","d",""]
#a##b#-#c# #d#
["","a","1","b","","c"," ","d",""]
["","a","1","b","-","c","","d",""]
)j"},
      {R"j(gsub("(?m)^a*"; "#"), gsub("\\ba*"; "#"), gsub("(^|-)a*"; "#"), gsub("[a-z]*\\b"; "#"))j", R"j("a-a b")j",
       R"j(#-a b
##-## #b#
## b
##-## ##
)j"},
      {R"j([scan("[☆★]*")], [match("[☆★]*"; "g").offset], gsub("[☆★]*"; "#"))j", R"j("☆★1☆★")j", R"j(["☆★","","☆★",""]
[0,2,3,5]
##1##
)j"},
      // RE2's syntax, as Go reads it.
      {R"j([match("(?P<y>\\d+)-(\\d+)").captures[] | .name])j", R"j("2026-12")j", "[\"y\",null]\n"},
      {R"j([scan("\\w+")], [scan("[[:upper:]]+")], [scan("[[:^alpha:]]")])j", R"j("ab c_dé BC1")j", R"j(["ab","c_d","BC1"]
["BC"]
[" ","_","é"," ","1"]
)j"},
      {R"j(test("^a.c$"), test("^a.c$"; "m"), [scan("(?m)^\\w")])j", R"j("a\nc")j", "false\ntrue\n[\"a\",\"c\"]\n"},
      {R"j([scan("a{2,3}")], [scan("a+?")], match("a|ab").string, [match("(a+)(b)?").captures[].string])j", R"j("aaaaaaa")j",
       R"j(["aaa","aaa"]
["a","a","a","a","a","a","a"]
a
["aaaaaaa",null]
)j"},
      {R"j([scan("\\Qa.b\\E")], [scan("[^\\x00-\\x7f]")], test("\\x{e9}"), [scan("\\bfoo\\b")], [scan("\\A.|.\\z")])j", R"j("a.b axb é☆ foo foobar foo")j",
       R"j(["a.b"]
["é","☆"]
true
["foo","foo"]
["a","o"]
)j"},
      {R"j([scan("(?s:a.)b"), scan("(?U)a+"), scan("[-a-c]+")])j", R"j("AbAB aa-b")j", R"j(["a-b","a","a","b","aa-b"]
)j"},
      // Its refusals, with Go's words, the flags gojq put before the pattern
      // shown in it, quoted as Go's %q quotes.
      {R"j(test("(a"))j", R"j("")j", "! invalid regular expression \"(a\": error parsing regexp: missing closing ): `(a`"},
      {R"j(test("a)"))j", R"j("")j", "! invalid regular expression \"a)\": error parsing regexp: unexpected ): `a)`"},
      {R"j(test("*"))j", R"j("")j", "! invalid regular expression \"*\": error parsing regexp: missing argument to repetition operator: `*`"},
      {R"j(test("a**"))j", R"j("")j", "! invalid regular expression \"a**\": error parsing regexp: invalid nested repetition operator: `**`"},
      {R"j(test("(a)\\1"))j", R"j("")j", "! invalid regular expression \"(a)\\\\1\": error parsing regexp: invalid escape sequence: `\\1`"},
      {R"j(test("(?=a)"))j", R"j("")j", "! invalid regular expression \"(?=a)\": error parsing regexp: invalid or unsupported Perl syntax: `(?=`"},
      {R"j(test("a{1001}"))j", R"j("")j", "! invalid regular expression \"a{1001}\": error parsing regexp: invalid repeat count: `{1001}`"},
      {R"j(test("["; "i"))j", R"j("")j", "! invalid regular expression \"(?i)[\": error parsing regexp: missing closing ]: `[`"},
      {R"j(test("a"; "x"))j", R"j("")j", R"j(! unsupported regular expression flag: "x")j"},
      {R"j(test("a"; "gs"))j", R"j("")j", R"j(! unsupported regular expression flag: "gs")j"},
      {R"j(test(1))j", R"j("")j", R"j(! test(1; null) cannot be applied to: string (""))j"},
      // Linear in the input: patterns that make a backtracking engine take
      // time exponential in this length finish here.
      {R"j([range(100000) | "a"] | add | test("(a*)*b"), test("(a|aa)+$"), test("(x+x+)+y"))j", "null", "false\ntrue\nfalse\n"},
  });
}

// Step 4's Unicode (Go's regexp/syntax, which gojq inherits): \p and \P
// with Unicode's categories and scripts (Unicode 17.0.0, as Dannan's
// folding), and \d and \w ASCII only.
TEST(CliJq, RegularExpressionsByUnicode) {
  expect({
      {R"j([scan("\\p{Greek}+")], [scan("\\pL+")], [scan("\\PL")], [scan("\\p{Nd}")], [scan("\\d")])j", R"j("ab1 αβγ ü٣")j",
       R"j(["αβγ"]
["ab","αβγ","ü"]
["1"," "," ","٣"]
["1","٣"]
["1"]
)j"},
      {R"j([scan("[\\p{Lu}\\d]+")], [scan("[^\\p{L}\\s]")])j", R"j("AÉb 12 ☆")j", R"j(["AÉ","12"]
["1","2","☆"]
)j"},
      {R"j(test("\\p{Klingon}"))j", R"j("")j",
       "! invalid regular expression \"\\\\p{Klingon}\": error parsing regexp: invalid character class range: `\\p{Klingon}`"},
  });
}

// gojq's rows that ignore case, as cli/test.yaml has them, and Unicode's
// folding orbits as Go's (?i) folds them (σ, ς and Σ; k, K and the Kelvin
// sign). Folding is Dannan's encoding::fold_case, released in Dannan 0.16.0;
// Ilmarinen pins 0.14.2 (Tom, 2026-12-23: wait for it, no copy here). Enabled
// at that repin, never deleted.
TEST(CliJq, DISABLED_CaseIgnoredAsGojqTestsIt) {
  expect({
      {R"j([match("bcd")], [match("☆★"; "g")], (("","g","i","ig") as $flag | [match("bcd"; $flag)]), [match("ABC.?D.?E"; "mg")], [match("A(?<bar>B(C)(.?D))(?<foo>.?E)")], [match("b(?<foo>c)(d)"; "igm")], [match("bc(c(.*))?d")])j",
       R"j("abcde☆★abcde☆★ABCDE☆ABC\nD\nE")j",
       R"j([{"captures":[],"length":3,"offset":1,"string":"bcd"}]
[{"captures":[],"length":2,"offset":5,"string":"☆★"},{"captures":[],"length":2,"offset":12,"string":"☆★"}]
[{"captures":[],"length":3,"offset":1,"string":"bcd"}]
[{"captures":[],"length":3,"offset":1,"string":"bcd"},{"captures":[],"length":3,"offset":8,"string":"bcd"}]
[{"captures":[],"length":3,"offset":1,"string":"bcd"}]
[{"captures":[],"length":3,"offset":1,"string":"bcd"},{"captures":[],"length":3,"offset":8,"string":"bcd"},{"captures":[],"length":3,"offset":15,"string":"BCD"}]
[{"captures":[],"length":5,"offset":14,"string":"ABCDE"},{"captures":[],"length":7,"offset":20,"string":"ABC\nD\nE"}]
[{"captures":[{"length":3,"name":"bar","offset":15,"string":"BCD"},{"length":1,"name":null,"offset":16,"string":"C"},{"length":1,"name":null,"offset":17,"string":"D"},{"length":1,"name":"foo","offset":18,"string":"E"}],"length":5,"offset":14,"string":"ABCDE"}]
[{"captures":[{"length":1,"name":"foo","offset":2,"string":"c"},{"length":1,"name":null,"offset":3,"string":"d"}],"length":3,"offset":1,"string":"bcd"},{"captures":[{"length":1,"name":"foo","offset":9,"string":"c"},{"length":1,"name":null,"offset":10,"string":"d"}],"length":3,"offset":8,"string":"bcd"},{"captures":[{"length":1,"name":"foo","offset":16,"string":"C"},{"length":1,"name":null,"offset":17,"string":"D"}],"length":3,"offset":15,"string":"BCD"}]
[{"captures":[{"length":0,"name":null,"offset":-1,"string":null},{"length":0,"name":null,"offset":-1,"string":null}],"length":3,"offset":1,"string":"bcd"}]
)j"},
      {R"j([test("xyz"), test("bcd"), test("efg"), test("efg"; "i"), test("☆★")])j", R"j("abcde☆★abcde☆★ABCDEFG")j", "[false,true,false,true,true]\n"},
      {R"j(capture("bcd"), capture("b(?<foo>c.?(?<bar>d..))"), [capture("(?<a>b(?<foo>c).?(?<bar>d..))"; "gmi")])j", R"j("abcdeABCDEabcde")j",
       R"j({}
{"bar":"deA","foo":"cdeA"}
[{"a":"bcdeA","bar":"deA","foo":"c"},{"a":"BCDEa","bar":"DEa","foo":"C"}]
)j"},
      {R"j([match(["bcd"])], [match(["bcd", "gi"])], [test(["bcD"]), test(["bcD", "i"]), test(["bcD", null])], capture(["b(?<foo>c)"]), [capture(["(?<foo>b)c", "gi"])])j",
       R"j("abcdeABCDE")j",
       R"j([{"captures":[],"length":3,"offset":1,"string":"bcd"}]
[{"captures":[],"length":3,"offset":1,"string":"bcd"},{"captures":[],"length":3,"offset":6,"string":"BCD"}]
[false,true,false]
{"foo":"c"}
[{"foo":"b"},{"foo":"B"}]
)j"},
      {R"j(scan("abc"), scan("abc"; "i"), scan("(b(c*)(d*))"), scan("(b(c*)(d*))"; "i"))j", R"j("abcdeABCCDDEabcce")j",
       R"j(abc
abc
abc
ABC
abc
["bcd","c","d"]
["bcc","cc",""]
["bcd","c","d"]
["BCCDD","CC","DD"]
["bcc","cc",""]
)j"},
      {R"j(split("a"), split("a+"), split("a+"; ""), split("a+"; "i"), split(""; ""))j", R"j("abaacaAad")j",
       R"j(["","b","","c","A","d"]
["abaacaAad"]
["","b","c","A","d"]
["","b","c","d"]
["","a","b","a","a","c","a","A","a","d",""]
)j"},
      {R"j([splits("a")], [splits("a+")], [splits("a+"; "")], [splits("a+"; "i")], [splits(""; "")])j", R"j("abaacaAad")j",
       R"j(["","b","","c","A","d"]
["","b","c","A","d"]
["","b","c","A","d"]
["","b","c","d"]
["","a","b","a","a","c","a","A","a","d",""]
)j"},
      {R"j(sub("a"; "b"), sub("aaa"; "b"), sub("a"; "b","c"), sub("a(?<a>.)"; "\(.a)b\(.a)"; "ig"), sub("(?<foo>★)"; "\(.foo)☆\(.foo)"), sub("^"; "b"), sub("a"; empty))j",
       R"j("abc☆★☆ABC")j",
       R"j(bbc☆★☆ABC
abc☆★☆ABC
bbc☆★☆ABC
cbc☆★☆ABC
bbbc☆★☆BbBC
abc☆★☆★☆ABC
babc☆★☆ABC
abc☆★☆ABC
)j"},
      {R"j(gsub("a"; "b"), gsub("a.c"; "b"), gsub("a"; "b","c"), gsub("a(?<a>..)"; "\(.a+.a)"; "i"), gsub("(?<foo>★)"; "\(.foo)☆\(.foo)"), gsub("^"; "a"), gsub("a"; empty))j",
       R"j("abcABC☆★☆ABCabc")j",
       R"j(bbcABC☆★☆ABCbbc
bABC☆★☆ABCb
bbcABC☆★☆ABCbbc
cbcABC☆★☆ABCcbc
bcbcBCBC☆★☆BCBCbcbc
abcABC☆★☆★☆ABCabc
aabcABC☆★☆ABCabc
abcABC☆★☆ABCabc
)j"},
      {R"j([scan("(x)?a*")], [match("(a|)"; "g") | [.offset, .captures[0].offset]], [scan("[^a]*"; "i")])j", R"j("1a-A")j",
       R"j([[null],[null],[null],[null],[null]]
[[0,0],[1,1],[2,2],[3,3],[4,4]]
["1","","-","",""]
)j"},
      {R"j([test("(?i)σ"), test("(?i)Σ"), test("é"; "i"), test("(?i)k")])j", R"j("\u03c2 \u00c9 \u212a")j", "[true,true,true,true]\n"},
  });
}

TEST(CliJq, WhatItHasNotIsRefusedByNameBeforeItRuns) {
  const auto why = [](const std::string& filter) {
    try {
      ThreadStack stack;
      (void)Jq(filter, roomy, stack);
    } catch (const JqError& error) {
      return std::string(error.what());
    }
    return std::string("read");
  };
  EXPECT_EQ(why(".a | nosuch(\"x\")"), "failed to parse jq expression (line 1, column 6)\n    .a | nosuch(\"x\")\n         ^  function not defined: nosuch/1");
  EXPECT_EQ(why(".a\n| $x"), "failed to parse jq expression (line 2, column 3)\n    | $x\n      ^  variable not defined: $x");
  for (const auto& [filter, named] : std::vector<std::pair<std::string, std::string>>{
           {"$env", "variable not defined: $env"},
           {"env(0)", "function not defined: env/1"},
           {"input", "input(s)/0 is not allowed"},
           {"[inputs]", "input(s)/0 is not allowed"},
           {"input(1)", "function not defined: input/1"},
           {"halt(1)", "function not defined: halt/1"},
           {"input_line_number", "function not defined: input_line_number/0"},
           {"get_search_list", "function not defined: get_search_list/0"},
           {".a = ", "unexpected end"},
           {".a == = 1", "unexpected token \"=\""},
           {"break $out", "label not defined: $out"},
           {"label $a | break $b", "label not defined: $b"},
           {"def f: 1; f(2)", "function not defined: f/1"},
           {"def f(a): a; f", "function not defined: f/0"},
           {"def f: g; def g: 1; f", "function not defined: g/0"},
           {"import \"m\" as m; 1", "modules are not supported"},
           {"include \"m\"; 1", "modules are not supported"},
           {"$__loc__", "variable not defined: $__loc__"},
           {"reduce .[] as $x (0)", "unexpected token \")\""},
           {"def true: 1; true", "unexpected token \"true\""},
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
  constexpr JqLimits old{64 * 1024, 256, 1000, 100};
  ThreadStack stack;
  const auto repeated = [](const std::string& text, size_t times) {
    std::string out;
    for (size_t i = 0; i < times; ++i) out += text;
    return out;
  };
  for (const auto& filter :
       {repeated("(", 100000 / 2), repeated("[", 60000), repeated("-", 60000), repeated("if ", 20000), repeated("try ", 15000), "1" + repeated("+1", 30000),
        "." + repeated("[0]", 20000), "1" + repeated("|1", 30000), "1" + repeated("//1", 20000), "." + repeated("?", 60000), repeated("\"\\(", 20000)}) {
    EXPECT_THROW((void)Jq(filter, old, stack), JqError) << filter.substr(0, 12);
  }
  EXPECT_EQ(run(repeated(" ", 64 * 1024 + 1), "null", {}, old), "! the jq expression is longer than 65536 bytes (see jq.max_bytes in `ilm config`)");
  // The filter is a level, and each bracket is one more.
  EXPECT_EQ(run(repeated("(", 255) + "1" + repeated(")", 255), "null", {}, old), "1\n");
  const auto past = run(repeated("(", 256) + "1" + repeated(")", 256), "null", {}, old);
  EXPECT_NE(past.find("nested past 256 levels (see jq.max_depth in `ilm config`)"), std::string::npos) << past;
  EXPECT_THROW((void)Jq(repeated("{a:", 20000), old, stack), JqError);
}

// gojq has none of these limits; what a user may meet is only what they set.
TEST(CliJq, NoFilterMeetsABoundOfOurOwn) {
  EXPECT_EQ(run(std::string(200000, ' ') + "1"), "1\n");
  EXPECT_EQ(run(std::string(1000, '(') + "1" + std::string(1000, ')')), "1\n");
  std::string wide = "{";
  for (int i = 0; i < 1000; ++i) wide += (i ? ",k" : "k") + std::to_string(i) + ":" + std::to_string(i);
  EXPECT_EQ(run(wide + "} | length"), "1000\n");
  EXPECT_EQ(run("def f($n): if $n == 0 then 0 else f($n - 1) + 1 end; f(1000)"), "1000\n");
}

TEST(CliJq, AFilterFiveThousandDeepIsReadAndRun) {
  SKIP_PAST_TSAN_CALLS("about 130,000 calls (worked out at 26 for each of its own)");
  EXPECT_EQ(run(std::string(5000, '(') + "1" + std::string(5000, ')')), "1\n");
  EXPECT_EQ(run("def f($n): if $n == 0 then 0 else f($n - 1) + 1 end; f(5000)"), "5000\n");
}

// One that never ends is stopped by the count of its calls, not by the stack.
TEST(CliJq, ADefinitionThatNeverEndsIsRefusedAtItsCalls) {
  constexpr JqLimits thousand{size_t{16} << 20, 10000, 1000, 100000};
  EXPECT_EQ(run("def f: 1 + f; f", "null", {}, thousand), "! a definition called past 1000 levels (see jq.max_calls in `ilm config`)");
}

// The same at the limit a user has who has set none.
TEST(CliJq, ADefinitionThatNeverEndsIsRefusedAtTheDefaultCalls) {
  SKIP_PAST_ASAN_STACK("96,845,648 bytes", "ADefinitionThatNeverEndsIsRefusedAtItsCalls");
  EXPECT_EQ(run("def f: 1 + f; f", "null", {}, roomy), "! a definition called past 10000 levels (see jq.max_calls in `ilm config`)");
}

TEST(CliJq, EachLimitIsRefusedByTheNameOfItsSetting) {
  constexpr JqLimits few{100, 50, 20, 100};
  const std::string down = "def f($n): if $n == 0 then 0 else f($n - 1) + 1 end; ";
  EXPECT_EQ(run(down + "f(19)", "null", {}, few), "19\n");
  EXPECT_EQ(run(down + "f(20)", "null", {}, few), "! a definition called past 20 levels (see jq.max_calls in `ilm config`)");
  EXPECT_EQ(run("\"abcde\" * 20 | length", "null", {}, few), "100\n");
  EXPECT_EQ(run("\"abcde\" * 21", "null", {}, few), "! repeat string result too large: \"abcde\" * 21 (see jq.max_bytes in `ilm config`)");
}

// Each count within its limit and the stack still not enough for both at
// once: refused as it runs, and never the process's end.
void refused_at_its_stack(int levels, const JqLimits& limits) {
  const auto many = static_cast<size_t>(levels);
  const std::string nested = std::string(many, '[') + "f" + std::string(many, ']');
  const auto out = run("def f: " + nested + "; f", "null", {}, limits);
  EXPECT_NE(out.find("deeper than the stack"), std::string::npos) << out.substr(0, 200);
  // The same along a path, where each level is a pipe within the last.
  std::string piped = "f";
  for (int i = 0; i < levels; ++i) piped = "(.|" + piped + ")";
  const auto paths = run("def f: " + piped + "; path(f)", "null", {}, limits);
  EXPECT_NE(paths.find("deeper than the stack"), std::string::npos) << paths.substr(0, 200);
}

TEST(CliJq, ARunThatWouldPassItsStackIsRefused) {
  SKIP_PAST_ASAN_STACK("over 398 MiB", "ARunThatWouldPassASmallerStackIsRefused");
  SKIP_PAST_TSAN_CALLS("over 307,000 calls");
  refused_at_its_stack(4000, roomy);
}

// 48 MiB for the filter: what AddressSanitizer still follows an error through.
TEST(CliJq, ARunThatWouldPassASmallerStackIsRefused) {
  SKIP_PAST_TSAN_CALLS("about 215,000 calls");
  refused_at_its_stack(900, {size_t{16} << 20, 2500, 640, 100});
}

// Units of nested labels, piped one into the next in a balanced tree: all are
// on the stack at once, in a filter that is hardly nested itself.
std::string piled(int units, int labels) {
  if (units > 1) return "(" + piled(units / 2, labels) + "|" + piled(units - units / 2, labels) + ")";
  std::string out = "(";
  for (int i = 0; i < labels; ++i) out += "label $x | ";
  return out + ".)";
}

// Under 9 MiB, near the least a filter is ever given, and spent in few calls:
// within half of what ThreadSanitizer follows. Along the path the units are a
// condition, which costs fewer calls than units that are places themselves.
TEST(CliJq, ARunThatWouldPassTheSmallestStackIsRefused) {
  constexpr JqLimits least{size_t{16} << 20, 64, 8, 100};
  const auto out = run("def f: " + piled(256, 40) + " | f; f", "null", {}, least);
  EXPECT_NE(out.find("deeper than the stack"), std::string::npos) << out.substr(0, 200);
  const auto paths = run("def f: if " + piled(256, 40) + " == null then f else . end; path(f)", "null", {}, least);
  EXPECT_NE(paths.find("deeper than the stack"), std::string::npos) << paths.substr(0, 200);
}

// A value recurses with its nesting where it is copied, compared, printed and
// freed, so how deep a filter may build one is bounded wherever it builds one.
TEST(CliJq, AValueNestedPastItsDepthIsRefusedByTheNameOfItsSetting) {
  constexpr JqLimits few{1000, 50, 20, 100};
  const std::string refused = "a value nested past 100 levels (see jq.max_value_depth in `ilm config`)";
  const std::string deepest = "reduce range(100) as $i (0; [.])";
  EXPECT_EQ(run(deepest + " | tojson | length", "null", {}, few), "201\n");
  EXPECT_EQ(run("reduce range(99) as $i (0; [.]) | {a: .} | with_entries(.) | tojson | length", "null", {}, few), "205\n");
  EXPECT_EQ(run("null | setpath([range(100) | 0]; 1) | tojson | length", "null", {}, few), "201\n");
  for (const std::string wrap : {"[$v]", "{a: $v}", "[$v] | map(.)", "null | setpath([0]; $v)", "[] | .[0] = $v", "[0] | .[0] |= $v", "[0] | map($v)",
                                 "[0] | map_values($v)", "[0] | walk(if . == 0 then $v else . end)", "fromstream([[0], $v], [[0]])", "{} | .a += $v",
                                 "$v | group_by(1)", "{a: 1} | to_entries | .[0].value = $v"}) {
    EXPECT_EQ(run(deepest + " as $v | " + wrap + " | length", "null", {}, few), "! " + refused) << wrap;
  }
  EXPECT_EQ(run("null | setpath([range(101) | 0]; 1) | length", "null", {}, few), "! " + refused);
  EXPECT_EQ(run("null | delpaths([[range(101) | 0]])", "null", {}, few), "! " + refused);
  // An error as any other: caught, and the run goes on.
  EXPECT_EQ(run("try (" + deepest + " | [.]) catch .", "null", {}, few), refused + "\n");
}

// The filter that ended the process: a value wrapped deeper than the stack.
TEST(CliJq, AValueWrappedDeeperThanTheStackIsRefused) {
  constexpr JqLimits few{1000, 50, 20, 1000};
  EXPECT_EQ(run("reduce range(100) as $i (0; . as $v | null | setpath([range(5000) | 0]; $v)) | length", "null", {}, few),
            "! a value nested past 1000 levels (see jq.max_value_depth in `ilm config`)");
}

// As deep as its setting lets it be, a value is still worked on whole.
TEST(CliJq, TheDeepestValueIsWorkedOn) {
  SKIP_PAST_TSAN_CALLS("a value of 100,000 levels, a call or more for each");
  EXPECT_EQ(
      run("null | setpath([range(100000) | 0]; 1) | . as $v | [$v == $v, (tojson | length), reduce .. as $x (0; . + 1), (flatten | length), contains($v)]"),
      "[true,200001,100001,1,true]\n");
}

TEST(CliJq, ADeepValueIsWorkedOn) {
  EXPECT_EQ(run("null | setpath([range(5000) | 0]; 1) | . as $v | [$v == $v, (tojson | length), reduce .. as $x (0; . + 1), (flatten | length), contains($v)]"),
            "[true,10001,5001,1,true]\n");
}

// What an error carries is freed where it was made, not on the caller's stack,
// which may be far smaller.
TEST(CliJq, AnErrorsDeepValueStaysOnTheFiltersStack) {
  SKIP_PAST_TSAN_CALLS("a value of 200,000 levels, a call or more for each");
  // More levels than are freed on a thread's usual 8 MiB.
  constexpr JqLimits deep{size_t{16} << 20, 10000, 10000, 200000};
  const auto out = run("null | setpath([range(200000) | 0]; 1) | error", "null", {}, deep);
  EXPECT_TRUE(out.starts_with("! error: [[[[")) << out.substr(0, 200);
}

// Step 7, from gojq v0.12.20's cli/test.yaml, "debug/0 function" to "env in
// builtins", "destructuring alternative operator with halt" and "modulemeta
// function error", a run for each input.
TEST(CliJq, TheEnvironmentIsWhatTheRunIsGiven) {
  const std::string all = R"({"EMPTY":"","HOME":"/home/ada","PAIR":"a=b"})"
                          "\n";
  for (const auto& [filter, printed] : std::vector<std::pair<std::string, std::string>>{
           {"env", all},
           {"$ENV", all},
           {"env.HOME, $ENV.HOME, $ENV.PAIR, env.NONE", "/home/ada\n/home/ada\na=b\n\n"},
           {"{$ENV} | .ENV.HOME", "/home/ada\n"},
           {"\"in \\($ENV.HOME)\"", "in /home/ada\n"},
           {"def f: env; f | length > 0", "true\n"},
           {"def f: $ENV; f | length", "3\n"},
           // A name of the user's own comes first, where it reaches.
           {"def env: 1; env", "1\n"},
           {"(1 as $ENV | $ENV), ($ENV | length)", "1\n3\n"},
           {"reduce 1 as $ENV (0; . + $ENV)", "1\n"},
       }) {
    EXPECT_EQ(ending(filter), (Ending{printed, "", 0})) << filter;
  }
}

TEST(CliJq, DebugAndStderrWriteAndPassTheirInputOn) {
  const std::string input = R"([1,{"a":[2,"b"]}])";
  const std::string printed = R"([1,{"a":[2,"b"]}]
1
{"a":[2,"b"]}
[2,"b"]
2
b
)";
  const std::string debugged = R"(["DEBUG:",[1,{"a":[2,"b"]}]]
["DEBUG:",1]
["DEBUG:",{"a":[2,"b"]}]
["DEBUG:",[2,"b"]]
["DEBUG:",2]
["DEBUG:","b"]
)";
  EXPECT_EQ(ending("recurse(debug | .[]?)", input), (Ending{printed, debugged, 0}));
  EXPECT_EQ(ending("recurse(stderr | .[]?)", input), (Ending{printed, R"([1,{"a":[2,"b"]}]1{"a":[2,"b"]}[2,"b"]2b)", 0}));
  EXPECT_EQ(ending(R"j(debug("value: \(.)", [., .]))j", "false"), (Ending{"false\n", "[\"DEBUG:\",\"value: false\"]\n[\"DEBUG:\",[false,false]]\n", 0}));
  EXPECT_EQ(ending("debug(empty)", "1"), (Ending{"1\n", "", 0}));
  EXPECT_EQ(ending("debug(error(\"x\"))", "1"), (Ending{"", "! error: x", 1}));
  EXPECT_EQ(ending("null | stderr"), (Ending{"\n", "null", 0}));
  // What is not asked for is not written, and a path goes through them.
  EXPECT_EQ(ending("first(1, (2 | debug))"), (Ending{"1\n", "", 0}));
  EXPECT_EQ(ending("path(.a | debug | .b | stderr | debug(1))", R"({"a":{"b":2}})"),
            (Ending{"[\"a\",\"b\"]\n", "[\"DEBUG:\",{\"b\":2}]\n2[\"DEBUG:\",1]\n", 0}));
  EXPECT_EQ(ending("(.a | debug) = 3", R"({"a":1})"), (Ending{"{\"a\":3}\n", "[\"DEBUG:\",1]\n", 0}));
}

TEST(CliJq, AHaltEndsTheRunWithItsStatusPastEveryTry) {
  EXPECT_EQ(ending("def f($n): if $n > 0 then $n, f($n - 1) else halt end; f(.), .", "3"), (Ending{"3\n2\n1\n", "", 0}));
  EXPECT_EQ(ending("halt_error", "1"), (Ending{"", "1", 5}));
  EXPECT_EQ(ending("nan | halt_error"), (Ending{"", "null", 5}));
  EXPECT_EQ(ending("halt_error", R"("foo\nbar\n")"), (Ending{"", "foo\nbar\n", 5}));
  EXPECT_EQ(ending("halt_error", R"({"b":1,"a":"x"})"), (Ending{"", R"({"a":"x","b":1})", 5}));
  EXPECT_EQ(ending("range(5) | try halt_error catch ."), (Ending{"", "0", 5}));
  EXPECT_EQ(ending("try halt_error catch ."), (Ending{"", "", 5}));
  EXPECT_EQ(ending("halt_error(42)"), (Ending{"", "", 42}));
  EXPECT_EQ(ending("halt_error(42)", R"("foo\n")"), (Ending{"", "foo\n", 42}));
  EXPECT_EQ(ending("halt_error(.)", "1"), (Ending{"", "1", 1}));
  EXPECT_EQ(ending("halt_error(0)", "1"), (Ending{"", "1", 0}));
  // gojq cuts a fraction off, and a process's status is its low eight bits.
  EXPECT_EQ(ending("halt_error(3.9)"), (Ending{"", "", 3}));
  EXPECT_EQ(ending("halt_error(-1)"), (Ending{"", "", 255}));
  EXPECT_EQ(ending("halt_error(256)"), (Ending{"", "", 0}));
  EXPECT_EQ(ending("halt_error(\"x\")", "1"), (Ending{"", "! halt_error cannot be applied to: string (\"x\")", 1}));
  EXPECT_EQ(ending("try halt_error(\"x\") catch \"caught\""), (Ending{"caught\n", "", 0}));
  EXPECT_EQ(ending("., halt, .", "1"), (Ending{"1\n", "", 0}));
  EXPECT_EQ(ending("(1, halt)?, 2"), (Ending{"1\n", "", 0}));
  EXPECT_EQ(ending("halt // 2"), (Ending{"", "", 0}));
  EXPECT_EQ(ending("[1, halt]"), (Ending{"", "", 0}));
  EXPECT_EQ(ending("path(.a, halt)"), (Ending{"[\"a\"]\n", "", 0}));
  EXPECT_EQ(ending("label $out | . as {$a} ?// [$a] ?// $a | {$a}, halt", "[1]"), (Ending{"{\"a\":1}\n", "", 0}));
  EXPECT_EQ(ending(". as {$a} ?// [$a] ?// $a | {$a}, halt_error", "[1]"), (Ending{"{\"a\":1}\n", "[1]", 5}));
  EXPECT_EQ(ending("try (. as {$a} ?// [$a] ?// $a | {$a}, halt_error)", "[1]"), (Ending{"{\"a\":1}\n", "[1]", 5}));
}

TEST(CliJq, WhatThereIsToCallAndNoModuleOrFile) {
  expect({
      {"input_filename", "0", "\n"},
      {"builtins | length > 100", "null", "true\n"},
      {"builtins | sort[] | select(test(\"debug|stderr\"))", "null", "debug/0\ndebug/1\nstderr/0\n"},
      {"builtins[] | select(test(\"input|^env|halt\"))", "null", "env/0\nhalt/0\nhalt_error/0\nhalt_error/1\ninput_filename/0\n"},
      {"builtins | . == (map(split(\"/\") | [.[0], (.[1] | tonumber)]) | sort | map(\"\\(.[0])/\\(.[1])\"))", "null", "true\n"},
      {"def mine: 1; builtins | any(. == \"mine/0\" or startswith(\"_\"))", "null", "false\n"},
      {"modulemeta", "\"3\"", "! cannot load module: \"3\""},
      {"modulemeta", "3", "! modulemeta cannot be applied to: number (3)"},
  });
}

// gojq's dates (func.go, gmtime to now; builtin.jq, fromdate and todate),
// row for row as its cli/test.yaml has them, in its zone, seven hours west.
TEST(CliJq, DatesAreBrokenDownAsGojqBreaksThem) {
  const std::string f = "gmtime, localtime | map(. * 1000000 | floor / 1000000)";
  expect({
      {f, "1500000000", "[2017,6,14,2,40,0,5,194]\n[2017,6,13,19,40,0,4,193]\n"},
      {f, "1567890123.456", "[2019,8,7,21,2,3.456,6,249]\n[2019,8,7,14,2,3.456,6,249]\n"},
      {f, "1600000000.111", "[2020,8,13,12,26,40.111,0,256]\n[2020,8,13,5,26,40.111,0,256]\n"},
      {f, "-1", "[1969,11,31,23,59,59,3,364]\n[1969,11,31,16,59,59,3,364]\n"},
      {f, "-0.5", "[1969,11,31,23,59,59.5,3,364]\n[1969,11,31,16,59,59.5,3,364]\n"},
      {f, "0.5", "[1970,0,1,0,0,0.5,4,0]\n[1969,11,31,17,0,0.5,3,364]\n"},
  });
}

TEST(CliJq, DatesAreMadeAndWrittenAsGojqDoes) {
  const std::string f = R"((.,mktime | .,strftime("%Y-%m-%dT%H:%M:%SZ"),strflocaltime("%Y-%m-%dT%H:%M:%S%z")), todate)";
  expect({
      {f, "[2017,6,14,2,40,0,5,194]",
       "[2017,6,14,2,40,0,5,194]\n2017-07-14T02:40:00Z\n2017-07-14T02:40:00-0700\n1500000000\n2017-07-14T02:40:00Z\n2017-07-13T19:40:00-0700\n"
       "2017-07-14T02:40:00Z\n"},
      {f, "[2019,8,7,21,2,3.456,6,249]",
       "[2019,8,7,21,2,3.456,6,249]\n2019-09-07T21:02:03Z\n2019-09-07T21:02:03-0700\n1567890123.456\n2019-09-07T21:02:03Z\n"
       "2019-09-07T14:02:03-0700\n2019-09-07T21:02:03Z\n"},
      {f, "[2020,8,13,12,26,40.111,0,256]",
       "[2020,8,13,12,26,40.111,0,256]\n2020-09-13T12:26:40Z\n2020-09-13T12:26:40-0700\n1600000000.111\n2020-09-13T12:26:40Z\n"
       "2020-09-13T05:26:40-0700\n2020-09-13T12:26:40Z\n"},
      {f, "[2024,7,20]",
       "[2024,7,20]\n2024-08-20T00:00:00Z\n2024-08-20T00:00:00-0700\n1724112000\n2024-08-20T00:00:00Z\n2024-08-19T17:00:00-0700\n2024-08-20T00:00:00Z\n"},
      {f, "[2025]",
       "[2025]\n2024-12-31T00:00:00Z\n2024-12-31T00:00:00-0700\n1735603200\n2024-12-31T00:00:00Z\n2024-12-30T17:00:00-0700\n2024-12-31T00:00:00Z\n"},
      {f, "[1969,11,31,23,59,59.5,3,364]",
       "[1969,11,31,23,59,59.5,3,364]\n1969-12-31T23:59:59Z\n1969-12-31T23:59:59-0700\n-0.5\n1969-12-31T23:59:59Z\n1969-12-31T16:59:59-0700\n"
       "1969-12-31T23:59:59Z\n"},
  });
  const std::string g = R"(mktime, strftime("%Y-%m-%dT%H:%M:%S.%fZ"), strflocaltime("%Y-%m-%dT%H:%M:%S.%f%z"))";
  expect({
      {g, "[1970,0,1,0,0,-0.5]", "-0.5\n1969-12-31T23:59:59.500000Z\n1969-12-31T23:59:59.500000-0700\n"},
      {g, "[1970,0,1,0,0,-1.25]", "-1.25\n1969-12-31T23:59:58.750000Z\n1969-12-31T23:59:58.750000-0700\n"},
      {g, "[1970,0,1,0,0,-60.25]", "-60.25\n1969-12-31T23:58:59.750000Z\n1969-12-31T23:58:59.750000-0700\n"},
      {g, "[1970,0,1,0,0,-1]", "-1\n1969-12-31T23:59:59.000000Z\n1969-12-31T23:59:59.000000-0700\n"},
      {g, "[1970,0,1,0,0,0]", "0\n1970-01-01T00:00:00.000000Z\n1970-01-01T00:00:00.000000-0700\n"},
      {g, "[1970,0,1,0,0,0.5]", "0.5\n1970-01-01T00:00:00.500000Z\n1970-01-01T00:00:00.500000-0700\n"},
      {g, "[1970,0,1,0,0,60.25]", "60.25\n1970-01-01T00:01:00.250000Z\n1970-01-01T00:01:00.250000-0700\n"},
  });
  const std::string h = "gmtime | .[5] -= 0.5 | mktime";
  expect({{h, "0", "-0.5\n"}, {h, "60", "59.5\n"}, {h, "86400", "86399.5\n"}, {h, "-60", "-60.5\n"}});
  expect({
      {R"(strptime("%c") | strftime("%c"))", R"("Thu Jul 23 20:41:06 2020")", "Thu Jul 23 20:41:06 2020\n"},
      {"now | type", "null", "number\n"},
      {"now", "null", "1797422400\n"},
      {"0 | strflocaltime(\"%Z %z %:z %::z %:::z\"), strftime(\"%Z %z\")", "null", "-07 -0700 -07:00 -07:00:00 -07\nUTC +0000\n"},
      {R"(0 | strftime("%A %a %B %b %h %C %y %G %g %V %U %W %e %j %k %l %I %p %P %s %u %w %D %F %T %R %r %v %+ %%"))", "null",
       "Thursday Thu January Jan Jan 19 70 1970 70 01 00 00  1 001  0 12 12 AM am 0 4 4 01/01/70 1970-01-01 00:00:00 00:00 12:00:00 AM  1-Jan-1970 Thu Jan  "
       "1 00:00:00 UTC 1970 %\n"},
      {R"(0 | strftime("%-d %_m %05Y %^a %#B %#p %10A| %-5H| %Q %"))", "null", "1  1 01970 THU JANUARY am   Thursday|     0| %Q %\n"},
  });
}

TEST(CliJq, DatesOutOfRangeAreRefusedAsGojqRefusesThem) {
  const std::string f = "[infinite, -infinite, nan, 1e19, -1e19, 9223372036854775807, -9223372036854775808] | .[] | try gmtime catch .";
  expect({{f, "null",
           "gmtime cannot be applied to 1.7976931348623157e+308: number of seconds is out of range\n"
           "gmtime cannot be applied to -1.7976931348623157e+308: number of seconds is out of range\n"
           "gmtime cannot be applied to null: number of seconds is out of range\n"
           "gmtime cannot be applied to 10000000000000000000: number of seconds is out of range\n"
           "gmtime cannot be applied to -10000000000000000000: number of seconds is out of range\n"
           "gmtime cannot be applied to 9223372036854775807: number of seconds is out of range\n"
           "gmtime cannot be applied to -9223372036854775808: number of seconds is out of range\n"}});
  const std::string g =
      R"([[infinite,0,1], [nan,0,1], [1e19,0,1], [0,1e19,1], [2001,0,1,0,0,infinite], [2001,0,1,0,0,nan], [2001,0,1,0,0,1e19], [9223372036854775807,0,1], ["x",0,1]] | .[] | try mktime catch .)";
  expect({{g, "null",
           "mktime cannot be applied to [1.7976931348623157e+308,0,1]: number is out of range\n"
           "mktime cannot be applied to [null,0,1]: number is out of range\n"
           "mktime cannot be applied to [10000000000000000000,0,1]: number is out of range\n"
           "mktime cannot be applied to [0,10000000000000000000,1]: number is out of range\n"
           "mktime cannot be applied to [2001,0,1,0,0,1.797693134 ...]: number is out of range\n"
           "mktime cannot be applied to [2001,0,1,0,0,null]: number is out of range\n"
           "mktime cannot be applied to [2001,0,1,0,0,10000000000 ...]: number is out of range\n"
           "mktime cannot be applied to [9223372036854775807,0,1]: number is out of range\n"
           "mktime cannot be applied to [\"x\",0,1]: expected an array of 8 numbers\n"}});
  expect({
      {R"(try (infinite | todate) catch ., try ([1e19,0,1] | strftime("%Y")) catch .)", "null",
       "strftime(\"%Y-%m-%dT%H:%M:%SZ\") cannot be applied to 1.7976931348623157e+308: number of seconds is out of range\n"
       "strftime(\"%Y\") cannot be applied to [10000000000000000000,0,1]: number is out of range\n"},
      // Go wraps a sum past its integers; ilm refuses it.
      {"try ([9000000000000000000,0,1] | mktime) catch .", "null", "mktime cannot be applied to [9000000000000000000,0,1]: number is out of range\n"},
      {"try (\"a\" | gmtime) catch ., try ({} | localtime) catch ., try (\"x\" | mktime) catch .", "null",
       "gmtime cannot be applied to: string (\"a\")\nlocaltime cannot be applied to: object ({})\nmktime cannot be applied to: string (\"x\")\n"},
      {R"(try (1 | strftime(1)) catch ., try ({} | strftime("%Y")) catch ., try (1 | strptime("%Y")) catch ., try ("1" | strptime(1)) catch .)", "null",
       "strftime(1) cannot be applied to: number (1)\nstrftime(\"%Y\") cannot be applied to: object ({})\nstrptime(\"%Y\") cannot be applied to: number (1)\n"
       "strptime(1) cannot be applied to: string (\"1\")\n"},
  });
}

TEST(CliJq, DatesAreExactToTheEdgesOfTheirRange) {
  expect({
      // Seconds past 64 bits in the hours alone, taken back by the days.
      {"[1970,0,-10000000000000000,240000000000000000] | mktime", "null", "-86400\n"},
      {"[1970,-12000000000,1,0,0,0], [1970,-1,1], [1970,12,1] | try mktime catch \"refused\"", "null", "-31556952000000000\n-2678400\n31536000\n"},
      // The first second there is, and the one before it.
      {"[1970,0,1,0,0,-9223372036854775808] | mktime == -9223372036854775808", "null", "true\n"},
      {"[1970,0,1,0,-1,-9223372036854775808] | try mktime catch \"refused\"", "null", "refused\n"},
      // 1024 seconds short of the end: 17 minutes more fit, 18 do not.
      {"[1970,0,1,0,17,9223372036854774784], [1970,0,1,0,18,9223372036854774784] | try (mktime | type) catch \"refused\"", "null", "number\nrefused\n"},
  });
}

TEST(CliJq, DatesAreReadAsGojqReadsThem) {
  const std::string f = R"(strptime("%Y-%m-%dT%H:%M:%S%z")? // strptime("%Y-%m-%dT%H:%M:%S.%f%z"), fromdate?)";
  expect({
      {f, R"("2017-07-14T02:40:00Z")", "[2017,6,14,2,40,0,5,194]\n1500000000\n"},
      {f, R"("2019-09-08T06:02:03+0900")", "[2019,8,7,21,2,3,6,249]\n1567890123\n"},
      {f, R"("2020-09-13T07:26:40-05:00")", "[2020,8,13,12,26,40,0,256]\n1600000000\n"},
      {f, R"("1969-12-31T23:59:59.5+0000")", "[1969,11,31,23,59,59.5,3,364]\n"},
      {f, R"("2345-01-02T03:04:05.678901+0000")", "[2345,0,2,3,4,5.678901,2,1]\n"},
  });
  const std::string g = R"(strptime("%Y-%m-%dT%H:%M:%S%z"))";
  expect({
      {g, R"("0001-01-01T00:00:00Z")", "[1,0,1,0,0,0,1,0]\n"},
      {g, R"("0001-01-01T01:00:00+0100")", "[1,0,1,0,0,0,1,0]\n"},
      {g, R"("0001-01-01T00:00:01Z")", "[1,0,1,0,0,1,1,0]\n"},
  });
  expect({
      {R"(try strptime("%Y") catch .)", R"("x")", "strptime(\"%Y\") cannot be applied to \"x\": failed to parse \"x\" with \"%Y\": cannot parse \"%Y\"\n"},
      {R"(try strptime("%Y-%m") catch .)", R"("2020/01")",
       "strptime(\"%Y-%m\") cannot be applied to \"2020/01\": failed to parse \"2020/01\" with \"%Y-%m\": expected '-'\n"},
      {R"(try strptime("%Y") catch .)", R"("2020 ")",
       "strptime(\"%Y\") cannot be applied to \"2020 \": failed to parse \"2020 \" with \"%Y\": unparsed string \" \"\n"},
      {R"(try strptime("%Y%") catch .)", R"("2020")", "strptime(\"%Y%\") cannot be applied to \"2020\": failed to parse \"2020\" with \"%Y%\": stray \"%\"\n"},
      {R"(try strptime("%Q") catch .)", R"("2020")",
       "strptime(\"%Q\") cannot be applied to \"2020\": failed to parse \"2020\" with \"%Q\": unexpected format \"%Q\"\n"},
      {R"(strptime("%s") | mktime)", R"("-86400")", "-86400\n"},
      {R"(strptime("%j %Y") | todate)", R"("060 2024")", "2024-02-29T00:00:00Z\n"},
      {R"(strptime("%G-W%V-%u") | todate)", R"("2020-W53-5")", "2021-01-01T00:00:00Z\n"},
      {R"(strptime("%I:%M %p") | .[3:5])", R"("12:30 pm")", "[12,30]\n"},
      // Go's %q: what strconv.IsPrint refuses is escaped, with eight hex
      // digits above the Basic Multilingual Plane.
      {R"(try strptime("%Y\u00a0") catch .)", R"("2020x")",
       "strptime(\"%Y\u00a0\") cannot be applied to \"2020x\": failed to parse \"2020x\" with \"%Y\\u00a0\": expected '\\u00a0'\n"},
      {R"(try strptime("%Y\udb80\udc00") catch .)", R"("2020x")",
       "strptime(\"%Y\U000F0000\") cannot be applied to \"2020x\": failed to parse \"2020x\" with \"%Y\\U000f0000\": expected '\\U000f0000'\n"},
  });
}

// The local zone is the port's: a wall time is placed as Go places one, and
// a zone's name is the local one when the zone has ever gone by it.
TEST(CliJq, LocalDatesFollowTheZone) {
  testing::FakeZone summer;
  summer.rules = {{0, {3600, "CET"}}, {864000, {7200, "CEST"}}};
  EXPECT_EQ(run(R"(strflocaltime("%H:%M %Z"))", "[1970,0,11,1,30,0]", summer), "02:30 CEST\n");
  EXPECT_EQ(run(R"(strflocaltime("%H:%M %Z"))", "[1970,0,11,0,30,0]", summer), "00:30 CET\n");
  EXPECT_EQ(run("localtime", "864000", summer), "[1970,0,11,2,0,0,0,10]\n");
  EXPECT_EQ(run(R"(strptime("%Y-%m-%d %H:%M %Z"))", R"("1970-01-11 02:30 CEST")", summer), "[1970,0,11,0,30,0,0,10]\n");
  EXPECT_EQ(run(R"(strptime("%Y-%m-%d %H:%M %Z"))", R"("1970-01-11 02:30 XYZ")", summer), "[1970,0,11,2,30,0,0,10]\n");
  EXPECT_EQ(run(R"(strptime("%Y-%m-%d %H:%M %Z"))", R"("1970-01-11 02:30 UTC")", summer), "[1970,0,11,2,30,0,0,10]\n");
  EXPECT_EQ(run(R"(try strptime("%H %Z") catch .)", R"("02 cest")", summer),
            "strptime(\"%H %Z\") cannot be applied to \"02 cest\": failed to parse \"02 cest\" with \"%H %Z\": cannot parse \"%Z\"\n");
}

// gojq's Preview: a value cut at 30 bytes on a whole character, its tail
// saying what was cut.
TEST(CliJq, ValuesInErrorsAreCutAsGojqCutsThem) {
  expect({
      {R"(try ("a"+"☆"*100 | .foo) catch .)", "0", "expected an object but got: string (\"a☆☆☆☆☆☆☆ ...\")\n"},
      {"try (-.) catch .", R"("abcdeabcdeabcdeabcdeabcdeabcdeabcdeabcdeabcdeabcde")", "cannot negate: string (\"abcdeabcdeabcdeabcdeabcd ...\")\n"},
      {"try in([0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]) catch .", R"("x")", "has(\"x\") cannot be applied to: array ([0,0,0,0,0,0,0,0,0,0,0,0, ...])\n"},
  });
}

// gojq's operator.go: a string times a number is the string repeated, the
// count cut to a whole number; a negative count or NaN is null (an empty
// line here, as every null result is); a result of
// 2^31 bytes or more is refused. Negation's refusal is gojq's, which abs
// shares.
TEST(CliJq, AStringTimesANumberIsRepeated) {
  expect({
      {"3 * .[], 2.5 * .[], .054e2 * .[]", R"([1, 2.5, "abc"])", "3\n7.5\nabcabcabc\n2.5\n6.25\nabcabc\n5.4\n13.5\nabcabcabcabcabc\n"},
      {R"((-1.0, -0.5, 0.0, 0.5, 1.0, 1.5, 3.7, 10, nan) * "abc")", "null", "\n\n\n\nabc\nabc\nabcabcabc\nabcabcabcabcabcabcabcabcabcabc\n\n"},
      {R"((infinite, 1e300, 720000000) as $n | try ($n * "abc") catch .)", "null",
       "repeat string result too large: \"abc\" * 1.7976931348623157e+308\nrepeat string result too large: \"abc\" * 1e+300\n"
       "repeat string result too large: \"abc\" * 720000000\n"},
      {R"((-9223372036854775808, -1, 0, 0.001, 0.999, 1, 7, 9223372036854775807, 1e300) * "")", "null", "\n\n\n\n\n\n\n\n\n"},
      {"try abs catch .", "null", "cannot negate: null\n"},
      {"try abs catch .", "true", "cannot negate: boolean (true)\n"},
  });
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
  EXPECT_NE(all.find(" test/1 "), std::string::npos);
  EXPECT_NE(all.find(" format/1 "), std::string::npos);
  EXPECT_EQ(all.find("nosuch/1"), std::string::npos);
}

}  // namespace
}  // namespace ilmarinen::cli
