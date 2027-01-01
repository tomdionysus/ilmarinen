//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Long output through a pager, as `gh` has it (docs/ilm.md, "Long output"):
// which program is the pager, how its words and environment are made, when it is
// not used, and what its user leaving it early does to the command.

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "ilmarinen/cli/api.h"
#include "ilmarinen/cli/node.h"
#include "ilmarinen/cli/pager.h"
#include "ilmarinen/cli/repo.h"
#include "ilmarinen/cli/token.h"
#include "ilmarinen/cli/user.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

using Words = std::vector<std::string>;
using Reply = dannan::contract::Outcome<dannan::http::ClientResponse>;

struct CliPager : ::testing::Test {
  testing::FakeEnvironment environment;
  testing::FakeVariables variables;
  testing::FakeFiles files;
  testing::FakeTerminal terminal;
  testing::FakePager pager;
  testing::FakeRequester requester;
  testing::FakeRunner git;
  testing::FakeWall wall;
  testing::FakeZone zone;
  testing::FakeStack stack;
  dannan::test::SteppedTime time;
  testing::FakePause pause{time};
  Surroundings surroundings{wall, zone, variables, stack, testing::few_jq_limits};
  Configuration configuration{environment, files};
  Forge forge{requester, configuration, "ilm/1"};
  PagedTerminal paged{terminal, pager, environment, variables, configuration};

  CliPager() {
    environment.set["ILM_CONFIG_DIR"] = "/c";
    files.held["/c/hosts.yml"] = "h: {user: ada, users: {ada: {oauth_token: ilm_ada}}}\n";
    terminal.out_terminal = true;
  }
  // A command that prints two lines, paged; its status is 3.
  int print() {
    return paged.paged([this] {
      paged.out("one\n");
      paged.out("two\n");
      return 3;
    });
  }
  // The words the pager was started with; none when it was not.
  Words used() {
    pager.started.clear();
    print();
    return pager.started.empty() ? Words{} : pager.started.front();
  }
  Command root() {
    Command out;
    out.name = "ilm";
    out.commands.push_back(api_command(forge, files, paged, surroundings, [](const std::string&) { return std::string(); }));
    out.commands.push_back(repo_command(forge, configuration, environment, paged, git, surroundings, "ilm"));
    out.commands.push_back(user_command(forge, configuration, paged, surroundings));
    out.commands.push_back(token_command(forge, configuration, files, paged, surroundings));
    out.commands.push_back(node_command(forge, configuration, environment, paged, git, pause, time, surroundings));
    page_output(out, paged);
    return out;
  }
  int run(const Words& words) { return dispatch(root(), words, paged); }
  // Five pages of JSON.
  void answer_in_pages() {
    requester.answer = [this](const dannan::http::ClientRequest& request) {
      dannan::http::ClientResponse out;
      out.url = request.url;
      out.status = 200;
      out.headers.set("Content-Type", "application/json");
      if (requester.asked.size() < 5) out.headers.set("Link", "<https://h/api/v1/users?after=1>; rel=\"next\"");
      out.body = R"([{"name":"ada"}])";
      return Reply::success(std::move(out));
    };
  }
};

TEST(CliShellWords, AreSplitAsAShellSplitsThem) {
  EXPECT_EQ(shell_words("less"), (Words{"less"}));
  EXPECT_EQ(shell_words("  less\t-R  +G\n"), (Words{"less", "-R", "+G"}));
  EXPECT_EQ(shell_words(R"('/my programs/less' "-P a \" b" c\ d)"), (Words{"/my programs/less", "-P a \" b", "c d"}));
  EXPECT_EQ(shell_words(R"('a\b' x"y"'z' "" '')"), (Words{"a\\b", "xyz", "", ""}));
  EXPECT_EQ(shell_words("less # -R\n-S a#b"), (Words{"less", "-S", "a#b"}));
  EXPECT_EQ(shell_words("$HOME/less *"), (Words{"$HOME/less", "*"}));
  EXPECT_EQ(shell_words(" \t "), Words{});
  EXPECT_EQ(shell_words(""), Words{});
  for (const char* const open : {"less '", "less \"-R", "less \\", "\"a\\"}) EXPECT_THROW(shell_words(open), std::runtime_error) << open;
}

