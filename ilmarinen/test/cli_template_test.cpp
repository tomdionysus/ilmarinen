//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// `--template` is Go's text/template with gh's functions
// (TODO/2026-12-14-ilm.md, "--template"): each row is what Go's and gh's own
// documents say it prints, but where that section says ilm does more.

#include <gtest/gtest.h>

#include "ilmarinen/cli/template.h"

namespace ilmarinen::cli {
namespace {

// 2026-12-16T12:00:00Z.
struct FixedClock final : dannan::contract::WallClock {
  uint64_t unix_ms() const noexcept override { return 1797422400000; }
};

struct Case {
  const char* text;
  const char* json;
  const char* printed;
};

std::string made(const std::string& text, const std::string& json = "null", size_t width = 80, bool colour = false) {
  const FixedClock wall;
  const Template read(text);
  std::string out;
  TemplateRun run(read, wall, width, colour, [&](std::string_view more) { out += more; });
  run.page(dannan::json::parse(json).value());
  run.finish();
  return out;
}

std::string refusal(const std::string& text, const std::string& json = "null") {
  try {
    return "printed " + made(text, json);
  } catch (const TemplateError& error) {
    return error.what();
  }
}

void each(const std::vector<Case>& cases) {
  for (const auto& [text, json, printed] : cases) {
    try {
      EXPECT_EQ(made(text, json), printed) << text;
    } catch (const TemplateError& error) {
      ADD_FAILURE() << text << ": " << error.what();
    }
  }
}

// Each is refused, with these words in the reason.
void each_refused(const std::vector<Case>& cases) {
  for (const auto& [text, json, words] : cases) {
    const auto why = refusal(text, json);
    EXPECT_FALSE(why.starts_with("printed ")) << text << ": " << why;
    EXPECT_NE(why.find(words), std::string::npos) << text << ": " << why;
  }
}

// It is refused as it is read, before there is anything to run it on.
void each_unread(const std::vector<std::pair<const char*, const char*>>& cases) {
  for (const auto& [text, words] : cases) {
    try {
      const Template read(text);
      ADD_FAILURE() << text << " was read";
    } catch (const TemplateError& error) {
      EXPECT_NE(std::string(error.what()).find(words), std::string::npos) << text << ": " << error.what();
    }
  }
}

TEST(CliTemplate, TextIsItselfAndSpaceIsTrimmedWhereAsked) {
  each({
      {"", "null", ""},
      {"plain } text\n", "null", "plain } text\n"},
      {"{{23 -}} < {{- 45}}", "null", "23<45"},
      {"a \n\t{{- 1 -}} \r\n b", "null", "a1b"},
      {"{{-3}}", "null", "-3"},
      {"a {{/* why */}} b", "null", "a  b"},
      {"a {{- /* why\nnot */ -}} b", "null", "ab"},
      {"{{\n1\n}}", "null", "1"},
  });
}

TEST(CliTemplate, AValueIsPrintedAsGoPrintsIt) {
  each({
      {"{{.}}", R"("a")", "a"},
      {"{{.}}", "true", "true"},
      {"{{.}}", R"({"b":[1,"x",null],"a":{"c":false}})", "map[a:map[c:false] b:[1 x <nil>]]"},
      {"{{.}}", "null", "<no value>"},
      {"{{.a}}", "{}", "<no value>"},
      {"{{.}}", "0.5", "0.5"},
      {"{{.}}", "1e-7", "1e-07"},
      {"{{.}}", "1e21", "1e+21"},
  });
}

// gh prints 1234567 as 1.234567e+06.
TEST(CliTemplate, AWholeNumberIsPrintedExactly) {
  each({
      {"{{.}}", "1234567", "1234567"},
      {"{{.}}", "18446744073709551615", "18446744073709551615"},
      {"{{.}}", "-9223372036854775808", "-9223372036854775808"},
      {"{{.}}", "12e2", "1200"},
      {"{{.}}", "1234567.5", "1234567.5"},
  });
}

TEST(CliTemplate, ConstantsAreGos) {
  each({
      {"{{true}} {{false}}", "null", "true false"},
      {R"({{"a\tb\"\\\x41\u00e9\101"}})", "null",
       "a\tb\"\\A\xc3\xa9"
       "A"},
      {"{{`a\\n\nb`}}", "null", "a\\n\nb"},
      {"{{'a'}} {{'\\n'}} {{'\xc3\xa9'}}", "null", "97 10 233"},
      {"{{0x1F}} {{0b101}} {{0o17}} {{017}} {{1_000}} {{1e3}} {{+2}} {{.5}} {{0x1p4}}", "null", "31 5 15 15 1000 1000 2 0.5 16"},
  });
}

