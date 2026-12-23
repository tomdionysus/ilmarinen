//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// `ilm auth` behaves as `gh auth` does but for the browser
// (TODO/2026-12-14-ilm.md, "Conformance to gh"): what each command says and
// keeps, and where a token may and may not go.

#include <gtest/gtest.h>

#include <map>

#include "ilmarinen/cli/auth.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

using Reply = dannan::contract::Outcome<dannan::http::ClientResponse>;

struct CliAuth : ::testing::Test {
  testing::FakeEnvironment environment;
  testing::FakeFiles files;
  testing::FakeRequester requester;
  testing::FakeTerminal terminal;
  testing::FakeRunner runner;
  testing::FakeWall wall;
  testing::FakeZone zone;
  testing::FakeVariables variables;
  const testing::FakeStack stack;
  Surroundings surroundings{wall, zone, variables, stack, testing::few_jq_limits};
  std::string self = "/usr/bin/ilm";
  // Whose each token is. One that begins "ilm_down" reaches no forge.
  std::map<std::string, std::string> owners{{"ilm_ada", "ada"}, {"ilm_bob", "bob"}, {"ilm_env", "eve"}};
  std::string scopes = "repo, user";

  CliAuth() {
    environment.set["ILM_CONFIG_DIR"] = "/c";
    requester.answer = [this](const dannan::http::ClientRequest& request) {
      const std::string token = std::string(request.headers[boost::beast::http::field::authorization]).substr(7);
      if (token == "ilm_down") return Reply::failure(dannan::contract::Fault::unavailable, "no route");
      dannan::http::ClientResponse out;
      out.url = request.url;
      const auto found = owners.find(token);
      out.status = found == owners.end() ? 401 : 200;
      out.body = found == owners.end() ? R"({"error":{"code":"unauthorized","message":"bad token"}})" : R"({"name":")" + found->second + R"("})";
      out.headers.set("X-OAuth-Scopes", scopes);
      return Reply::success(std::move(out));
    };
  }
  void two_accounts() { files.held["/c/hosts.yml"] = "h: {user: ada, users: {ada: {oauth_token: ilm_ada}, bob: {oauth_token: ilm_bob}}}\n"; }
  void two_hosts() {
    files.held["/c/hosts.yml"] = "h: {user: ada, users: {ada: {oauth_token: ilm_ada}}}\no: {user: bob, users: {bob: {oauth_token: ilm_bob}}}\n";
  }
  int run(std::vector<std::string> words) {
    words.insert(words.begin(), "auth");
    terminal.printed.clear();
    terminal.complained.clear();
    Configuration configuration(environment, files);
    Forge forge(requester, configuration, "ilm/1");
    Command root;
    root.name = "ilm";
    root.commands.push_back(auth_command(forge, configuration, terminal, runner, surroundings, self));
    return dispatch(root, words, terminal);
  }
  std::string token_of(const std::string& host, const std::string& user) {
    Configuration configuration(environment, files);
    const auto token = configuration.token(host, user);
    if (!token) return "none";
    const auto bytes = token->text.reveal();
    return {bytes.begin(), bytes.end()};
  }
  std::string active(const std::string& host) {
    Configuration configuration(environment, files);
    for (const auto& each : configuration.accounts(host))
      if (each.active) return each.user;
    return "none";
  }
};

TEST_F(CliAuth, ATokenOnStandardInputIsAskedOfItsForgeThenKept) {
  terminal.input = "  ilm_ada\n";
  EXPECT_EQ(run({"login", "-h", "H:8443", "--with-token", "-p", "ssh"}), 0);
  ASSERT_EQ(requester.asked.size(), 1U);
  EXPECT_EQ(requester.asked[0].url, "https://h:8443/api/v1/user");
  EXPECT_EQ(token_of("h:8443", "ada"), "ilm_ada");
  EXPECT_EQ(active("h:8443"), "ada");
  EXPECT_NE(files.held["/c/hosts.yml"].find("git_protocol: ssh"), std::string::npos);
  EXPECT_EQ(terminal.printed + terminal.complained, "");
}

