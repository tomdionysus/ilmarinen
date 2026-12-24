//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// ilm's manual pages are made from its own command tree at build time, as
// gh's are, one a command and one a help topic, so that no page tells of a
// command or a flag that does not exist (Tom, 2026-12-22: 0.1.2 passes
// lintian with no exception; TODO/2026-12-14-ilm.md, "Conformance to gh").

#include <gtest/gtest.h>

#include <algorithm>

#include "ilmarinen/cli/command.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

struct CliManual : ::testing::Test {
  Command root;
  testing::FakeTerminal terminal;
  testing::FakeFiles files;

  CliManual() {
    Command list{.name = "list",
                 .aliases = {"ls"},
                 .summary = "List repositories",
                 .description = "List the repositories of an owner.\n.a line that roff would take for a request\nC:\\path",
                 .operands = "[<owner>]",
                 .most = 1,
                 .flags = {{"limit", 'L', Flag::Kind::value, "int", "Most to list"}, {"public", 0, Flag::Kind::toggle, "", "Only public ones"}},
                 .json_fields = {"url", "name"},
                 .examples = "$ ilm repo list --limit 5"};
    list.run = [](const Arguments&) { return 0; };
    Command secret{.name = "secret", .summary = "Not for people", .hidden = true};
    secret.run = [](const Arguments&) { return 0; };
    const Command repo{.name = "repo", .summary = "Work with repositories", .commands = {list, secret}};
    const Command topic{.name = "environment", .summary = "Environment variables", .description = "NO_COLOR: set to turn colour off\n", .topic = true};
    root = {.name = "ilm", .summary = "Work with the forge", .version = "ilm version 9.8.7\n", .commands = {repo, topic}};
  }

  static const ManualPage& page(const std::vector<ManualPage>& pages, const std::string& name) {
    const auto found = std::find_if(pages.begin(), pages.end(), [&](const ManualPage& each) { return each.name == name; });
    if (found == pages.end()) throw std::runtime_error("no page " + name);
    return *found;
  }
};

TEST_F(CliManual, EachCommandAndTopicHasAPageAndNothingHiddenHasOne) {
  std::vector<std::string> names;
  for (const auto& each : manual_pages(root, "9.8.7")) names.push_back(each.name);
  EXPECT_EQ(names, (std::vector<std::string>{"ilm", "ilm-repo", "ilm-repo-list", "ilm-environment"}));
}

TEST_F(CliManual, ACommandsPageSaysWhatItsHelpSays) {
  const auto pages = manual_pages(root, "9.8.7");
  const std::string& text = page(pages, "ilm-repo-list").text;
  EXPECT_TRUE(text.starts_with(".TH \"ILM\\-REPO\\-LIST\" \"1\" \"\" \"ilm 9.8.7\" \"ilm manual\"\n")) << text;
  EXPECT_NE(text.find(".SH NAME\nilm\\-repo\\-list \\- List repositories\n"), std::string::npos) << text;
  EXPECT_NE(text.find(".SH SYNOPSIS\n\\fBilm repo list [<owner>] [flags]\\fR\n"), std::string::npos) << text;
  EXPECT_NE(text.find(".SH DESCRIPTION\n.nf\nList the repositories of an owner.\n"), std::string::npos) << text;
  EXPECT_NE(text.find(".SH ALIASES\n.nf\nilm repo ls\n.fi\n"), std::string::npos) << text;
  EXPECT_NE(text.find(".SH OPTIONS\n.TP\n\\fB\\-L\\fR, \\fB\\-\\-limit\\fR \\fIint\\fR\nMost to list\n.TP\n\\fB\\-\\-public\\fR\nOnly public ones\n"),
            std::string::npos)
      << text;
  EXPECT_NE(text.find(".SH OPTIONS INHERITED FROM PARENT COMMANDS\n.TP\n\\fB\\-\\-help\\fR\nShow help for command\n"), std::string::npos) << text;
  EXPECT_NE(text.find(".SH JSON FIELDS\nname, url\n"), std::string::npos) << text;
  EXPECT_NE(text.find(".SH EXAMPLE\n.nf\n$ ilm repo list \\-\\-limit 5\n.fi\n"), std::string::npos) << text;
  EXPECT_NE(text.find(".SH SEE ALSO\n\\fBilm\\-repo\\fR(1)\n"), std::string::npos) << text;
}

// Text that roff would read as a request or an escape is written as text.
TEST_F(CliManual, HelpTextIsEscapedForRoff) {
  const auto pages = manual_pages(root, "9.8.7");
  const std::string& text = page(pages, "ilm-repo-list").text;
  EXPECT_NE(text.find("\n\\&.a line that roff would take for a request\nC:\\epath\n"), std::string::npos) << text;
  EXPECT_EQ(text.find("\n.a line"), std::string::npos) << text;
}

// A group's page leads to its commands; a topic's page is its text.
TEST_F(CliManual, AGroupLeadsToItsCommandsAndATopicIsItsText) {
  const auto pages = manual_pages(root, "9.8.7");
  const std::string& group = page(pages, "ilm-repo").text;
  EXPECT_NE(group.find(".SH SEE ALSO\n\\fBilm\\fR(1), \\fBilm\\-repo\\-list\\fR(1)\n"), std::string::npos) << group;
  EXPECT_EQ(group.find("secret"), std::string::npos) << group;
  const std::string& top = page(pages, "ilm").text;
  EXPECT_NE(top.find(".SH SEE ALSO\n\\fBilm\\-repo\\fR(1), \\fBilm\\-environment\\fR(1)\n"), std::string::npos) << top;
  const std::string& topic = page(pages, "ilm-environment").text;
  EXPECT_NE(topic.find(".SH NAME\nilm\\-environment \\- Environment variables\n"), std::string::npos) << topic;
  EXPECT_NE(topic.find(".SH DESCRIPTION\n.nf\nNO_COLOR: set to turn colour off\n.fi\n"), std::string::npos) << topic;
  EXPECT_EQ(topic.find(".SH SYNOPSIS"), std::string::npos) << topic;
}

// `ilm manuals <directory>`, which the build runs, writes each page as
// <name>.1 there, and is itself in no help and has no page.
TEST_F(CliManual, TheBuildWritesEachPageThroughTheHiddenCommand) {
  root.commands.push_back(manuals_command(root, "9.8.7", files));
  EXPECT_EQ(dispatch(root, {"manuals", "out"}, terminal), 0) << terminal.complained;
  std::vector<std::string> written;
  for (const auto& [path, _] : files.held) written.push_back(path);
  EXPECT_EQ(written, (std::vector<std::string>{"out/ilm-environment.1", "out/ilm-repo-list.1", "out/ilm-repo.1", "out/ilm.1"}));
  EXPECT_EQ(files.held["out/ilm-repo-list.1"], page(manual_pages(root, "9.8.7"), "ilm-repo-list").text);
  EXPECT_EQ(dispatch(root, {"manuals"}, terminal), 1);
  terminal.printed.clear();
  EXPECT_EQ(dispatch(root, {}, terminal), 0);
  EXPECT_EQ(terminal.printed.find("manuals"), std::string::npos) << terminal.printed;
}

}  // namespace
}  // namespace ilmarinen::cli