TEST(CliTemplate, FieldsAndTheirChains) {
  each({
      {"{{.a.b.c}}", R"({"a":{"b":{"c":3}}})", "3"},
      {"{{(.a).b}} {{(index .l 1).n}}", R"({"a":{"b":2},"l":[{},{"n":"x"}]})", "2 x"},
      {"{{$.a}} {{$x := .a}}{{$x.b}}", R"({"a":{"b":2}})", "map[b:2] 2"},
      // Where gh fails.
      {"{{.a.b.c}}", "{}", "<no value>"},
      {"{{.a.b}}", R"({"a":null})", "<no value>"},
  });
  each_refused({
      {"{{.a.b}}", R"({"a":"s"})", "can't evaluate field b in type string"},
      {"{{.a}}", "[1]", "can't evaluate field a in type"},
      {"{{.a 1}}", R"({"a":1})", "a is not a method but has arguments"},
      {"{{1 | .a}}", R"({"a":1})", "a is not a method but has arguments"},
  });
}

TEST(CliTemplate, WhatIsEmptyIsFalse) {
  for (const char* const empty : {"null", "false", "0", "0.0", "\"\"", "[]", "{}"}) EXPECT_EQ(made("{{if .}}yes{{else}}no{{end}}", empty), "no") << empty;
  for (const char* const full : {"true", "1", "-0.5", "\"0\"", "[null]", "{\"a\":null}"}) EXPECT_EQ(made("{{if .}}yes{{else}}no{{end}}", full), "yes") << full;
  each({
      {"{{if .a}}a{{else if .b}}b{{else}}c{{end}}", R"({"b":1})", "b"},
      {"{{if .a}}a{{else if .b}}b{{else}}c{{end}}", "{}", "c"},
      {"{{if .a}}a{{end}}", "{}", ""},
  });
}

TEST(CliTemplate, WithSetsTheDot) {
  each({
      {"{{with .a}}{{.b}}{{$.c}}{{end}}", R"({"a":{"b":1},"c":2})", "12"},
      {"{{with .x}}{{.}}{{else}}none {{.c}}{{end}}", R"({"c":2})", "none 2"},
      {"{{with .x}}{{.}}{{else with .c}}else {{.}}{{end}}", R"({"c":2})", "else 2"},
      {"{{with $v := .c}}{{$v}}{{end}}", R"({"c":2})", "2"},
  });
}

TEST(CliTemplate, RangeGoesOverAllThatHasMembers) {
  each({
      {"{{range .}}<{{.}}>{{end}}", "[1,2]", "<1><2>"},
      {"{{range $e := .}}<{{$e}}>{{end}}", "[1,2]", "<1><2>"},
      {"{{range $i, $e := .}}{{$i}}={{$e}};{{end}}", R"(["a","b"])", "0=a;1=b;"},
      {"{{range $k, $v := .}}{{$k}}={{$v}};{{end}}", R"({"b":1,"a":2})", "a=2;b=1;"},
      {"{{range .}}{{.}}{{end}}", R"({"b":1,"a":2})", "21"},
      {"{{range 3}}{{.}}{{end}}", "null", "012"},
      {"{{range .}}x{{else}}none{{end}}", "[]", "none"},
      {"{{range .}}x{{else}}none{{end}}", "null", "none"},
      {"{{range .}}{{if eq . 2}}{{continue}}{{end}}{{if eq . 4}}{{break}}{{end}}{{.}}{{end}}", "[1,2,3,4,5]", "13"},
      {"{{$i := 9}}{{$e := 0}}{{range $i, $e = .}}{{end}}{{$i}}{{$e}}", "[5,6]", "16"},
  });
  each_refused({{"{{range .}}{{end}}", "\"abc\"", "range can't iterate over abc"}, {"{{range .}}{{end}}", "1.5", "range can't iterate over 1.5"}});
}