TEST_F(CliPager, IsIlmPagerThenTheSettingThenPager) {
  EXPECT_EQ(used(), Words{});
  environment.set["PAGER"] = "more";
  EXPECT_EQ(used(), Words{"more"});
  configuration.set("pager", "less -S");
  EXPECT_EQ(used(), (Words{"less", "-S"}));
  environment.set["ILM_PAGER"] = "most";
  EXPECT_EQ(used(), Words{"most"});
}

TEST_F(CliPager, AnEmptyIlmPagerPagesNothingAndAnEmptySettingIsNone) {
  environment.set["PAGER"] = "more";
  configuration.set("pager", "");
  EXPECT_EQ(used(), Words{"more"});
  configuration.set("pager", "less");
  environment.set["ILM_PAGER"] = "";
  EXPECT_EQ(used(), Words{});
  EXPECT_TRUE(terminal.printed.ends_with("one\ntwo\n")) << terminal.printed;
}

TEST_F(CliPager, NeitherCatNorSpacesIsOne) {
  for (const char* const none : {"cat", " ", "# less"}) {
    environment.set["ILM_PAGER"] = none;
    EXPECT_EQ(used(), Words{}) << none;
  }
  EXPECT_EQ(terminal.complained, "");
  environment.set["ILM_PAGER"] = "cat -n";
  EXPECT_EQ(used(), (Words{"cat", "-n"}));
}

TEST_F(CliPager, IsNotUsedOffATerminal) {
  environment.set["ILM_PAGER"] = "less";
  terminal.out_terminal = false;
  EXPECT_EQ(print(), 3);
  EXPECT_TRUE(pager.started.empty());
  EXPECT_EQ(terminal.printed, "one\ntwo\n");
}

TEST_F(CliPager, HasTheOutputAndIsWaitedForOnce) {
  environment.set["ILM_PAGER"] = "less";
  EXPECT_EQ(print(), 3);
  EXPECT_EQ(pager.started.size(), 1U);
  EXPECT_EQ(pager.shown, "one\ntwo\n");
  EXPECT_EQ(pager.finished, 1U);
  EXPECT_EQ(terminal.printed, "");
  paged.out("after\n");
  EXPECT_EQ(terminal.printed, "after\n");
}

TEST_F(CliPager, IsNotStartedForNoOutput) {
  environment.set["ILM_PAGER"] = "less";
  EXPECT_EQ(paged.paged([this] {
    paged.out("");
    return 0;
  }),
            0);
  EXPECT_TRUE(pager.started.empty());
  EXPECT_EQ(pager.finished, 0U);
}

TEST_F(CliPager, HasLessAndLvSetWhereTheyAreNotAndNoPagerOfItsOwn) {
  environment.set["ILM_PAGER"] = "less";
  variables.set = {{"PAGER", "more"}, {"HOME", "/h"}};
  print();
  EXPECT_EQ(pager.environment, (std::map<std::string, std::string>{{"HOME", "/h"}, {"LESS", "FRX"}, {"LV", "-c"}}));
  variables.set = {{"LESS", ""}, {"LV", "-Ou8"}};
  print();
  EXPECT_EQ(pager.environment, variables.set);
}

TEST_F(CliPager, OneThatCannotStartIsToldOfAndTheOutputIsPrinted) {
  environment.set["ILM_PAGER"] = "les";
  pager.broken = "cannot run les: No such file or directory";
  EXPECT_EQ(print(), 3);
  EXPECT_EQ(terminal.complained, "failed to start pager: cannot run les: No such file or directory\n");
  EXPECT_EQ(terminal.printed, "one\ntwo\n");
  EXPECT_EQ(pager.finished, 0U);
  terminal.complained.clear();
  pager.broken.reset();
  environment.set["ILM_PAGER"] = "less '";
  EXPECT_EQ(print(), 3);
  EXPECT_TRUE(terminal.complained.starts_with("failed to start pager: ")) << terminal.complained;
}

