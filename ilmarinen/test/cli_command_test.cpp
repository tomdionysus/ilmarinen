//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A command line finds its command, and its help, its failures and its exit
// status are as `gh` has them (TODO/2026-12-14-ilm.md, "Conformance to gh").

#include <gtest/gtest.h>

#include "ilmarinen/cli/command.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

struct CliCommand : ::testing::Test {
  testing::FakeTerminal terminal;
  std::vector<std::string> given;
  std::function<int()> act = [] { return 0; };

  int run(const std::vector<std::string>& words) {
    Command login{.name = "login",
                  .summary = "Log in",
                  .flags = {{"hostname", 'h', Flag::Kind::value, "", "The host"}, {"web", 0, Flag::Kind::toggle, "", "Use the web"}}};
    login.examples = "$ ilm auth login";
    login.run = [&](const Arguments& arguments) {
      given = {arguments.value("hostname").value_or("")};
      return act();
    };
    Command secret{.name = "git-credential", .summary = "For git", .operands = "<operation>", .least = 1, .most = 1, .hidden = true};
    secret.run = [&](const Arguments& arguments) {
      given = arguments.positional();
      return act();
    };
    const Command root{.name = "ilm", .summary = "Work with the forge", .commands = {{.name = "auth", .summary = "Sign in", .commands = {login, secret}}}};
    return dispatch(root, words, terminal);
  }
};

TEST_F(CliCommand, TheWordsFindTheCommandAndItsFlagsFollow) {
  act = [] { return 7; };
  EXPECT_EQ(run({"auth", "login", "-h", "git.example.org"}), 7);
  EXPECT_EQ(given, std::vector<std::string>{"git.example.org"});
  EXPECT_EQ(terminal.printed + terminal.complained, "");
}

TEST_F(CliCommand, AGroupAloneAndHelpPrintHelpOnStandardOutput) {
  EXPECT_EQ(run({}), 0);
  EXPECT_NE(terminal.printed.find("USAGE\n  ilm <command> [flags]\n"), std::string::npos) << terminal.printed;
  EXPECT_NE(terminal.printed.find("  auth:          Sign in\n"), std::string::npos) << terminal.printed;
  terminal.printed.clear();
  EXPECT_EQ(run({"auth"}), 0);
  EXPECT_EQ(terminal.printed.find("git-credential"), std::string::npos) << terminal.printed;
  terminal.printed.clear();
  EXPECT_EQ(run({"auth", "login", "--help"}), 0);
  const std::string asked = terminal.printed;
  EXPECT_NE(asked.find("FLAGS\n  -h, --hostname string   The host\n      --web               Use the web\n"), std::string::npos) << asked;
  EXPECT_NE(asked.find("EXAMPLES\n  $ ilm auth login\n"), std::string::npos) << asked;
  terminal.printed.clear();
  EXPECT_EQ(run({"help", "auth", "login"}), 0);
  EXPECT_EQ(terminal.printed, asked);
  EXPECT_EQ(terminal.complained, "");
  EXPECT_TRUE(given.empty());
}

TEST_F(CliCommand, HelpListsWhatJsonMayName) {
  Command root;
  root.name = "ilm";
  Command list;
  list.name = "list";
  list.summary = "List things";
  list.json_fields = {"name", "id"};
  list.run = [](const Arguments&) { return 0; };
  root.commands = {list};
  EXPECT_EQ(dispatch(root, {"list", "--help"}, terminal), 0);
  EXPECT_NE(terminal.printed.find("JSON FIELDS\n  id, name\n\n"), std::string::npos) << terminal.printed;
}

TEST_F(CliCommand, AWrongWordOrFlagFailsWithTheUsage) {
  EXPECT_EQ(run({"nope"}), 1);
  EXPECT_EQ(terminal.complained, "unknown command \"nope\" for \"ilm\"\n\nUsage:  ilm <command> [flags]\n\nAvailable commands:\n  auth\n");
  terminal.complained.clear();
  EXPECT_EQ(run({"auth", "login", "--nope"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("unknown flag: --nope\n\nUsage:  ilm auth login [flags]\n\nFlags:\n")) << terminal.complained;
  EXPECT_EQ(terminal.printed, "");
}

TEST_F(CliCommand, TheWrongNumberOfArgumentsFailsInGhsWords) {
  EXPECT_EQ(run({"auth", "git-credential"}), 1);
  EXPECT_EQ(terminal.complained, "accepts 1 arg(s), received 0\n");
  EXPECT_EQ(run({"auth", "git-credential", "get"}), 0);
  EXPECT_EQ(given, std::vector<std::string>{"get"});
}

TEST_F(CliCommand, EachFailureHasGhsExitStatus) {
  act = []() -> int { throw std::runtime_error("it broke"); };
  EXPECT_EQ(run({"auth", "login"}), 1);
  act = []() -> int { throw SignInNeeded("sign in first"); };
  EXPECT_EQ(run({"auth", "login"}), 4);
  EXPECT_EQ(terminal.complained, "it broke\nsign in first\n");
  act = []() -> int { throw Cancelled(); };
  EXPECT_EQ(run({"auth", "login"}), 2);
  EXPECT_EQ(terminal.complained, "it broke\nsign in first\n");
}

// "ls" is "list": found, run and spoken of as the one command.
TEST(CliCommandAlias, AnotherWordForACommandRunsIt) {
  testing::FakeTerminal terminal;
  Command root;
  root.name = "ilm";
  Command list;
  list.name = "list";
  list.aliases = {"ls"};
  list.summary = "List";
  list.most = 1;
  size_t ran = 0;
  list.run = [&](const Arguments& arguments) {
    ran += arguments.positional().size();
    return 0;
  };
  root.commands.push_back(list);
  EXPECT_EQ(dispatch(root, {"ls", "x"}, terminal), 0) << terminal.complained;
  EXPECT_EQ(dispatch(root, {"list", "x"}, terminal), 0);
  EXPECT_EQ(ran, 2U);
  EXPECT_EQ(dispatch(root, {"ls", "--help"}, terminal), 0);
  EXPECT_NE(terminal.printed.find("USAGE\n  ilm list\n\nALIASES\n  ilm ls\n\n"), std::string::npos) << terminal.printed;
}

}  // namespace
}  // namespace ilmarinen::cli