TEST(CliTemplate, AVariableLastsToTheEndOfWhereItIsMade) {
  each({
      {"{{$x := 1}}{{$x = 2}}{{$x}}", "null", "2"},
      {"{{$x := 1}}{{if true}}{{$x := 2}}{{$x}}{{end}}{{$x}}", "null", "21"},
      {"{{$x := 1}}{{if true}}{{$x = 2}}{{end}}{{$x}}", "null", "2"},
      {"{{$a := .}}{{range $a}}{{$}}{{end}}", "[1]", "[1]"},
  });
  each_unread({{"{{$x}}", "undefined variable \"$x\""},
               {"{{if $x := 1}}{{end}}{{$x}}", "undefined variable \"$x\""},
               {"{{$x = 1}}", "undefined variable \"$x\""},
               {"{{$.}}", "unexpected \".\" in operand"}});
}

TEST(CliTemplate, ATemplateMayHoldOthers) {
  each({
      {R"({{define "T"}}<{{.}}>{{end}}{{template "T" .a}}{{template "T"}})", R"({"a":1})", "<1><<no value>>"},
      {R"({{template "T" 1}}{{define "T"}}{{$}}{{end}})", "null", "1"},
      {R"({{block "B" .a}}[{{.}}]{{end}})", R"({"a":1})", "[1]"},
      {R"({{define "D"}}{{if .}}{{len .}}{{template "D" (slice . 1)}}{{end}}{{end}}{{template "D" .}})", "[1,2,3]", "321"},
  });
  each_unread({
      {R"({{template "T"}})", "template \"T\" not defined"},
      {R"({{if true}}{{define "T"}}{{end}}{{end}})", "unexpected <define>"},
      {R"({{$x := 1}}{{define "T"}}{{$x}}{{end}})", "undefined variable \"$x\""},
  });
}

// It is stopped with a reason, and does not end the program.
TEST(CliTemplate, ATemplateThatCallsItselfForEverIsStopped) {
  EXPECT_NE(refusal(R"({{define "T"}}{{template "T"}}{{end}}{{template "T"}})").find("exceeded maximum template depth"), std::string::npos);
}

// Calls and control structures nested together are bounded too, before the
// calls alone reach theirs: three levels a call reach 2000 at about 667 calls.
TEST(CliTemplate, NestingDeeperThanTheBoundIsStoppedCleanly) {
  EXPECT_NE(refusal(R"({{define "T"}}{{with 1}}{{with 1}}{{template "T"}}{{end}}{{end}}{{end}}{{template "T"}})").find("exceeded maximum nesting (2000)"),
            std::string::npos);
}

TEST(CliTemplate, APipelinePassesItsResultLast) {
  each({
      {R"({{"output" | printf "%s-%s" "a"}})", "null", "a-output"},
      {R"({{printf "%q" (print "out" "put")}})", "null", "\"output\""},
      {R"({{"put" | printf "%s%s" "out" | printf "%q"}})", "null", "\"output\""},
      {R"({{with $x := "output" | printf "%q"}}{{$x}}{{end}})", "null", "\"output\""},
  });
  each_unread({{"{{1 | 2}}", "non executable command in pipeline stage 2"}});
}

TEST(CliTemplate, AndOrAndNot) {
  each({
      {"{{and 1 0 2}} {{and 1 2}} {{or 0 \"\" 3 4}} {{or 0 \"\"}}|{{not 0}} {{not 1}}", "null", "0 2 3 |true false"},
      // What is not needed is not worked out.
      {"{{and false (index . 9)}} {{or 1 (index . 9)}}", "[]", "false 1"},
  });
}

TEST(CliTemplate, Comparison) {
  each({
      {"{{eq 1 1}} {{eq 1 2}} {{eq 3 1 2 3}} {{ne 1 2}} {{eq \"a\" \"a\"}} {{eq true false}}", "null", "true false true true true false"},
      {"{{lt 1 2}} {{le 2 2}} {{gt 1 2}} {{ge 2 2}} {{lt \"a\" \"b\"}} {{lt 1 1.5}}", "null", "true true false true true true"},
      {"{{eq .n 1}} {{eq .n 1.0}} {{eq .z nil}} {{eq .n nil}} {{ne .z nil}}", R"({"n":1,"z":null})", "true true true false false"},
      {"{{lt -1 .}} {{gt . 9223372036854775807}}", "18446744073709551615", "true true"},
  });
  each_refused({
      {"{{eq 1 \"1\"}}", "null", "incompatible types for comparison"},
      {"{{lt 1 \"1\"}}", "null", "incompatible types for comparison"},
      {"{{lt true false}}", "null", "invalid type for comparison"},
      {"{{eq . .}}", "[1]", "non-comparable type"},
      {"{{eq 1}}", "null", "missing argument for comparison"},
  });
}