TEST_F(CliPager, LeftEarlyIsNoFailure) {
  environment.set["ILM_PAGER"] = "less";
  pager.enough = 1;
  EXPECT_EQ(print(), 0);
  EXPECT_EQ(pager.shown, "one\n");
  EXPECT_EQ(pager.finished, 1U);
  EXPECT_EQ(terminal.complained, "");
}

TEST_F(CliPager, AFailureIsHandedOnOnceItHasEnded) {
  environment.set["ILM_PAGER"] = "less";
  EXPECT_THROW(paged.paged([this]() -> int {
    paged.out("one\n");
    throw std::out_of_range("this one");
  }),
               std::out_of_range);
  EXPECT_EQ(pager.finished, 1U);
}

// gh pages `api`, `repo list` and `repo view`; ilm's other lists follow.
TEST_F(CliPager, TheCommandsThatPage) {
  std::vector<std::string> found;
  const std::function<void(const Command&, const std::string&)> look = [&](const Command& at, const std::string& path) {
    if (at.pages && at.pages(Arguments(at.flags, {}))) found.push_back(path);
    for (const auto& each : at.commands) look(each, path + " " + each.name);
  };
  look(root(), "ilm");
  std::sort(found.begin(), found.end());
  EXPECT_EQ(found, (std::vector<std::string>{"ilm api", "ilm node claims", "ilm node copies", "ilm node peers", "ilm node refill", "ilm repo list",
                                             "ilm repo view", "ilm token list", "ilm user list"}));
}

TEST_F(CliPager, AnAnswerIsPagedUnlessItIsSilent) {
  answer_in_pages();
  environment.set["ILM_PAGER"] = "less";
  EXPECT_EQ(run({"api", "users"}), 0) << terminal.complained;
  EXPECT_NE(pager.shown.find("ada"), std::string::npos) << pager.shown;
  EXPECT_EQ(terminal.printed, "");
  pager.started.clear();
  EXPECT_EQ(run({"api", "users", "--silent", "--include"}), 0) << terminal.complained;
  EXPECT_TRUE(pager.started.empty());
  EXPECT_NE(terminal.printed, "");
}

TEST_F(CliPager, HelpIsNotPaged) {
  environment.set["ILM_PAGER"] = "less";
  EXPECT_EQ(run({"api", "--help"}), 0);
  EXPECT_TRUE(pager.started.empty());
}

// However the pages are printed, no more of them are asked for.
TEST_F(CliPager, LeavingItStopsTheRequests) {
  answer_in_pages();
  environment.set["ILM_PAGER"] = "less";
  pager.enough = 1;
  for (const Words& how : {Words{}, Words{"--jq", ".[].name"}, Words{"--jq", "try .[].name catch 1"}, Words{"--template", "{{range .}}{{.name}}{{end}}"}}) {
    pager.shown.clear();
    requester.asked.clear();
    Words words{"api", "users", "--paginate"};
    words.insert(words.end(), how.begin(), how.end());
    EXPECT_EQ(run(words), 0) << terminal.complained;
    EXPECT_EQ(requester.asked.size(), 2U) << (how.empty() ? "" : how.back());
    EXPECT_EQ(terminal.complained, "");
  }
}

// A check that did not pass is never an exit code of 0, read to its end or not.
TEST_F(CliPager, ACheckLeftEarlyKeepsItsExitCode) {
  requester.answer = [](const dannan::http::ClientRequest& request) {
    dannan::http::ClientResponse out;
    out.url = request.url;
    out.status = 200;
    out.body = R"({"node":")" + std::string(32, 'a') + R"(","complete":false,"named":9,"unclaimed":2,"spaces":[]})";
    return Reply::success(std::move(out));
  };
  environment.set["ILM_PAGER"] = "less";
  for (const size_t enough : {std::string::npos, size_t{1}, size_t{0}}) {
    pager.enough = enough;
    pager.shown.clear();
    EXPECT_EQ(run({"node", "claims"}), 1) << enough;
  }
  EXPECT_EQ(pager.finished, 3U);
}

}  // namespace
}  // namespace ilmarinen::cli
