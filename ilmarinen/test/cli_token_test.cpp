//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// `ilm token` (TODO/2026-12-14-ilm.md, "Administration"): whose tokens each
// command means, what it asks of the forge, and that a new token's text is all
// that standard output carries.

#include <gtest/gtest.h>

#include <map>

#include "ilmarinen/cli/token.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

using Reply = dannan::contract::Outcome<dannan::http::ClientResponse>;

struct FixedWall : dannan::contract::WallClock {
  // 2026-12-16T12:00:00Z.
  uint64_t unix_ms() const noexcept override { return 1797422400000; }
};

std::string user(const std::string& id, const std::string& name) {
  return R"({"id":")" + id + R"(","name":")" + name +
         R"(","full_name":"","email":"","admin":false,"state":"active","needs_rename":false,"created_at":"2026-12-14T12:00:00Z"})";
}

const std::string id(32, 'd');
const std::string token = R"("id":")" + id + R"(","user":"0a","name":"ci","scopes":["repo:read","repo:write"],"created_at":"2026-12-14T12:00:00Z")";

struct CliToken : ::testing::Test {
  testing::FakeEnvironment environment;
  testing::FakeFiles files;
  testing::FakeRequester requester;
  testing::FakeTerminal terminal;
  FixedWall wall;
  testing::FakeZone zone;
  testing::FakeVariables variables;
  const testing::FakeStack stack;
  Surroundings surroundings{wall, zone, variables, stack, testing::few_jq_limits};
  // By verb and URL; any other is not found.
  std::map<std::string, std::string> pages;
  std::map<std::string, std::string> next;

  CliToken() {
    environment.set["ILM_CONFIG_DIR"] = "/c";
    files.held["/c/hosts.yml"] = "h: {user: ada, users: {ada: {oauth_token: ilm_ada}}}\n";
    pages["GET https://h/api/v1/users?name=grace"] = "[" + user("0c", "grace") + "]";
    pages["GET https://h/api/v1/user"] = user("0a", "ada");
    requester.answer = [this](const dannan::http::ClientRequest& request) {
      dannan::http::ClientResponse out;
      out.url = request.url;
      const auto asked = std::string(boost::beast::http::to_string(request.method)) + " " + request.url;
      const auto found = pages.find(asked);
      out.status = found == pages.end() ? 404 : 200;
      out.body = found == pages.end() ? R"({"error":{"code":"not_found","message":"no such thing"}})" : found->second;
      if (const auto more = next.find(asked); more != next.end()) out.headers.set("Link", "<" + more->second + ">; rel=\"next\"");
      return Reply::success(std::move(out));
    };
  }
  int run(std::vector<std::string> words) {
    words.insert(words.begin(), "token");
    terminal.printed.clear();
    terminal.complained.clear();
    requester.asked.clear();
    Configuration configuration(environment, files);
    Forge forge(requester, configuration, "ilm/1");
    Command root;
    root.name = "ilm";
    root.commands.push_back(token_command(forge, configuration, files, terminal, surroundings));
    return dispatch(root, words, terminal);
  }
  // The requests that were not a GET.
  std::string changed() const {
    std::string out;
    for (const auto& each : requester.asked)
      if (each.method != dannan::http::Verb::get) out += std::string(boost::beast::http::to_string(each.method)) + " " + each.url + " " + each.body;
    return out;
  }
};

TEST_F(CliToken, OnesOwnAreListedUnlessAnotherIsNamed) {
  pages["GET https://h/api/v1/users/0a/tokens?per_page=30"] = "[{" + token + R"(,"expires_at":null},{)" + token + R"(,"expires_at":"2027-01-31T00:00:00Z"}])";
  EXPECT_EQ(run({"list"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, id + "\tci\trepo:read, repo:write\tnever\t2026-12-14T12:00:00Z\n" + id +
                                  "\tci\trepo:read, repo:write\t2027-01-31T00:00:00Z\t2026-12-14T12:00:00Z\n");
  EXPECT_EQ(run({"list", "--json", "scopes,name,expiresAt", "-L", "30"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, R"([{"expiresAt":null,"name":"ci","scopes":["repo:read","repo:write"]},)"
                              R"({"expiresAt":"2027-01-31T00:00:00Z","name":"ci","scopes":["repo:read","repo:write"]}])"
                              "\n");
  pages["GET https://h/api/v1/users/0c/tokens?per_page=30"] = "[]";
  terminal.out_terminal = true;
  EXPECT_EQ(run({"list", "--user", "grace"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, "\nThere are no tokens for @grace\n\n");
  for (const std::string body : {"{}", "[{}]", "nonsense"}) {
    pages["GET https://h/api/v1/users/0c/tokens?per_page=30"] = body;
    EXPECT_EQ(run({"list", "--user", "grace"}), 1) << body;
    EXPECT_NE(terminal.complained.find("something that is not a token"), std::string::npos) << terminal.complained;
  }
}

// Standard output is the text alone, once, on a terminal or off one.
TEST_F(CliToken, ANewTokensTextIsPrintedAloneAndOnce) {
  pages["POST https://h/api/v1/users/0c/tokens"] = "{" + token + R"(,"expires_at":null,"token":"ilm_made"})";
  EXPECT_EQ(run({"create", "ci", "--scope", "repo:read,repo:write", "-s", "repo:read", "--user", "grace"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), R"(POST https://h/api/v1/users/0c/tokens {"name":"ci","scopes":["repo:read","repo:write"]})");
  EXPECT_EQ(terminal.printed, "ilm_made\n");
  EXPECT_EQ(terminal.complained, "");
  terminal.out_terminal = true;
  EXPECT_EQ(run({"create", "ci", "--scope", "admin", "--expires-at", "2027-01-31T00:00:00Z", "--user", "grace"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), R"(POST https://h/api/v1/users/0c/tokens {"name":"ci","scopes":["admin"],"expires_at":"2027-01-31T00:00:00Z"})");
  EXPECT_EQ(terminal.printed, "ilm_made\n");
  EXPECT_EQ(terminal.complained, "Created token ci (" + id + ") for @grace. It is not shown again:\n");
}

// Refused before the forge is asked: a token made and not written would be one
// that nobody can use and somebody must revoke.
TEST_F(CliToken, ANewTokenIsNotWrittenToAFileOthersCanRead) {
  pages["POST https://h/api/v1/users/0c/tokens"] = "{" + token + R"(,"expires_at":null,"token":"ilm_made"})";
  terminal.out_exposed = true;
  EXPECT_EQ(run({"create", "ci", "--scope", "repo:read", "--user", "grace"}), 1);
  EXPECT_TRUE(requester.asked.empty());
  EXPECT_EQ(terminal.printed, "");
  EXPECT_NE(terminal.complained.find("--output"), std::string::npos) << terminal.complained;
}

// Whether standard output is a file others can read is then nothing to it.
TEST_F(CliToken, ANewTokenGoesToTheFileNamedAndNowhereElse) {
  pages["POST https://h/api/v1/users/0c/tokens"] = "{" + token + R"(,"expires_at":null,"token":"ilm_made"})";
  terminal.out_exposed = true;
  EXPECT_EQ(run({"create", "ci", "--scope", "repo:read", "--user", "grace", "--output", "token.txt"}), 0) << terminal.complained;
  EXPECT_EQ(files.held["token.txt"], "ilm_made\n");
  EXPECT_EQ(terminal.printed + terminal.complained, "");
  terminal.out_terminal = true;
  EXPECT_EQ(run({"create", "ci", "--scope", "repo:read", "--user", "grace", "-o", "other.txt"}), 0) << terminal.complained;
  EXPECT_EQ(files.held["other.txt"], "ilm_made\n");
  EXPECT_EQ(terminal.printed, "");
  EXPECT_EQ(terminal.complained, "Created token ci (" + id + ") for @grace. It is not shown again, and is in other.txt\n");
}

TEST_F(CliToken, ANameThatIsTakenIsLeftAndNoTokenIsMade) {
  pages["POST https://h/api/v1/users/0c/tokens"] = "{" + token + R"(,"expires_at":null,"token":"ilm_made"})";
  files.held["token.txt"] = "ilm_working\n";
  EXPECT_EQ(run({"create", "ci", "--scope", "repo:read", "--user", "grace", "--output", "token.txt"}), 1);
  EXPECT_TRUE(requester.asked.empty());
  EXPECT_EQ(files.held["token.txt"], "ilm_working\n");
  EXPECT_NE(terminal.complained.find("no token was created"), std::string::npos) << terminal.complained;
}

TEST_F(CliToken, WhatFailsAfterTheFileIsMadeLeavesNoFile) {
  EXPECT_EQ(run({"create", "ci", "--scope", "repo:read", "--user", "grace", "--output", "token.txt"}), 1);
  EXPECT_NE(changed(), "") << "the forge was to refuse it";
  EXPECT_FALSE(files.held.contains("token.txt"));
  // Made, and its text lost: which one to revoke is all there is left to say.
  pages["POST https://h/api/v1/users/0c/tokens"] = "{" + token + R"(,"expires_at":null,"token":"ilm_made"})";
  files.full = true;
  EXPECT_EQ(run({"create", "ci", "--scope", "repo:read", "--user", "grace", "--output", "token.txt"}), 1);
  EXPECT_NE(terminal.complained.find(id), std::string::npos) << terminal.complained;
  EXPECT_EQ(terminal.complained.find("ilm_made"), std::string::npos) << terminal.complained;
  EXPECT_FALSE(files.held.contains("token.txt"));
}

TEST_F(CliToken, WhatCannotBeMeantIsRefusedBeforeAnythingIsAsked) {
  using Words = std::vector<std::string>;
  for (const auto& wrong : {Words{"create"}, Words{"create", "ci"}, Words{"create", "ci", "--scope", "all"}, Words{"create", "ci", "--scope", ""},
                            Words{"create", "ci", "--scope", "admin", "--expires-at", "tomorrow"}, Words{"create", "ci", "--scope", "admin", "--output", ""},
                            Words{"create", "ci", "--scope", "admin", "--output", "-"}, Words{"revoke"}, Words{"revoke", "ci", "--yes"},
                            Words{"revoke", "../0123456789abcdef0123456789ab", "--yes"}, Words{"revoke", id}}) {
    EXPECT_NE(run(wrong), 0) << wrong.back();
    EXPECT_TRUE(requester.asked.empty()) << wrong.back();
  }
}

TEST_F(CliToken, ATokenIsRevokedOnceConfirmed) {
  const auto gone = "DELETE https://h/api/v1/users/0a/tokens/" + id;
  pages[gone] = "";
  EXPECT_EQ(run({"revoke", id, "--yes"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), gone + " ");
  EXPECT_EQ(terminal.printed, "");
  terminal.in_terminal = terminal.out_terminal = true;
  terminal.input = "\n";
  EXPECT_NE(run({"revoke", id}), 0);
  EXPECT_EQ(changed(), "") << "no is what nothing typed means";
  terminal.input = "y\n";
  EXPECT_EQ(run({"revoke", id}), 0) << terminal.complained;
  EXPECT_EQ(changed(), gone + " ");
}

}  // namespace
}  // namespace ilmarinen::cli