TEST(CliTemplate, IndexSliceAndLen) {
  each({
      {"{{index . 1}} {{index . 2 0}}", "[1,2,[7]]", "2 7"},
      {"{{index . \"a-b\"}} {{index . \"x\"}} {{index . \"m\" \"n\"}}", R"({"a-b":1,"m":{"n":2}})", "1 <no value> 2"},
      {"{{slice . 1 2}} {{slice . 1}} {{slice .}} {{slice . 0 1 2}}", "[1,2,3]", "[2] [2 3] [1 2 3] [1]"},
      {"{{slice . 1 3}}", "\"abcd\"", "bc"},
      {"{{len .a}} {{len .s}} {{len .o}}", R"({"a":[1,2],"s":"é","o":{"x":1}})", "2 2 1"},
  });
  each_refused({
      {"{{index . 0}}", "null", "index of untyped nil"},
      {"{{index . 3}}", "[1]", "index out of range: 3"},
      {"{{index . -1}}", "[1]", "index out of range: -1"},
      {"{{index . \"a\"}}", "[1]", "cannot index slice/array with type string"},
      {"{{index . 0}}", "1", "can't index item of type"},
      {"{{slice . 2 1}}", "[1,2,3]", "invalid slice index: 2 > 1"},
      {"{{slice . 0 1 2}}", "\"abc\"", "cannot 3-index slice a string"},
      {"{{len 3}}", "null", "len of type"},
      {"{{call .a}}", R"({"a":1})", "non-function"},
  });
}

TEST(CliTemplate, PrintAndPrintln) {
  each({
      {R"({{print 1 2 "a" "b" 3}}|{{print nil}}|{{print .x}})", "{}", "1 2ab3|<nil>|<nil>"},
      {R"({{println "a" 1 "b"}})", "null", "a 1 b\n"},
  });
}

