//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// `--json`, `--jq` and `--template` are as `gh` has them (TODO/2026-12-14-ilm.md,
// "Conformance to gh" and "--template"): the fields named, the filter, the
// template, and what is printed.

#include <gtest/gtest.h>

#include "ilmarinen/cli/json_output.h"
#include "ilmarinen/cli/table.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

struct CliJsonOutput : ::testing::Test {
  testing::FakeTerminal terminal;
  testing::FakeWall wall;
  testing::FakeZone zone;
  testing::FakeVariables variables;
  testing::FakeStack stack;
  Surroundings surroundings{wall, zone, variables, stack, testing::few_jq_limits};

  std::optional<JsonOutput> read(const std::vector<std::string>& words) {
    return JsonOutput::asked(Arguments(json_flags(true), words), {"name", "id"}, surroundings);
  }
  std::string refusal(const std::vector<std::string>& words) {
    try {
      read(words);
    } catch (const std::runtime_error& error) {
      return error.what();
    }
    return "none";
  }
  std::string print(const std::vector<std::string>& words, const char* json) {
    terminal.printed.clear();
    const auto asked = read(words);
    if (!asked) return "not asked";
    asked->print(*dannan::json::parse(json), terminal, surroundings);
    return terminal.printed;
  }
};

TEST_F(CliJsonOutput, NothingIsAskedForWithoutTheFlag) {
  EXPECT_FALSE(read({}).has_value());
  EXPECT_EQ(refusal({"--jq", "."}), "cannot use `--jq` without specifying `--json`");
  EXPECT_EQ(refusal({"-q", "."}), "cannot use `--jq` without specifying `--json`");
}

TEST_F(CliJsonOutput, TheFieldsAreThoseNamed) {
  const auto asked = read({"--json", "id,name"});
  ASSERT_TRUE(asked.has_value());
  EXPECT_EQ(asked->fields(), (std::vector<std::string>{"id", "name"}));
  EXPECT_EQ(refusal({"--json", "id,x"}), "Unknown JSON field: \"x\"\nAvailable fields:\n  id\n  name");
}

TEST_F(CliJsonOutput, ItIsOneLineButOnATerminal) {
  EXPECT_EQ(print({"--json", "id"}, R"([{"id":1}])"), "[{\"id\":1}]\n");
  terminal.out_terminal = true;
  EXPECT_EQ(print({"--json", "id"}, R"([{"id":1}])"), "[\n  {\n    \"id\": 1\n  }\n]\n");
}

TEST_F(CliJsonOutput, AFilterPrintsEachResult) {
  EXPECT_EQ(print({"--json", "name", "-q", ".[].name"}, R"([{"name":"a"},{"name":"b"}])"), "a\nb\n");
  terminal.out_terminal = true;
  EXPECT_EQ(print({"--json", "id", "--jq", ".[]"}, R"([{"id":1}])"), "{\n  \"id\": 1\n}\n");
}

TEST_F(CliJsonOutput, AFilterIsReadBeforeTheCommandRuns) { EXPECT_NE(refusal({"--json", "id", "--jq", ".["}), "none"); }

// A name on the forge is another person's text.
TEST_F(CliJsonOutput, AnEscapeInAResultIsShownNotSent) { EXPECT_EQ(print({"--json", "name", "-q", ".name"}, R"({"name":"a\u001b]0;b"})"), "a^[]0;b\n"); }

TEST_F(CliJsonOutput, AnEscapeOnTheErrorStreamIsShownNotSent) {
  EXPECT_EQ(print({"--json", "name", "-q", ".name | stderr | empty"}, R"({"name":"a\u001b]0;b"})"), "");
  EXPECT_EQ(terminal.complained, "a^[]0;b");
}

TEST_F(CliJsonOutput, ATemplateNeedsTheJsonFlag) {
  EXPECT_EQ(refusal({"--template", "{{.}}"}), "cannot use `--template` without specifying `--json`");
  EXPECT_EQ(refusal({"-t", "{{.}}"}), "cannot use `--template` without specifying `--json`");
}

TEST_F(CliJsonOutput, ATemplatePrintsWhatItSays) {
  EXPECT_EQ(print({"--json", "name", "-t", "{{range .}}{{.name}}:{{end}}"}, R"([{"name":"a"},{"name":"b"}])"), "a:b:");
  EXPECT_EQ(print({"--json", "id", "--template", "{{.id}} at {{timefmt \"2006\" \"2026-01-02T00:00:00Z\"}}"}, R"({"id":7})"), "7 at 2026");
}

// As gh's exporter: a filter is used where both are given.
TEST_F(CliJsonOutput, AFilterIsUsedBeforeATemplate) { EXPECT_EQ(print({"--json", "name", "-q", ".name", "-t", "{{.name}}!"}, R"({"name":"a"})"), "a\n"); }

TEST_F(CliJsonOutput, ATemplateIsReadBeforeTheCommandRuns) {
  EXPECT_EQ(refusal({"--json", "id", "-t", "{{.id"}).rfind("template: line 1: ", 0), 0U);
  EXPECT_EQ(refusal({"--json", "id", "-t", "{{nosuch .id}}"}).rfind("template: line 1: ", 0), 0U);
}

// The forge's text has its escapes shown; the template's own colours are drawn.
TEST_F(CliJsonOutput, OnlyATemplatesOwnEscapesReachTheTerminal) {
  EXPECT_EQ(print({"--json", "name", "-t", "{{.name}}"}, R"({"name":"a\u001b]0;b"})"), "a^[]0;b");
  EXPECT_EQ(print({"--json", "name", "-t", "{{range $k, $v := .name}}{{$k}}{{end}}"}, R"({"name":{"\u001bk":1}})"), "^[k");
  EXPECT_EQ(print({"--json", "name", "-t", "{{color \"red\" .name}}"}, R"({"name":"a\u001bb"})"), "\x1b[0;31ma^[b\x1b[0m");
}

TEST_F(CliJsonOutput, AutocolorColoursWhereTheTerminalHasColour) {
  EXPECT_EQ(print({"--json", "name", "-t", "{{autocolor \"red\" .name}}"}, R"({"name":"a"})"), "a");
  terminal.colours = true;
  EXPECT_EQ(print({"--json", "name", "-t", "{{autocolor \"red\" .name}}"}, R"({"name":"a"})"), "\x1b[0;31ma\x1b[0m");
}

// go-gh's template: its table is always in columns, to the terminal's width, or
// 80 off one, and drawn at the end where tablerender did not draw it.
TEST_F(CliJsonOutput, ATemplatesTableIsInColumnsToTheTerminalsWidth) {
  const std::vector<std::string> words = {"--json", "name", "-t", "{{range .}}{{tablerow .name \"x\"}}{{end}}"};
  const char* json = R"([{"name":"one"},{"name":"abcdefghijkl"}])";
  EXPECT_EQ(print(words, json), "one           x\nabcdefghijkl  x\n");
  terminal.out_terminal = true;
  terminal.columns = 12;
  const auto narrow = laid_out({{"one", "x"}, {"abcdefghijkl", "x"}}, 12);
  EXPECT_NE(narrow, "one           x\nabcdefghijkl  x\n");
  EXPECT_EQ(print(words, json), narrow);
}

TEST_F(CliJsonOutput, WithoutShorthandsTheirLettersAreTheCommandsOwn) {
  for (const auto& flag : json_flags(false)) EXPECT_EQ(flag.shorthand, 0) << flag.name;
}

}  // namespace
}  // namespace ilmarinen::cli