TEST_F(CliAuth, ATokenItsForgeRefusesIsNotKept) {
  terminal.input = "ilm_bad";
  EXPECT_EQ(run({"login", "-h", "h", "--with-token"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("error validating token: HTTP 401")) << terminal.complained;
  EXPECT_EQ(terminal.complained.find("ilm_bad"), std::string::npos);
  for (const char* const bad : {"", "two words", "a\nb"}) {
    terminal.input = bad;
    EXPECT_EQ(run({"login", "-h", "h", "--with-token"}), 1) << bad;
  }
  EXPECT_EQ(requester.asked.size(), 1U);
  EXPECT_EQ(files.written, 0U);
}

TEST_F(CliAuth, LoginNeedsAHostAndATokenToRead) {
  EXPECT_EQ(run({"login", "-h", "h"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("`--with-token` required")) << terminal.complained;
  EXPECT_EQ(run({"login", "--with-token"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("`--hostname` required")) << terminal.complained;
  EXPECT_EQ(run({"login", "-h", "h", "--with-token", "-p", "ftp"}), 1);
  EXPECT_TRUE(requester.asked.empty());
}

TEST_F(CliAuth, WhatTheEnvironmentHoldsIsNotChanged) {
  two_accounts();
  environment.set["ILM_TOKEN"] = "ilm_env";
  const std::string using_it = "The value of the ILM_TOKEN environment variable is being used for authentication.\n";
  terminal.input = "ilm_ada";
  EXPECT_EQ(run({"login", "--with-token"}), 1);
  EXPECT_EQ(terminal.complained, using_it + "To have ilm store credentials instead, first clear the value from the environment.\n");
  EXPECT_EQ(run({"logout", "-u", "ada"}), 1);
  EXPECT_EQ(terminal.complained, using_it + "To erase credentials stored by ilm, first clear the value from the environment.\n");
  EXPECT_EQ(run({"switch"}), 1);
  EXPECT_EQ(terminal.complained, using_it + "To have ilm manage credentials instead, first clear the value from the environment.\n");
  EXPECT_EQ(files.written, 0U);
}

TEST_F(CliAuth, StatusShowsEachAccountTheActiveFirstAndItsTokenMasked) {
  two_accounts();
  EXPECT_EQ(run({"switch"}), 0);
  EXPECT_EQ(run({"status"}), 0);
  EXPECT_EQ(terminal.printed,
            "h\n"
            "  Logged in to h account bob (/c/hosts.yml)\n"
            "  - Active account: true\n"
            "  - Git operations protocol: https\n"
            "  - Token: ilm_***\n"
            "  - Token scopes: 'repo', 'user'\n"
            "\n"
            "  Logged in to h account ada (/c/hosts.yml)\n"
            "  - Active account: false\n"
            "  - Git operations protocol: https\n"
            "  - Token: ilm_***\n"
            "  - Token scopes: 'repo', 'user'\n");
  scopes = "";
  EXPECT_EQ(run({"status", "--active", "--show-token"}), 0);
  EXPECT_EQ(terminal.printed,
            "h\n"
            "  Logged in to h account bob (/c/hosts.yml)\n"
            "  - Active account: true\n"
            "  - Git operations protocol: https\n"
            "  - Token: ilm_bob\n"
            "  - Token scopes: none\n");
}

TEST_F(CliAuth, StatusFailsWhenAnAccountDoesAndSaysWhatToDo) {
  two_hosts();
  owners.erase("ilm_bob");
  EXPECT_EQ(run({"status"}), 1);
  EXPECT_EQ(terminal.printed, "");
  EXPECT_TRUE(
      terminal.complained.ends_with("\n\no\n"
                                    "  X Failed to log in to o account bob (/c/hosts.yml)\n"
                                    "  - Active account: true\n"
                                    "  - The token in /c/hosts.yml is invalid.\n"
                                    "  - To re-authenticate, run: ilm auth login --with-token -h o\n"
                                    "  - To forget about this account, run: ilm auth logout -h o -u bob\n"))
      << terminal.complained;
  EXPECT_EQ(run({"status", "-h", "h"}), 0);
}

TEST_F(CliAuth, AForgeThatCannotBeReachedIsNotATokenRefused) {
  files.held["/c/hosts.yml"] = "h: {user: ada, users: {ada: {oauth_token: ilm_down}}}\n";
  EXPECT_EQ(run({"status"}), 1);
  EXPECT_EQ(terminal.complained.find("invalid"), std::string::npos) << terminal.complained;
  EXPECT_NE(terminal.complained.find("  - Error: "), std::string::npos) << terminal.complained;
}

TEST_F(CliAuth, StatusOfATokenFromTheEnvironment) {
  two_accounts();
  environment.set["ILM_TOKEN"] = "ilm_env";
  EXPECT_EQ(run({"status", "--active"}), 0);
  EXPECT_TRUE(terminal.printed.starts_with("h\n  Logged in to h account eve (ILM_TOKEN)\n  - Active account: true\n")) << terminal.printed;
  files.held.clear();
  environment.set["ILM_HOST"] = "o";
  environment.set["ILM_TOKEN"] = "ilm_bad";
  EXPECT_EQ(run({"status"}), 1);
  EXPECT_EQ(terminal.complained, "o\n  X Failed to log in to o using token (ILM_TOKEN)\n  - Active account: true\n  - The token in ILM_TOKEN is invalid.\n");
}

TEST_F(CliAuth, StatusWithNobodySignedIn) {
  EXPECT_EQ(run({"status"}), 1);
  EXPECT_EQ(terminal.complained, "You are not logged into any hosts. To log in, run: ilm auth login --with-token -h <hostname>\n");
  two_hosts();
  EXPECT_EQ(run({"status", "-h", "p"}), 1);
  EXPECT_EQ(terminal.complained, "You are not logged into any accounts on p\n");
}

TEST_F(CliAuth, StatusAsJson) {
  two_hosts();
  owners.erase("ilm_bob");
  EXPECT_EQ(run({"status", "--json", "hosts"}), 0);
  EXPECT_TRUE(terminal.printed.starts_with(
      R"({"hosts":{"h":[{"state":"success","active":true,"host":"h","login":"ada","tokenSource":"/c/hosts.yml","scopes":"repo, user","gitProtocol":"https"}],"o":[{"state":"error","error":"HTTP 401)"))
      << terminal.printed;
  EXPECT_EQ(terminal.printed.find("ilm_"), std::string::npos);
  EXPECT_EQ(run({"status", "--json", "hosts", "-t", "-h", "h"}), 0);
  EXPECT_NE(terminal.printed.find(R"("token":"ilm_ada")"), std::string::npos);
  EXPECT_EQ(run({"status", "--json", "x"}), 1);
  EXPECT_EQ(terminal.complained, "Unknown JSON field: \"x\"\nAvailable fields:\n  hosts\n");
  EXPECT_EQ(run({"status", "--json"}), 1);
  EXPECT_EQ(terminal.complained, "Specify one or more comma-separated fields for `--json`:\n  hosts\n");
}

TEST_F(CliAuth, StatusAsJsonFiltered) {
  two_hosts();
  EXPECT_EQ(run({"status", "--json", "hosts", "--jq", ".hosts.h[].login"}), 0);
  EXPECT_EQ(terminal.printed, "ada\n");
  EXPECT_EQ(run({"status", "--jq", "."}), 1);
  EXPECT_EQ(terminal.complained, "cannot use `--jq` without specifying `--json`\n");
}

TEST_F(CliAuth, LoggingOutForgetsTheAccountAndAnotherBecomesActive) {
  two_accounts();
  EXPECT_EQ(run({"logout", "-u", "ada"}), 0);
  EXPECT_EQ(terminal.complained, "Logged out of h account ada\nSwitched active account for h to bob\n");
  EXPECT_EQ(token_of("h", "ada"), "none");
  EXPECT_EQ(run({"logout"}), 0);
  EXPECT_EQ(terminal.complained, "Logged out of h account bob\n");
  EXPECT_EQ(run({"logout"}), 1);
  EXPECT_EQ(terminal.complained, "not logged in to any hosts\n");
}

TEST_F(CliAuth, WhichAccountMustBePlain) {
  two_hosts();
  for (const std::string command : {"logout", "switch"}) {
    EXPECT_EQ(run({command, "-h", "p"}), 1);
    EXPECT_EQ(terminal.complained, "not logged in to p\n");
    EXPECT_EQ(run({command, "-h", "h", "-u", "bob"}), 1);
    EXPECT_EQ(terminal.complained, "not logged in to h account bob\n");
    EXPECT_EQ(run({command, "-u", "cy"}), 1);
    EXPECT_EQ(terminal.complained, "no accounts matched that criteria\n");
    EXPECT_EQ(run({command}), 1);
    EXPECT_EQ(terminal.complained, "unable to determine which account to " + std::string(command == "logout" ? "log out of" : "switch to") +
                                       ", please specify `--hostname` and `--user`\n");
  }
  EXPECT_EQ(files.written, 0U);
  terminal.in_terminal = terminal.out_terminal = true;
  terminal.input = "2\n";
  EXPECT_EQ(run({"logout"}), 0);
  EXPECT_NE(terminal.complained.find("What account do you want to log out of?\n  1. ada (h) - active\n  2. bob (o) - active\n"), std::string::npos)
      << terminal.complained;
  EXPECT_EQ(active("o"), "none");
}

TEST_F(CliAuth, SwitchingBetweenTwoNeedsNoName) {
  two_accounts();
  EXPECT_EQ(run({"switch"}), 0);
  EXPECT_EQ(terminal.complained, "Switched active account for h to bob\n");
  EXPECT_EQ(active("h"), "bob");
  EXPECT_EQ(run({"switch"}), 0);
  EXPECT_EQ(active("h"), "ada");
  EXPECT_EQ(run({"switch", "-u", "bob"}), 0);
  EXPECT_EQ(active("h"), "bob");
}

TEST_F(CliAuth, TheTokenIsPrintedForTheAccountNamed) {
  two_accounts();
  EXPECT_EQ(run({"token"}), 0);
  EXPECT_EQ(terminal.printed, "ilm_ada\n");
  EXPECT_EQ(run({"token", "-u", "bob"}), 0);
  EXPECT_EQ(terminal.printed, "ilm_bob\n");
  EXPECT_EQ(run({"token", "-h", "o"}), 1);
  EXPECT_EQ(terminal.complained, "no oauth token found for o\n");
  EXPECT_EQ(run({"token", "-u", "cy"}), 1);
  EXPECT_EQ(terminal.complained, "no oauth token found for h account cy\n");
}

TEST_F(CliAuth, GitIsSetUpToAskIlmForEachHost) {
  using Ran = std::vector<std::vector<std::string>>;
  two_hosts();
  EXPECT_EQ(run({"setup-git"}), 0);
  EXPECT_EQ(runner.ran, (Ran{{"git", "config", "--global", "--replace-all", "credential.https://h.helper", ""},
                             {"git", "config", "--global", "--add", "credential.https://h.helper", "!/usr/bin/ilm auth git-credential"},
                             {"git", "config", "--global", "--replace-all", "credential.https://o.helper", ""},
                             {"git", "config", "--global", "--add", "credential.https://o.helper", "!/usr/bin/ilm auth git-credential"}}));
  runner.ran.clear();
  self = "/o'b $x/ilm";
  EXPECT_EQ(run({"setup-git", "-h", "p", "--force"}), 0);
  ASSERT_EQ(runner.ran.size(), 2U);
  EXPECT_EQ(runner.ran[1].back(), "!'/o'\\''b $x/ilm' auth git-credential");
  runner.answers = {{3, ""}};
  EXPECT_EQ(run({"setup-git", "-h", "h"}), 1);
  EXPECT_EQ(terminal.complained, "failed to set up git credential helper: git config ended with status 3\n");
}

TEST_F(CliAuth, GitIsNotSetUpForAHostNobodyIsSignedInTo) {
  EXPECT_EQ(run({"setup-git"}), 1);
  EXPECT_EQ(terminal.complained, "You are not logged into any hosts. Run ilm auth login --with-token to authenticate.\n");
  EXPECT_EQ(run({"setup-git", "-h", "p"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("You are not logged into the host \"p\".")) << terminal.complained;
  EXPECT_EQ(run({"setup-git", "--force"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("`--force` must be used in conjunction with `--hostname`")) << terminal.complained;
  EXPECT_TRUE(runner.ran.empty());
}

TEST_F(CliAuth, GitIsGivenTheActiveAccountsToken) {
  two_accounts();
  const std::string answer = "protocol=https\nhost=h\nusername=ada\npassword=ilm_ada\n";
  for (const char* const asked : {"protocol=https\nhost=h\n\n", "url=https://h/ada/engine.git\n", "url=https://ADA@h/x\n",
                                  "capability[]=authtype\nprotocol=https\nhost=h\nusername=Ada\n"}) {
    terminal.input = asked;
    EXPECT_EQ(run({"git-credential", "get"}), 0) << asked;
    EXPECT_EQ(terminal.printed, answer) << asked;
  }
  environment.set["ILM_TOKEN"] = "ilm_env";
  terminal.input = "protocol=https\nhost=h\n";
  EXPECT_EQ(run({"git-credential", "get"}), 0);
  EXPECT_EQ(terminal.printed, "protocol=https\nhost=h\nusername=x-access-token\npassword=ilm_env\n");
}

TEST_F(CliAuth, GitIsToldNothingOfAnotherHostUserOrProtocol) {
  two_accounts();
  for (const char* const asked : {"protocol=http\nhost=h\n", "protocol=https\nhost=o\n", "protocol=https\nhost=h\nusername=bob\n", "protocol=https\n", ""}) {
    terminal.input = asked;
    EXPECT_EQ(run({"git-credential", "get"}), 1) << asked;
    EXPECT_EQ(terminal.printed + terminal.complained, "") << asked;
  }
  EXPECT_EQ(run({"git-credential", "store"}), 0);
  EXPECT_EQ(run({"git-credential", "erase"}), 0);
  EXPECT_EQ(run({"git-credential", "frob"}), 1);
  EXPECT_EQ(terminal.complained, "ilm auth git-credential: \"frob\" operation not supported\n");
  EXPECT_EQ(files.written, 0U);
}

}  // namespace
}  // namespace ilmarinen::cli
