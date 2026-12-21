//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Questions are asked on standard error and read from standard input, and the
// end of input is the user stopping the command, never an answer
// (TODO/2026-12-14-ilm.md, "Conformance to gh").

#include <gtest/gtest.h>

#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/prompt.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

TEST(CliPrompt, ConfirmTakesYesNoOrItsDefault) {
  testing::FakeTerminal terminal;
  terminal.input = "\n\nY\nno\nperhaps\nyes\n";
  EXPECT_TRUE(confirm(terminal, "Sure?", true));
  EXPECT_FALSE(confirm(terminal, "Sure?", false));
  EXPECT_EQ(terminal.complained, "Sure? (Y/n) Sure? (y/N) ");
  EXPECT_TRUE(confirm(terminal, "Sure?", false));
  EXPECT_FALSE(confirm(terminal, "Sure?", true));
  EXPECT_TRUE(confirm(terminal, "Sure?", false));
  EXPECT_THROW(confirm(terminal, "Sure?", true), Cancelled);
  EXPECT_EQ(terminal.printed, "");
}

TEST(CliPrompt, AskForTakesALineOrItsDefault) {
  testing::FakeTerminal terminal;
  terminal.input = "\nmine\n";
  EXPECT_EQ(ask_for(terminal, "Name", "origin"), "origin");
  EXPECT_EQ(ask_for(terminal, "Name", ""), "mine");
  EXPECT_EQ(terminal.complained, "Name (origin) Name ");
  EXPECT_THROW(ask_for(terminal, "Name", "origin"), Cancelled);
}

TEST(CliPrompt, ConfirmByTypingWaitsForTheTextItself) {
  testing::FakeTerminal terminal;
  terminal.input = "\nada\nAda/Notes\nleft";
  confirm_by_typing(terminal, "ada/notes");
  EXPECT_EQ(terminal.input, "left");
  EXPECT_THROW(confirm_by_typing(terminal, "ada/notes"), Cancelled);
}

}  // namespace
}  // namespace ilmarinen::cli
