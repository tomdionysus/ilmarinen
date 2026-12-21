//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// `--json` and `--jq` are as `gh` has them (TODO/2026-12-14-ilm.md,
// "Conformance to gh"): the fields named, the filter, and what is printed.

#include <gtest/gtest.h>

#include "ilmarinen/cli/json_output.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

struct CliJsonOutput : ::testing::Test {
  testing::FakeTerminal terminal;

  static std::optional<JsonOutput> read(const std::vector<std::string>& words) { return JsonOutput::asked(Arguments(json_flags(true), words), {"name", "id"}); }
  static std::string refusal(const std::vector<std::string>& words) {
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
    asked->print(*dannan::json::parse(json), terminal);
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

TEST_F(CliJsonOutput, WithoutShorthandsTheirLettersAreTheCommandsOwn) {
  for (const auto& flag : json_flags(false)) EXPECT_EQ(flag.shorthand, 0) << flag.name;
}

}  // namespace
}  // namespace ilmarinen::cli
