//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// `ilm config` and the questions `ilm` asks, as `gh` has them
// (TODO/2026-12-14-ilm.md, "Conformance to gh").

#include <gtest/gtest.h>

#include "ilmarinen/cli/config.h"
#include "ilmarinen/cli/prompt.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

struct CliConfig : ::testing::Test {
  testing::FakeEnvironment environment;
  testing::FakeFiles files;
  testing::FakeTerminal terminal;

  CliConfig() {
    environment.set["ILM_CONFIG_DIR"] = "/c";
    files.held["/c/hosts.yml"] = "h: {user: ada, git_protocol: ssh, users: {ada: {oauth_token: t}}}\n";
  }
  int run(std::vector<std::string> words) {
    words.insert(words.begin(), "config");
    terminal.printed.clear();
    terminal.complained.clear();
    Configuration configuration(environment, files);
    Command root;
    root.name = "ilm";
    root.commands.push_back(config_command(configuration, terminal));
    return dispatch(root, words, terminal);
  }
};

TEST_F(CliConfig, ASettingIsPrintedForTheHostNamedOrForAll) {
  EXPECT_EQ(run({"get", "git_protocol"}), 0);
  EXPECT_EQ(terminal.printed, "https\n");
  EXPECT_EQ(run({"get", "git_protocol", "-h", "H"}), 0);
  EXPECT_EQ(terminal.printed, "ssh\n");
  EXPECT_EQ(run({"get", "editor"}), 0);
  EXPECT_EQ(terminal.printed, "");
  EXPECT_EQ(run({"get", "none"}), 1);
  EXPECT_EQ(terminal.complained, "could not find key \"none\"\n");
}

TEST_F(CliConfig, ASettingIsKept) {
  EXPECT_EQ(run({"set", "editor", "vim"}), 0);
  EXPECT_EQ(run({"get", "editor"}), 0);
  EXPECT_EQ(terminal.printed, "vim\n");
  EXPECT_EQ(run({"set", "git_protocol", "https", "--host", "h"}), 0);
  EXPECT_EQ(run({"get", "git_protocol", "--host", "h"}), 0);
  EXPECT_EQ(terminal.printed, "https\n");
}

TEST_F(CliConfig, AnUnknownKeyIsSetWithAWarningAndABadValueIsRefused) {
  EXPECT_EQ(run({"set", "colour", "red"}), 0);
  EXPECT_EQ(terminal.complained, "! warning: 'colour' is not a known configuration key\n");
  EXPECT_EQ(run({"get", "colour"}), 0);
  EXPECT_EQ(terminal.printed, "red\n");
  EXPECT_EQ(run({"set", "prompt", "maybe"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("failed to set \"prompt\" to \"maybe\": valid values are 'enabled', 'disabled'\n")) << terminal.complained;
}

TEST_F(CliConfig, EverySettingIsListed) {
  EXPECT_EQ(run({"list", "--host", "h"}), 0);
  EXPECT_EQ(terminal.printed,
            "git_protocol=ssh\neditor=\nprompt=enabled\npager=\napi.max_body=67108864\n"
            "jq.max_bytes=16777216\njq.max_depth=10000\njq.max_calls=10000\njq.max_value_depth=100000\n");
}

TEST_F(CliConfig, AQuestionNeedsATerminalOnBothSidesAndPromptsEnabled) {
  Configuration configuration(environment, files);
  EXPECT_FALSE(can_prompt(terminal, configuration));
  terminal.in_terminal = true;
  EXPECT_FALSE(can_prompt(terminal, configuration));
  terminal.out_terminal = true;
  EXPECT_TRUE(can_prompt(terminal, configuration));
  configuration.set("prompt", "disabled");
  EXPECT_FALSE(can_prompt(terminal, configuration));
}

TEST_F(CliConfig, AQuestionIsAskedUntilItHasAnAnswer) {
  terminal.input = "\n0\n3\n2x\n2\n";
  EXPECT_EQ(choose(terminal, "Which?", {"a", "b"}), 1U);
  EXPECT_TRUE(terminal.complained.starts_with("Which?\n  1. a\n  2. b\nChoose 1 to 2: ")) << terminal.complained;
  EXPECT_EQ(terminal.printed, "");
  EXPECT_THROW(choose(terminal, "Which?", {"a", "b"}), Cancelled);
}

}  // namespace
}  // namespace ilmarinen::cli
