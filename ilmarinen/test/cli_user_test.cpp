//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// `ilm user` has the shape of gh's groups (TODO/2026-12-14-ilm.md,
// "Administration"): what each command asks of the forge, which addresses users
// by id, and what it prints on a terminal and off one.

#include <gtest/gtest.h>

#include <map>

#include "ilmarinen/cli/user.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

using Reply = dannan::contract::Outcome<dannan::http::ClientResponse>;

struct FixedWall : dannan::contract::WallClock {
  // 2026-12-16T12:00:00Z.
  uint64_t unix_ms() const noexcept override { return 1797422400000; }
};

std::string user(const std::string& id, const std::string& name, const std::string& admin = "false", const std::string& state = "active") {
  return R"({"id":")" + id + R"(","name":")" + name + R"(","full_name":"","email":")" + name + R"(@h","admin":)" + admin + R"(,"state":")" + state +
         R"(","needs_rename":false,"created_at":"2026-12-14T12:00:00Z"})";
}

struct CliUser : ::testing::Test {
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

  CliUser() {
    environment.set["ILM_CONFIG_DIR"] = "/c";
    files.held["/c/hosts.yml"] = "h: {user: ada, users: {ada: {oauth_token: ilm_ada}}}\n";
    pages["GET https://h/api/v1/users?name=grace"] = "[" + user("0c", "grace") + "]";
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
    words.insert(words.begin(), "user");
    terminal.printed.clear();
    terminal.complained.clear();
    requester.asked.clear();
    Configuration configuration(environment, files);
    Forge forge(requester, configuration, "ilm/1");
    Command root;
    root.name = "ilm";
    root.commands.push_back(user_command(forge, configuration, terminal, surroundings));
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

TEST_F(CliUser, AListForAProgramIsTabsAndWholeTimes) {
  pages["GET https://h/api/v1/users?per_page=30"] = "[" + user("0a", "ada", "true") + "," + user("0c", "grace", "false", "suspended") + "]";
  EXPECT_EQ(run({"list"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, "ada\t\tada@h\tadmin, active\t2026-12-14T12:00:00Z\ngrace\t\tgrace@h\tsuspended\t2026-12-14T12:00:00Z\n");
  EXPECT_EQ(run({"list", "--json", "login,isAdmin,state"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, R"([{"isAdmin":true,"login":"ada","state":"ACTIVE"},{"isAdmin":false,"login":"grace","state":"SUSPENDED"}])"
                              "\n");
}

TEST_F(CliUser, AListCutShortForATerminalSaysItIs) {
  terminal.out_terminal = true;
  pages["GET https://h/api/v1/users?per_page=1"] = "[" + user("0a", "ada") + "]";
  next["GET https://h/api/v1/users?per_page=1"] = "https://h/api/v1/users?per_page=1&after=0a";
  EXPECT_EQ(run({"list", "-L", "1"}), 0) << terminal.complained;
  EXPECT_TRUE(terminal.printed.starts_with("\nShowing the first 1 users on h\n\nNAME ")) << terminal.printed;
  EXPECT_NE(terminal.printed.find("about 2 days ago"), std::string::npos) << terminal.printed;
  EXPECT_EQ(requester.asked.size(), 1u);
}

TEST_F(CliUser, AUserIsViewedByNameAndOneselfWithout) {
  EXPECT_EQ(run({"view", "Grace"}), 1) << "the fake knows only the name as it is";
  pages["GET https://h/api/v1/users?name=Grace"] = pages["GET https://h/api/v1/users?name=grace"];
  EXPECT_EQ(run({"view", "Grace"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, "name:\tgrace\nfull name:\t\nemail:\tgrace@h\ninfo:\tactive\ncreated:\t2026-12-14T12:00:00Z\n");
  pages["GET https://h/api/v1/user"] = user("0a", "ada", "true");
  EXPECT_EQ(run({"view", "--json", "id"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, "{\"id\":\"0a\"}\n");
}

// What a forge answers to the name is not taken on trust: one that does not
// know the parameter lists everyone, and the wrong user must not be deleted.
TEST_F(CliUser, OnlyTheUserOfThatNameIsTaken) {
  auto& page = pages["GET https://h/api/v1/users?name=grace"];
  page = "[]";
  EXPECT_EQ(run({"delete", "grace", "--yes"}), 1);
  EXPECT_NE(terminal.complained.find("no user \"grace\" on h"), std::string::npos) << terminal.complained;
  page = "[" + user("0a", "ada") + "]";
  EXPECT_EQ(run({"delete", "grace", "--yes"}), 1);
  EXPECT_NE(terminal.complained.find("h does not find users by name"), std::string::npos) << terminal.complained;
  for (const std::string body : {"{}", "[{}]", "nonsense"}) {
    page = body;
    EXPECT_EQ(run({"delete", "grace", "--yes"}), 1) << body;
    EXPECT_NE(terminal.complained.find("something that is not a user"), std::string::npos) << terminal.complained;
  }
  EXPECT_EQ(changed(), "");
}

TEST_F(CliUser, AUserIsCreatedWithWhatItsFlagsSay) {
  pages["POST https://h/api/v1/users"] = user("0c", "grace");
  EXPECT_EQ(run({"create", "grace"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), R"(POST https://h/api/v1/users {"name":"grace"})");
  EXPECT_EQ(terminal.printed, "");
  terminal.out_terminal = true;
  EXPECT_EQ(run({"create", "grace", "--full-name", "Grace Hopper", "--email", "grace@h", "--admin"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), R"(POST https://h/api/v1/users {"full_name":"Grace Hopper","email":"grace@h","admin":true,"name":"grace"})");
  EXPECT_EQ(terminal.printed, "Created user grace on h\n");
  EXPECT_NE(run({"create"}), 0);
  EXPECT_EQ(changed(), "");
}

TEST_F(CliUser, AnEditChangesOnlyWhatItIsGiven) {
  pages["PATCH https://h/api/v1/users/0c"] = user("0c", "hopper");
  EXPECT_EQ(run({"edit", "grace", "--name", "hopper", "--admin=false", "--state", "suspended"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), R"(PATCH https://h/api/v1/users/0c {"admin":false,"name":"hopper","state":"suspended"})");
  EXPECT_EQ(run({"edit", "grace", "--email", ""}), 0) << terminal.complained;
  EXPECT_EQ(changed(), R"(PATCH https://h/api/v1/users/0c {"email":""})");
  using Words = std::vector<std::string>;
  for (const auto& wrong : {Words{"edit", "grace"}, Words{"edit"}, Words{"edit", "grace", "--state", "gone"}}) {
    EXPECT_NE(run(wrong), 0);
    EXPECT_TRUE(requester.asked.empty()) << "refused before anything is asked";
  }
}

TEST_F(CliUser, AUserIsDeletedOnceItsNameIsTypedOrYesIsSaid) {
  pages["DELETE https://h/api/v1/users/0c"] = "";
  EXPECT_NE(run({"delete", "grace"}), 0);
  EXPECT_TRUE(requester.asked.empty());
  EXPECT_EQ(run({"delete", "grace", "--yes"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), "DELETE https://h/api/v1/users/0c ");
  terminal.in_terminal = terminal.out_terminal = true;
  terminal.input = "ada\n";
  EXPECT_NE(run({"delete", "grace"}), 0);
  EXPECT_EQ(changed(), "") << "another name, then no more input";
  terminal.input = "grace\n";
  EXPECT_EQ(run({"delete", "grace"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), "DELETE https://h/api/v1/users/0c ");
  EXPECT_NE(terminal.printed.find("Deleted user grace\n"), std::string::npos) << terminal.printed;
}

}  // namespace
}  // namespace ilmarinen::cli