// Go's own fmt documents and tests.
TEST(CliTemplate, PrintfHasGosVerbs) {
  each({
      {R"({{printf "%v %d %s %q %t %%" 1 2 "a" "b\n" true}})", "null", R"(1 2 a "b\n" true %)"},
      {R"({{printf "%05d|%-5d|%5d|%+d|% d|%x|%X|%#x|%o|%O|%#o|%b|%c|%U|%q" 42 42 42 42 42 255 255 255 8 8 8 5 65 8984 65}})", "null",
       "00042|42   |   42|+42| 42|ff|FF|0xff|10|0o10|010|101|A|U+2318|'A'"},
      {R"({{printf "%.2f|%8.3f|%-8.1f|%e|%g|%.3g|%06.2f|%.0f" 3.14159 3.14159 2.5 1234.5678 1234567.0 1234.5 3.14159 7}})", "null",
       "3.14|   3.142|2.5     |1.234568e+03|1.234567e+06|1.23e+03|003.14|7"},
      {R"({{printf "%5s|%-5s|%.2s|%x|%X|% x|%#q" "abc" "abc" "abcdef" "hello" "hello" "hello" "a"}})", "null",
       "  abc|abc  |ab|68656c6c6f|68656C6C6F|68 65 6c 6c 6f|`a`"},
      {R"({{printf "%*d|%-*d|%.*f|%[2]d %[1]d" 5 42 5 42 2 3.14159}})", "null", "   42|42   |3.14|42 5"},
      {R"({{printf "%v %v" . nil}})", R"({"a":[1,"b"]})", "map[a:[1 b]] <nil>"},
      {R"({{printf "%q %s %d" .s .s .n}})", R"({"s":["a","b"],"n":[1,2]})", R"(["a" "b"] [a b] [1 2])"},
      {R"({{printf "%#v %#v" "a" .}})", R"({"a":[1,"b",true]})", R"("a" map[string]interface {}{"a":[]interface {}{1, "b", true}})"},
      {R"({{printf "%5t|%T|%T|%T" true "a" . true}})", "[]", " true|string|[]interface {}|bool"},
      {R"({{printf "%d" 1234567}} {{printf "%.0f" .}})", "1234567", "1234567 1234567"},
      {R"({{printf "%q" "é\x00"}})", "null", "\"\xc3\xa9\\x00\""},
      {R"({{printf "%+q" "é"}})", "null", R"("\u00e9")"},
  });
}

TEST(CliTemplate, PrintfSaysWhatIsWrongInItsPlace) {
  each({
      {R"({{printf "%d" "hi"}})", "null", "%!d(string=hi)"},
      {R"({{printf "%d"}})", "null", "%!d(MISSING)"},
      {R"({{printf "%s %s" "a" "b" "c"}})", "null", "a b%!(EXTRA string=c)"},
      {R"({{printf "%"}})", "null", "%!(NOVERB)"},
      {R"({{printf "%z" 3}})", "null", "%!z(float64=3)"},
      {R"({{printf "%s" 3}})", "null", "%!s(float64=3)"},
      {R"({{printf "%s" nil}})", "null", "%!s(<nil>)"},
      {R"({{printf "%d" 1.5}})", "null", "%!d(float64=1.5)"},
      {R"({{printf "%[5]d" 1}})", "null", "%!d(BADINDEX)"},
      {R"({{printf "%*d" "a" 1}})", "null", "%!(BADWIDTH)1"},
  });
  each_unread({{"{{printf}}", "wrong number of args for printf"}});
  each_refused({{"{{printf 1}}", "null", "expected string"}});
}

// A width asks for that many bytes. Go bounds one given by `*` at a million,
// and this bounds one written in the format the same way.
TEST(CliTemplate, PrintfsWidthsAreBounded) {
  each({{R"({{printf "%10000000d" 1}})", "null", "%!(BADWIDTH)1"},
        {R"({{printf "%.10000000f" 1}})", "null", "%!(BADPREC)1.000000"},
        {R"({{printf "%*d" 10000000 1}})", "null", "%!(BADWIDTH)1"}});
}

TEST(CliTemplate, EscapersForOtherLanguages) {
  each({
      {R"({{html "<a href='x'>\"&\"</a>"}})", "null", "&lt;a href=&#39;x&#39;&gt;&#34;&amp;&#34;&lt;/a&gt;"},
      {R"({{js "it'd \"x\" <a>&=\\\n"}})", "null", R"(it\'d \"x\" \u003Ca\u003E\u0026\u003D\\\u000A)"},
      {R"({{urlquery "http://www.example.org/?a=b c" }})", "null", "http%3A%2F%2Fwww.example.org%2F%3Fa%3Db+c"},
      {R"({{html 1 "&"}})", "null", "1&amp;"},
  });
}

TEST(CliTemplate, WhatIsWrongIsSaidAsItIsRead) {
  each_unread({
      {"{{frob 1}}", "function \"frob\" not defined"},
      {"a\n{{frob}}", "line 2"},
      {"{{if .a}}", "unexpected EOF"},
      {"{{end}}", "unexpected {{end}}"},
      {"{{else}}", "unexpected {{else}}"},
      {"{{.a", "unclosed action"},
      {"{{/* a", "unclosed comment"},
      {"{{\"a}}", "unterminated quoted string"},
      {"{{`a}}", "unterminated raw quoted string"},
      {"{{(1}}", "unclosed left paren"},
      {"{{1)}}", "unexpected right paren"},
      {"{{.head-ref}}", "bad character U+002D '-'"},
      {"{{}}", "missing value for command"},
      {"{{1 |}}", "missing value for command"},
      {"{{if}}{{end}}", "missing value for if"},
      {"{{nil}}", "nil is not a command"},
      {"{{break}}", "{{break}} outside {{range}}"},
      {"{{continue}}", "{{continue}} outside {{range}}"},
      {"{{1i}}", "complex numbers"},
      {"{{12a}}", "bad number syntax: \"12a\""},
      {"{{'ab'}}", "character constant"},
      {"{{\"\\z\"}}", "invalid syntax"},
      {"{{len}}", "wrong number of args for len: want 1 got 0"},
      {"{{timeago 1 2}}", "wrong number of args for timeago: want 1 got 2"},
      {"{{$a, $b := .}}", "too many declarations"},
      {"{{range $a, $b, $c := .}}{{end}}", "too many declarations"},
      {"{{define 1}}{{end}}", "unexpected"},
      {"{{if 1}}{{else}}{{else}}{{end}}", "expected end; found {{else}}"},
  });
}

TEST(CliTemplate, ATemplateIsBounded) {
  EXPECT_NO_THROW(Template(std::string(65536, 'a')));
  EXPECT_THROW(Template(std::string(65537, 'a')), TemplateError);
  std::string nested, parens = "{{";
  for (int i = 0; i < 300; i++) nested += "{{if 1}}", parens += "(";
  parens += "1";
  for (int i = 0; i < 300; i++) nested += "{{end}}", parens += ")";
  EXPECT_THROW(Template{nested}, TemplateError);
  EXPECT_THROW(Template{parens + "}}"}, TemplateError);
}

// What was written before the failure is seen, as it is with gh.
TEST(CliTemplate, WhatCameBeforeAFailureIsPrinted) {
  const FixedClock wall;
  const Template read("{{range .}}{{.a}};{{end}}");
  std::string out;
  TemplateRun run(read, wall, 80, false, [&](std::string_view more) { out += more; });
  EXPECT_THROW(run.page(dannan::json::parse(R"([{"a":1},"x"])").value()), TemplateError);
  EXPECT_EQ(out, "1;");
}

TEST(CliTemplate, JoinAndPluck) {
  each({
      {R"({{join ", " .}})", R"(["a",1,true,null,1.256])", "a, 1, true, , 1.26"},
      {R"({{range (pluck "n" .)}}{{.}};{{end}}{{pluck "n" . | join "+"}})", R"([{"n":"a"},{"n":2}])", "a;2;a+2"},
      {R"({{join "," .}}|)", "null", "|"},
  });
  each_refused({
      {R"({{join "," .}})", R"([{"a":1}])", "cannot convert type to string"},
      {R"({{join "," .}})", "\"a\"", "expected a list"},
      {R"({{pluck "n" .}})", "[1]", "expected a list of objects"},
  });
}

TEST(CliTemplate, TimeAgoIsInGhsShortWords) {
  each({
      {"{{timeago .}}", R"("2026-12-16T11:59:30Z")", "just now"},
      {"{{timeago .}}", R"("2026-12-16T11:59:00Z")", "1 minute ago"},
      {"{{timeago .}}", R"("2026-12-16T11:15:00Z")", "45 minutes ago"},
      {"{{timeago .}}", R"("2026-12-16T10:30:00Z")", "1 hour ago"},
      {"{{timeago .}}", R"("2026-12-14T12:00:00Z")", "2 days ago"},
      {"{{timeago .}}", R"("2026-10-16T12:00:00Z")", "2 months ago"},
      {"{{timeago .}}", R"("2023-12-16T12:00:00Z")", "3 years ago"},
      {"{{timeago .}}", R"("2026-12-16T13:00:00.25+02:00")", "59 minutes ago"},
      {"{{timeago .}}", R"("2030-01-01T00:00:00Z")", "just now"},
  });
  each_refused({{"{{timeago .}}", "\"yesterday\"", "yesterday"},
                {"{{timeago .}}", "\"2026-02-30T00:00:00Z\"", "2026-02-30"},
                {"{{timeago .}}", "3", "expected string"}});
}

TEST(CliTemplate, TimeFmtTakesGosLayouts) {
  each({
      {R"({{timefmt "2006-01-02 15:04:05" .}})", R"("2026-03-07T08:09:05Z")", "2026-03-07 08:09:05"},
      {R"({{timefmt "Mon, 02 Jan 2006 03:04:05 PM MST" .}})", R"("2026-03-07T18:09:05Z")", "Sat, 07 Mar 2026 06:09:05 PM UTC"},
      {R"({{timefmt "Monday January _2 06 3:4:5pm 1/2 002 __2" .}})", R"("2026-03-07T18:09:05Z")", "Saturday March  7 26 6:9:5pm 3/7 066  66"},
      {R"({{timefmt "Z07:00 -07:00 -0700 -07 Z0700 MST" .}})", R"("2026-03-07T18:09:05+05:30")", "+05:30 +05:30 +0530 +05 +0530 +0530"},
      {R"({{timefmt "Z07:00 -07:00" .}})", R"("2026-03-07T18:09:05Z")", "Z +00:00"},
      {R"({{timefmt "05.000 05.999 05.99 05,000" .}})", R"("2026-03-07T18:09:05.120Z")", "05.120 05.12 05.12 05,120"},
      {R"({{timefmt "05.999|" .}})", R"("2026-03-07T18:09:05Z")", "05|"},
      {R"({{timefmt "no layout here" .}})", R"("2026-03-07T18:09:05Z")", "no layout here"},
  });
  each_refused({{R"({{timefmt "2006" .}})", "\"x\"", "x"}});
}

TEST(CliTemplate, Colours) {
  each({
      {R"({{color "red" "a"}})", "null", "\x1b[0;31ma\x1b[0m"},
      {R"({{color "red+b" .}})", "3", "\x1b[0;1;31m3\x1b[0m"},
      {R"({{color "red+bh:blue+h" "a"}})", "null", "\x1b[0;1;91;104ma\x1b[0m"},
      {R"({{color "208+u:12" "a"}})", "null", "\x1b[0;4;38;5;208;48;5;12ma\x1b[0m"},
      {R"({{color "" "a"}})", "null", "a"},
      {R"({{autocolor "red" "a"}})", "null", "a"},
  });
  EXPECT_EQ(made(R"({{autocolor "green" "a"}})", "null", 80, true), "\x1b[0;32ma\x1b[0m");
}

TEST(CliTemplate, ALink) {
  each({
      {R"({{hyperlink .u .t}})", R"({"u":"https://x/1","t":"One"})", "\x1b]8;;https://x/1\x1b\\One\x1b]8;;\x1b\\"},
      {R"({{hyperlink .u ""}})", R"({"u":"https://x/1"})", "\x1b]8;;https://x/1\x1b\\https://x/1\x1b]8;;\x1b\\"},
  });
}

TEST(CliTemplate, TruncateIsToAWidth) {
  each({
      {"{{truncate 10 .}}", "\"abcdefghijklmnop\"", "abcdefg..."},
      {"{{truncate 4 .}}", "\"abcdefg\"", "abcd"},
      {"{{truncate 10 .}}|", "\"abc\"", "abc|"},
      {"{{truncate 10 .}}|", "null", "|"},
  });
  each_refused({{"{{truncate 10 .}}", "3", "invalid value; expected string, got"}});
}

TEST(CliTemplate, WordsOfStrings) {
  each({
      {R"({{contains "b" .}} {{hasPrefix "ab" .}} {{hasSuffix "ab" .}} {{replace "b" "x" .}})", "\"abcb\"", "true true false axcx"},
      {R"({{. | contains "zz"}})", "\"abcb\"", "false"},
      {R"({{regexMatch "^a.c+" .}} {{regexMatch "^b" .}} {{regexMatch "(?i)ABC" .}})", "\"abcc\"", "true false true"},
      // A character is one, however many bytes; `$` is the end of all of it.
      {R"({{regexMatch "^.$" .}})", "\"é\"", "true"},
      {R"({{regexMatch "^a$" "a\nb"}} {{regexMatch "a.b" "a\nb"}} {{regexMatch "(?m)^b$" "a\nb"}})", "null", "false false true"},
  });
  each_refused({{R"({{regexMatch "(" .}})", "\"a\"", "regexMatch"}, {R"({{contains "a" .}})", "3", "expected string"}});
}

// The pattern is the user's; the text is anyone's, and cannot hold the program.
TEST(CliTemplate, APatternThatWouldRunForEverIsStopped) {
  const std::string text = "\"" + std::string(5000, 'a') + "\"";
  const auto why = refusal(R"({{regexMatch "^(a|a|b)*(a|aa)*c$" .}})", text);
  EXPECT_NE(why.find("regexMatch"), std::string::npos) << why;
}

TEST(CliTemplate, ATableIsLaidOutToTheWidth) {
  const char* const json = R"([{"n":1,"t":"One","b":"a"},{"n":12,"t":"Two\nmore","b":null}])";
  EXPECT_EQ(made(R"({{range .}}{{tablerow (printf "#%v" .n) .t .b}}{{end}})", json), "#1   One     a\n#12  Two...  \n");
  EXPECT_EQ(made(R"({{range .}}{{tablerow .}}{{end}})", R"(["abcdefghijklmnop"])", 10), "abcdefg...\n");
  // It is drawn where it is asked for, and the next is another.
  EXPECT_EQ(made(R"({{tablerow "A" "B"}}{{tablerow "ccc" "d"}}{{tablerender}}--
{{tablerow "one"}})"),
            "A    B\nccc  d\n--\none\n");
  EXPECT_EQ(made("{{tablerender}}|"), "|");
}

// Colours and links take no room, and are closed where their text is cut.
TEST(CliTemplate, ATablesColoursTakeNoRoom) {
  EXPECT_EQ(made(R"({{tablerow (color "red" "a") "x"}}{{tablerow "bbb" "y"}})"), "\x1b[0;31ma\x1b[0m    x\nbbb  y\n");
  EXPECT_EQ(made(R"({{tablerow (color "red" "abcdefghijkl")}})", "null", 10), "\x1b[0;31mabcdefg...\x1b[0m\n");
}

TEST(CliTemplate, ARowOfAnotherLengthIsRefused) {
  EXPECT_NE(refusal(R"({{tablerow 1 2}}{{tablerow 1}})").find("tablerow: 1 values in a table of 2 columns"), std::string::npos);
}

TEST(CliTemplate, ATableGathersOverThePages) {
  const FixedClock wall;
  const Template read("{{range .}}{{tablerow .a .b}}{{end}}");
  std::string out;
  TemplateRun run(read, wall, 80, false, [&](std::string_view more) { out += more; });
  run.page(dannan::json::parse(R"([{"a":"x","b":1}])").value());
  EXPECT_EQ(out, "");
  run.page(dannan::json::parse(R"([{"a":"long","b":2}])").value());
  run.finish();
  EXPECT_EQ(out, "x     1\nlong  2\n");
}

// gh's own examples, `gh help formatting`.
TEST(CliTemplate, GhsExamplesPrintWhatGhSays) {
  EXPECT_EQ(made(R"({{range .}}{{tablerow (printf "#%v" .number | autocolor "green") .title .headRefName (timeago .updatedAt)}}{{end}})",
                 R"([{"number":123,"title":"A helpful contribution","headRefName":"contribution-branch","updatedAt":"2026-12-15T10:00:00Z"},
                     {"number":124,"title":"Improve the docs","headRefName":"docs-branch","updatedAt":"2026-12-14T10:00:00Z"}])"),
            "#123  A helpful contribution  contribution-branch  1 day ago\n"
            "#124  Improve the docs        docs-branch          2 days ago\n");
  EXPECT_EQ(
      made("{{printf \"#%v\" .number}} {{.title}}\n\n{{tablerow \"ASSIGNEE\" \"NAME\"}}{{range .assignees}}{{tablerow .login .name}}{{end}}{{tablerender}}\n"
           "{{tablerow \"REVIEWER\" \"STATE\"}}{{range .reviews}}{{tablerow .author.login .state}}{{end}}\n",
           R"({"number":3519,"title":"Add","assignees":[{"login":"mislav","name":"M"}],"reviews":[{"author":{"login":"mislav"},"state":"COMMENTED"}]})"),
      "#3519 Add\n\nASSIGNEE  NAME\nmislav    M\n\n\nREVIEWER  STATE\nmislav    COMMENTED\n");
}

TEST(CliTemplate, EveryFunctionIsNamed) {
  const auto all = " " + template_functions() + " ";
  for (const char* const name :
       {"and",      "or",          "not",     "eq",      "ne",       "lt",       "le",        "gt",        "ge",         "index",     "slice", "len",
        "print",    "printf",      "println", "html",    "js",       "urlquery", "call",      "autocolor", "color",      "hyperlink", "join",  "pluck",
        "tablerow", "tablerender", "timeago", "timefmt", "truncate", "contains", "hasPrefix", "hasSuffix", "regexMatch", "replace"})
    EXPECT_NE(all.find(std::string(" ") + name + " "), std::string::npos) << name;
}

}  // namespace
}  // namespace ilmarinen::cli
