//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// `ilm` with no command, its version and its help topics
// (TODO/2026-12-14-ilm.md, "Conformance to gh").

#include <gtest/gtest.h>

#include <algorithm>

#include "ilmarinen/cli/root.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

struct CliRoot : ::testing::Test {
  testing::FakeTerminal terminal;
  int run(const std::vector<std::string>& words) {
    terminal.printed.clear();
    terminal.complained.clear();
    Command leaf;
    leaf.name = "poke";
    leaf.summary = "Poke a thing";
    leaf.operands = "<thing>";
    leaf.flags = {{"hard", 'x', Flag::Kind::toggle, "", "Poke it hard"}};
    leaf.run = [](const Arguments&) { return 0; };
    Command group;
    group.name = "thing";
    group.summary = "Work with things";
    group.commands = {leaf};
    return dispatch(root_command("1.2.3", {group}, terminal), words, terminal);
  }
};

TEST_F(CliRoot, TheVersionIsACommandAndAFlag) {
  EXPECT_EQ(run({"--version"}), 0);
  EXPECT_EQ(terminal.printed, "ilm version 1.2.3\n");
  EXPECT_EQ(run({"version"}), 0);
  EXPECT_EQ(terminal.printed, "ilm version 1.2.3\n");
}

TEST_F(CliRoot, WithNoCommandItsHelpListsCommandsThenTopics) {
  EXPECT_EQ(run({}), 0);
  const auto commands = terminal.printed.find("AVAILABLE COMMANDS\n  thing:");
  const auto topics = terminal.printed.find("HELP TOPICS\n  environment:");
  EXPECT_NE(commands, std::string::npos) << terminal.printed;
  EXPECT_NE(topics, std::string::npos) << terminal.printed;
  EXPECT_LT(commands, topics);
  EXPECT_EQ(terminal.printed.find("  version:"), std::string::npos);
}

TEST_F(CliRoot, ATopicIsItsTextAlone) {
  for (const std::vector<std::string>& words : std::vector<std::vector<std::string>>{{"help", "exit-codes"}, {"exit-codes"}}) {
    EXPECT_EQ(run(words), 0);
    EXPECT_TRUE(terminal.printed.starts_with("ilm follows normal conventions regarding exit codes.\n")) << terminal.printed;
    EXPECT_EQ(terminal.printed.find("USAGE"), std::string::npos);
  }
  EXPECT_EQ(run({"help", "environment"}), 0);
  for (const char* const name : {"ILM_TOKEN", "ILM_HOST", "ILM_REPO", "ILM_CONFIG_DIR", "ILM_PAGER", "NO_COLOR", "CLICOLOR", "CLICOLOR_FORCE"})
    EXPECT_NE(terminal.printed.find(name), std::string::npos) << name;
}

TEST_F(CliRoot, FormattingTellsOfTheFlagsAndOfEveryFunction) {
  EXPECT_EQ(run({"help", "formatting"}), 0);
  for (const char* const name : {"--json", "--jq", "select/1", "sort_by/1", "@tsv", "--template", "tablerow", "timeago", "autocolor", "hyperlink"})
    EXPECT_NE(terminal.printed.find(name), std::string::npos) << name;
  size_t widest = 0;
  for (size_t at = 0; at < terminal.printed.size();) {
    const auto end = std::min(terminal.printed.find('\n', at), terminal.printed.size());
    widest = std::max(widest, end - at);
    at = end + 1;
  }
  EXPECT_LE(widest, 90U);
}

TEST_F(CliRoot, TheReferenceHasEveryCommandWithItsFlags) {
  EXPECT_EQ(run({"help", "reference"}), 0);
  EXPECT_EQ(terminal.printed,
            "ilm thing <command> [flags]\n\n  Work with things\n\n"
            "ilm thing poke <thing> [flags]\n\n  Poke a thing\n\n  -x, --hard   Poke it hard\n\n");
}

TEST_F(CliRoot, AnUnknownCommandIsToldOfTheCommandsAlone) {
  EXPECT_EQ(run({"frob"}), 1);
  EXPECT_EQ(terminal.complained, "unknown command \"frob\" for \"ilm\"\n\nUsage:  ilm <command> [flags]\n\nAvailable commands:\n  thing\n");
}

}  // namespace
}  // namespace ilmarinen::cli
