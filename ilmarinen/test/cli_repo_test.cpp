//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// `ilm repo` behaves as `gh repo` does (TODO/2026-12-14-ilm.md, "Conformance
// to gh"): which repository each command means, what it asks of the forge and
// what it prints, on a terminal and off one.

#include <gtest/gtest.h>

#include <map>

#include "ilmarinen/cli/repo.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

using Reply = dannan::contract::Outcome<dannan::http::ClientResponse>;

struct FixedWall : dannan::contract::WallClock {
  // 2026-12-16T12:00:00Z.
  uint64_t unix_ms() const noexcept override { return 1797422400000; }
};

std::string repo(const std::string& name, const std::string& visibility = "private", const std::string& description = "") {
  return R"({"id":"0a","owner":{"kind":"user","id":"0b","name":"ada"},"name":")" + name + R"(","full_name":"ada/)" + name + R"(","visibility":")" + visibility +
         R"(","description":")" + description +
         R"(","default_branch":"main","object_format":"sha1","created_at":"2026-12-14T12:00:00Z","clone_url":"https://h/ada/)" + name + R"(.git"})";
}

const std::string no_readme = R"({"error":{"code":"not_found","message":"README not found"}})";

// A README as the forge gives it: `content` is base64.
std::string readme(const std::string& content, const std::string& encoding = "base64") {
  return R"({"type":"file","name":"README.md","path":"README.md","sha":"0c","size":9000000,"encoding":")" + encoding + R"(","content":")" + content + R"("})";
}

struct CliRepo : ::testing::Test {
  testing::FakeEnvironment environment;
  testing::FakeFiles files;
  testing::FakeRequester requester;
  testing::FakeTerminal terminal;
  testing::FakeRunner runner;
  FixedWall wall;
  testing::FakeZone zone;
  testing::FakeVariables variables;
  const testing::FakeStack stack;
  Surroundings surroundings{wall, zone, variables, stack, testing::few_jq_limits};
  struct Page {
    std::string body;
    std::string next = {};
    unsigned status = 200;
  };
  // By URL, after its verb unless that is GET; any other is not found.
  std::map<std::string, Page> pages;

  CliRepo() {
    environment.set["ILM_CONFIG_DIR"] = "/c";
    files.held["/c/hosts.yml"] = "h: {user: ada, users: {ada: {oauth_token: ilm_ada}}}\n";
    pages["https://h/api/v1/user"] = {R"({"name":"ada"})"};
    requester.answer = [this](const dannan::http::ClientRequest& request) {
      dannan::http::ClientResponse out;
      out.url = request.url;
      const auto verb = std::string(boost::beast::http::to_string(request.method));
      const auto found = pages.find((verb == "GET" ? "" : verb + " ") + request.url);
      out.status = found == pages.end() ? 404 : found->second.status;
      out.body = found == pages.end() ? R"({"error":{"code":"not_found","message":"no such thing"}})" : found->second.body;
      if (found != pages.end() && !found->second.next.empty()) out.headers.set("Link", "<" + found->second.next + ">; rel=\"next\"");
      return Reply::success(std::move(out));
    };
  }
  int run(std::vector<std::string> words) {
    words.insert(words.begin(), "repo");
    terminal.printed.clear();
    terminal.complained.clear();
    requester.asked.clear();
    runner.ran.clear();
    Configuration configuration(environment, files);
    Forge forge(requester, configuration, "ilm/1");
    Command root;
    root.name = "ilm";
    root.commands.push_back(repo_command(forge, configuration, environment, terminal, runner, surroundings, "/bin/ilm"));
    return dispatch(root, words, terminal);
  }
  // The one request that was not a GET.
  std::string changed() const {
    std::string out;
    for (const auto& each : requester.asked)
      if (each.method != dannan::http::Verb::get) out += std::string(boost::beast::http::to_string(each.method)) + " " + each.url + " " + each.body;
    return out;
  }
  void interactive(const std::string& typed) {
    terminal.in_terminal = terminal.out_terminal = true;
    terminal.input = typed;
  }
};

using Words = std::vector<std::string>;

// git as ilm runs it, signed in to the forge as ilm is.
Words signed_in(const Words& words) {
  Words out{"git", "-c", "credential.https://h.helper=", "-c", "credential.https://h.helper=!/bin/ilm auth git-credential"};
  out.insert(out.end(), words.begin(), words.end());
  return out;
}

TEST_F(CliRepo, AListForAProgramIsTabsAndWholeTimes) {
  pages["https://h/api/v1/user/repos?per_page=30"] = {"[" + repo("engine", "public", "Computes  things") + "," + repo("notes") + "]"};
  EXPECT_EQ(run({"list"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, "ada/engine\tComputes things\tpublic\t2026-12-14T12:00:00Z\nada/notes\t\tprivate\t2026-12-14T12:00:00Z\n");
  EXPECT_EQ(run({"ls"}), 0);
}

TEST_F(CliRepo, AListForATerminalHasATitleHeadingsAndHowLongAgo) {
  terminal.out_terminal = true;
  terminal.columns = 80;
  pages["https://h/api/v1/users/ada/repos?per_page=30"] = {"[" + repo("notes") + "]"};
  EXPECT_EQ(run({"list", "ada"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed,
            "\nShowing 1 of 1 repositories in @ada\n\n"
            "NAME       DESCRIPTION  INFO     UPDATED\n"
            "ada/notes               private  about 2 days ago\n");
}

TEST_F(CliRepo, AnEmptyListSaysSoOnATerminalAlone) {
  pages["https://h/api/v1/user/repos?per_page=30"] = {"[]"};
  EXPECT_EQ(run({"list"}), 0);
  EXPECT_EQ(terminal.printed, "");
  terminal.out_terminal = true;
  EXPECT_EQ(run({"list"}), 0);
  EXPECT_EQ(terminal.printed, "\nThere are no repositories in @ada\n\n");
}

// Pages are followed until there are as many as asked for, and no further; a
// list cut off there does not claim to know how many there are.
TEST_F(CliRepo, TheLimitIsMetAcrossPages) {
  std::string first = "[";
  for (int i = 0; i < 100; ++i) first += (i ? "," : "") + repo("r" + std::to_string(i));
  pages["https://h/api/v1/user/repos?per_page=100"] = {first + "]", "https://h/api/v1/user/repos?per_page=100&after=x"};
  pages["https://h/api/v1/user/repos?per_page=100&after=x"] = {"[" + repo("s1") + "," + repo("s2") + "]", "https://h/api/v1/user/repos?per_page=100&after=y"};
  EXPECT_EQ(run({"list", "-L", "101", "--json", "name", "-q", ".[100].name, length"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, "s1\n101\n");
  EXPECT_EQ(requester.asked.size(), 2U);
  EXPECT_EQ(run({"list", "-L", "100", "--json", "name", "-q", "length"}), 0);
  EXPECT_EQ(requester.asked.size(), 1U);
  terminal.out_terminal = true;
  EXPECT_EQ(run({"list", "-L", "101"}), 0);
  EXPECT_TRUE(terminal.printed.starts_with("\nShowing the first 101 repositories in @ada\n\n")) << terminal.printed.substr(0, 80);
}

TEST_F(CliRepo, AVisibilityIsFilteredBeforeTheLimitCounts) {
  pages["https://h/api/v1/user/repos?per_page=100"] = {"[" + repo("a") + "," + repo("b", "public") + "]", "https://h/api/v1/user/repos?after=b"};
  pages["https://h/api/v1/user/repos?after=b"] = {"[" + repo("c") + "," + repo("d", "public") + "]"};
  for (const std::vector<std::string>& words : {std::vector<std::string>{"list", "--visibility", "public"}, {"list", "--public"}}) {
    EXPECT_EQ(run(words), 0) << terminal.complained;
    EXPECT_EQ(terminal.printed, "ada/b\t\tpublic\t2026-12-14T12:00:00Z\nada/d\t\tpublic\t2026-12-14T12:00:00Z\n");
  }
  terminal.out_terminal = true;
  EXPECT_EQ(run({"list", "--visibility", "public"}), 0);
  EXPECT_TRUE(terminal.printed.starts_with("\nShowing 2 of 2 repositories in @ada that match your search\n\n")) << terminal.printed;
  pages["https://h/api/v1/user/repos?per_page=100"] = {"[]"};
  EXPECT_EQ(run({"list", "--private"}), 0);
  EXPECT_EQ(terminal.printed, "\nNo results match your search\n\n");
}

TEST_F(CliRepo, WhatAListCannotMeanIsRefusedBeforeAnythingIsAsked) {
  const std::map<std::string, std::vector<std::string>> refused{
      {"invalid limit: 0", {"list", "-L", "0"}},
      {"invalid argument \"x\" for \"-L, --limit\" flag", {"list", "-L", "x"}},
      {"invalid argument \"99999999999999999999999\" for \"-L, --limit\" flag", {"list", "-L", "99999999999999999999999"}},
      {"specify only one of `--public`, `--private`, or `--visibility`", {"list", "--public", "--private"}},
      {"invalid argument \"secret\" for \"--visibility\" flag: valid values are {public|private}", {"list", "--visibility", "secret"}},
      {"not an owner's name: \"a/b\"", {"list", "a/b"}},
      {"not an owner's name: \"..\"", {"list", ".."}},
      {"Unknown JSON field: \"nope\"", {"list", "--json", "nope"}},
  };
  for (const auto& [why, words] : refused) {
    EXPECT_EQ(run(words), 1) << why;
    EXPECT_TRUE(terminal.complained.starts_with(why)) << terminal.complained;
    EXPECT_TRUE(requester.asked.empty()) << why;
  }
}

TEST_F(CliRepo, AnOwnerThatIsNotThereIsNamed) {
  EXPECT_EQ(run({"list", "bob"}), 1);
  EXPECT_EQ(terminal.complained, "the owner handle \"bob\" was not recognized as either a user or an organization\n");
}

TEST_F(CliRepo, JsonHasTheFieldsNamedAsGhNamesThem) {
  pages["https://h/api/v1/repos/ada/notes"] = {repo("notes", "private", "x")};
  EXPECT_EQ(run({"view", "ada/notes", "--json", "createdAt,defaultBranchRef,description,id,isPrivate,name,nameWithOwner,objectFormat,owner,url,visibility"}), 0)
      << terminal.complained;
  EXPECT_EQ(terminal.printed,
            R"({"createdAt":"2026-12-14T12:00:00Z","defaultBranchRef":{"name":"main"},"description":"x","id":"0a","isPrivate":true,"name":"notes",)"
            R"("nameWithOwner":"ada/notes","objectFormat":"sha1","owner":{"id":"0b","login":"ada"},"url":"https://h/ada/notes.git","visibility":"PRIVATE"})"
            "\n");
  pages["https://h/api/v1/user/repos?per_page=30"] = {"[" + repo("notes") + "]"};
  EXPECT_EQ(run({"list", "--json", "name"}), 0);
  EXPECT_EQ(terminal.printed, "[{\"name\":\"notes\"}]\n");
}

TEST_F(CliRepo, ViewMeansTheOneNamedOrTheUsersOwnOrTheWorkingTrees) {
  pages["https://h/api/v1/repos/ada/notes"] = {repo("notes", "private", "My notes")};
  pages["https://h/api/v1/repos/ada/notes/readme"] = {no_readme, {}, 404};
  const std::string shown = "name:\tada/notes\ndescription:\tMy notes\n";
  EXPECT_EQ(run({"view", "ada/notes"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, shown);
  EXPECT_EQ(run({"view", "notes"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, shown);
  EXPECT_EQ(run({"view", "https://h/ada/notes.git"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, shown);
  runner.answers.push_back({0, "origin\thttps://h/ada/notes.git (fetch)\n"});
  EXPECT_EQ(run({"view"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, shown);
  EXPECT_EQ(run({"view", "ada/gone"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("HTTP 404: no such thing")) << terminal.complained;
}

TEST_F(CliRepo, ViewOnATerminalSaysWhereToCloneItFrom) {
  terminal.out_terminal = true;
  pages["https://h/api/v1/repos/ada/notes"] = {repo("notes")};
  pages["https://h/api/v1/repos/ada/notes/readme"] = {no_readme, {}, 404};
  EXPECT_EQ(run({"view", "ada/notes"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed,
            "ada/notes\nNo description provided\n\nThis repository does not have a README\n\nClone this repository: https://h/ada/notes.git\n");
}

// "# Notes\n\x1b[2Jx\n": whole for a program, and on a terminal, where it is
// another user's text, with its control characters shown.
TEST_F(CliRepo, ViewShowsTheReadme) {
  pages["https://h/api/v1/repos/ada/notes"] = {repo("notes", "private", "x")};
  pages["https://h/api/v1/repos/ada/notes/readme"] = {readme("IyBOb3RlcwobWzJKeAo=")};
  EXPECT_EQ(run({"view", "ada/notes"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, "name:\tada/notes\ndescription:\tx\n--\n# Notes\n\x1b[2Jx\n\n");
  terminal.out_terminal = true;
  EXPECT_EQ(run({"view", "ada/notes"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, "ada/notes\nx\n\n# Notes\n^[[2Jx\n\nClone this repository: https://h/ada/notes.git\n");
}

TEST_F(CliRepo, ViewShowsTheReadmeOfTheBranchNamed) {
  pages["https://h/api/v1/repos/ada/notes"] = {repo("notes", "private", "x")};
  pages["https://h/api/v1/repos/ada/notes/readme?ref=fix%2Fa%26b"] = {readme("YQ==")};
  for (const char* const flag : {"--branch", "-b"}) {
    EXPECT_EQ(run({"view", "ada/notes", flag, "fix/a&b"}), 0) << terminal.complained;
    EXPECT_EQ(terminal.printed, "name:\tada/notes\ndescription:\tx\n--\na\n");
  }
  pages["https://h/api/v1/repos/ada/notes/readme?ref=gone"] = {R"({"error":{"code":"not_found","message":"ref not found"}})", {}, 404};
  EXPECT_EQ(run({"view", "ada/notes", "--branch", "gone"}), 1) << "a branch that is not there was taken for one without a README";
  EXPECT_TRUE(terminal.complained.starts_with("HTTP 404: ref not found")) << terminal.complained;
}

// None of these is a repository without a README, and none is said to be.
TEST_F(CliRepo, AReadmeThatCannotBeShownIsNotSaidToBeMissing) {
  pages["https://h/api/v1/repos/ada/notes"] = {repo("notes", "private", "x")};
  const std::string shown = "name:\tada/notes\ndescription:\tx\n";
  const std::map<std::string, Page> instead{
      {"README.md is 9000000 bytes, more than h sends: clone the repository to read it", {readme("", "none")}},
      {"h does not serve READMEs", {"nothing is here\n", {}, 404}},  // a forge before 0.1.2
  };
  for (const auto& [why, page] : instead) {
    pages["https://h/api/v1/repos/ada/notes/readme"] = page;
    terminal.out_terminal = false;
    EXPECT_EQ(run({"view", "ada/notes"}), 0) << terminal.complained;
    EXPECT_EQ(terminal.printed, shown);
    EXPECT_EQ(terminal.complained, why + "\n");
    terminal.out_terminal = true;
    EXPECT_EQ(run({"view", "ada/notes"}), 0) << terminal.complained;
    EXPECT_NE(terminal.printed.find("\n\n" + why + "\n\n"), std::string::npos) << terminal.printed;
  }
  pages["https://h/api/v1/repos/ada/notes/readme"] = {R"({"error":{"code":"damaged","message":"an object is not there"}})", {}, 500};
  EXPECT_EQ(run({"view", "ada/notes"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("HTTP 500: an object is not there")) << terminal.complained;
  for (const auto& body : {std::string("{}"), std::string("not json"), readme("!"), readme("YQ==", "rot13")}) {
    pages["https://h/api/v1/repos/ada/notes/readme"] = {body};
    EXPECT_EQ(run({"view", "ada/notes"}), 1) << body;
    EXPECT_TRUE(terminal.complained.starts_with("h answered with something that is not a README")) << terminal.complained;
  }
}

TEST_F(CliRepo, JsonAsksForNoReadme) {
  pages["https://h/api/v1/repos/ada/notes"] = {repo("notes")};
  EXPECT_EQ(run({"view", "ada/notes", "--json", "name"}), 0) << terminal.complained;
  EXPECT_EQ(requester.asked.size(), 1U);
}

// What a description holds is another user's text.
TEST_F(CliRepo, ADescriptionCannotReachTheTerminal) {
  terminal.out_terminal = true;
  pages["https://h/api/v1/repos/ada/notes"] = {repo("notes", "private", "a\\u001b[2Jb\\nname:\\tx")};
  pages["https://h/api/v1/repos/ada/notes/readme"] = {no_readme, {}, 404};
  EXPECT_EQ(run({"view", "ada/notes"}), 0) << terminal.complained;
  EXPECT_NE(terminal.printed.find("\na^[[2Jb name: x\n"), std::string::npos) << terminal.printed;
}

TEST_F(CliRepo, AnAnswerThatIsNoRepositoryIsSaidToBeOne) {
  for (const char* const body : {"", "{}", "[1]", "not json", R"({"name":1})"}) {
    pages["https://h/api/v1/repos/ada/notes"] = {body};
    EXPECT_EQ(run({"view", "ada/notes"}), 1) << body;
    EXPECT_TRUE(terminal.complained.starts_with("h answered with something that is not a repository")) << terminal.complained;
    pages["https://h/api/v1/user/repos?per_page=30"] = {body};
    EXPECT_EQ(run({"list"}), 1) << body;
  }
}

TEST_F(CliRepo, CreateMakesWhatItsFlagsSay) {
  pages["POST https://h/api/v1/repos"] = {repo("notes"), {}, 201};
  EXPECT_EQ(run({"create", "notes", "--private"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.printed, "https://h/ada/notes.git\n");
  EXPECT_EQ(changed(), R"(POST https://h/api/v1/repos {"owner":"ada","name":"notes","visibility":"private"})");
  EXPECT_EQ(run({"new", "team/notes", "--public", "-d", "My \"notes\"", "--hash-algorithm", "SHA256"}), 0) << terminal.complained;
  EXPECT_EQ(changed(),
            R"(POST https://h/api/v1/repos {"owner":"team","name":"notes","visibility":"public","description":"My \"notes\"","object_format":"sha256"})");
  EXPECT_TRUE(runner.ran.empty());
  terminal.out_terminal = true;
  EXPECT_EQ(run({"create", "ada/notes", "--private"}), 0);
  EXPECT_EQ(terminal.printed, "Created repository ada/notes on h\n  https://h/ada/notes.git\n");
}

TEST_F(CliRepo, WhatCreateCannotMeanIsRefusedBeforeAnythingIsAsked) {
  const std::vector<std::pair<std::string, Words>> refused{
      {"at least one argument required in non-interactive mode", {"create"}},
      {"`--public` or `--private` required when not running interactively", {"create", "x"}},
      {"expected exactly one of `--public` or `--private`", {"create", "x", "--public", "--private"}},
      {"the `--remote` option can only be used with `--source`", {"create", "x", "--private", "--remote", "o"}},
      {"the `--push` option can only be used with `--source`", {"create", "x", "--private", "--push"}},
      {"the `--source` option is not supported with `--clone`", {"create", "x", "--private", "--source", ".", "--clone"}},
      {"name argument required to create new remote repository", {"create", "--private"}},
      {"invalid argument \"md5\" for \"--hash-algorithm\" flag: valid values are {sha1|sha256}", {"create", "x", "--private", "--hash-algorithm", "md5"}},
      {"expected the \"[HOST/]OWNER/REPO\" format", {"create", "a/b/c/d", "--private"}},
  };
  for (const auto& [why, words] : refused) {
    EXPECT_EQ(run(words), 1) << why;
    EXPECT_TRUE(terminal.complained.starts_with(why)) << why << " but: " << terminal.complained;
    EXPECT_TRUE(requester.asked.empty()) << why;
    EXPECT_TRUE(runner.ran.empty()) << why;
  }
}

// The new repository is empty, so it is made here rather than cloned.
TEST_F(CliRepo, CreateWithCloneMakesTheEmptyRepositoryHere) {
  pages["POST https://h/api/v1/repos"] = {repo("notes"), {}, 201};
  EXPECT_EQ(run({"create", "notes", "--private", "--clone"}), 0) << terminal.complained;
  EXPECT_EQ(runner.ran, (std::vector<Words>{{"git", "init", "--quiet", "--object-format=sha1", "--initial-branch=main", "notes"},
                                            {"git", "-C", "notes", "remote", "add", "origin", "https://h/ada/notes.git"}}));
  runner.answers = {{128, ""}};
  EXPECT_EQ(run({"create", "notes", "--private", "--clone"}), 1);
  EXPECT_EQ(terminal.complained, "failed to run git: git init ended with status 128\n");
}

// The source's own object format and branch are the new repository's: it could
// not take the push otherwise, and its HEAD would name nothing.
TEST_F(CliRepo, CreateFromASourceTakesItsNameFormatAndBranch) {
  pages["POST https://h/api/v1/repos"] = {repo("notes"), {}, 201};
  runner.answers = {{0, "false\nsha256\n"}, {0, "/w/notes\n"}, {0, "0123\n"}, {0, "trunk\n"}};
  EXPECT_EQ(run({"create", "--private", "--source", "sub", "--push"}), 0) << terminal.complained;
  EXPECT_EQ(changed(),
            R"(POST https://h/api/v1/repos {"owner":"ada","name":"notes","visibility":"private","default_branch":"trunk","object_format":"sha256"})");
  EXPECT_EQ(runner.ran, (std::vector<Words>{{"git", "-C", "sub", "rev-parse", "--is-bare-repository", "--show-object-format"},
                                            {"git", "-C", "sub", "rev-parse", "--show-toplevel"},
                                            {"git", "-C", "sub", "rev-parse", "--quiet", "--verify", "HEAD"},
                                            {"git", "-C", "sub", "symbolic-ref", "--quiet", "--short", "HEAD"},
                                            {"git", "-C", "sub", "remote", "add", "origin", "https://h/ada/notes.git"},
                                            signed_in({"-C", "sub", "push", "--set-upstream", "origin", "HEAD"})}));
}

TEST_F(CliRepo, ABareSourceIsMirrored) {
  pages["POST https://h/api/v1/repos"] = {repo("notes"), {}, 201};
  runner.answers = {{0, "true\nsha1\n"}, {0, "/srv/notes.git\n"}, {0, "0123\n"}, {0, "main\n"}};
  EXPECT_EQ(run({"create", "--private", "--source", "/srv/notes.git", "--push", "--remote", "forge"}), 0) << terminal.complained;
  ASSERT_EQ(runner.ran.size(), 6U);
  EXPECT_EQ(runner.ran[1], (Words{"git", "-C", "/srv/notes.git", "rev-parse", "--absolute-git-dir"}));
  EXPECT_EQ(runner.ran[5], signed_in({"-C", "/srv/notes.git", "push", "forge", "--mirror"}));
  EXPECT_NE(changed().find(R"("name":"notes")"), std::string::npos) << changed();
}

TEST_F(CliRepo, ASourceThatCannotBePushedMakesNoRepository) {
  const std::vector<std::pair<std::string, std::deque<Runner::Ended>>> refused{
      {"sub is not a git repository. Run `git -C \"sub\" init` to initialize it", {{128, ""}}},
      {"cannot create a sha1 repository from /w/notes, which uses sha256", {{0, "false\nsha256\n"}, {0, "/w/notes\n"}}},
      {"`--push` enabled but no commits found in /w/notes", {{0, "false\nsha1\n"}, {0, "/w/notes\n"}, {1, ""}}},
  };
  for (const auto& [why, answers] : refused) {
    runner.answers = answers;
    EXPECT_EQ(run({"create", "--private", "--source", "sub", "--push", "--hash-algorithm", "sha1"}), 1) << why;
    EXPECT_EQ(terminal.complained, why + "\n");
    EXPECT_EQ(changed(), "");
  }
}

// Found before the repository is made, not after.
TEST_F(CliRepo, CreateForSshMakesNothingItCouldNotReach) {
  pages["POST https://h/api/v1/repos"] = {repo("notes"), {}, 201};
  files.held["/c/hosts.yml"] = "h: {user: ada, users: {ada: {oauth_token: ilm_ada}}, git_protocol: ssh}\n";
  EXPECT_EQ(run({"create", "notes", "--private", "--clone"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("h gives no SSH address for notes")) << terminal.complained;
  EXPECT_EQ(changed(), "");
  EXPECT_EQ(run({"create", "notes", "--private"}), 0) << terminal.complained;
}

TEST_F(CliRepo, CreateAsksForWhatItWasNotTold) {
  pages["POST https://h/api/v1/repos"] = {repo("notes"), {}, 201};
  interactive("1\nnotes\nMy notes\n2\n\nn\n");
  EXPECT_EQ(run({"create"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), R"(POST https://h/api/v1/repos {"owner":"ada","name":"notes","visibility":"private","description":"My notes"})");
  EXPECT_NE(terminal.complained.find("This will create \"notes\" as a private repository on h. Continue? (Y/n) "), std::string::npos) << terminal.complained;
  interactive("1\nnotes\n\n1\nn\n");
  EXPECT_EQ(run({"create"}), 2);
  EXPECT_EQ(changed(), "");
}

TEST_F(CliRepo, EditChangesOnlyWhatItNames) {
  pages["PATCH https://h/api/v1/repos/ada/notes"] = {repo("notes")};
  EXPECT_EQ(run({"edit", "ada/notes", "-d", "", "--default-branch", "trunk"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), R"(PATCH https://h/api/v1/repos/ada/notes {"description":"","default_branch":"trunk"})");
  EXPECT_EQ(terminal.printed, "");
  terminal.out_terminal = true;
  EXPECT_EQ(run({"edit", "ada/notes", "--visibility", "public", "--accept-visibility-change-consequences"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), R"(PATCH https://h/api/v1/repos/ada/notes {"visibility":"public"})");
  EXPECT_EQ(terminal.printed, "Edited repository ada/notes\n");
}

TEST_F(CliRepo, WhatEditCannotMeanIsRefused) {
  const std::vector<std::pair<std::string, Words>> refused{
      {"specify properties to edit when not running interactively", {"edit", "ada/notes"}},
      {"use of --visibility flag requires --accept-visibility-change-consequences flag", {"edit", "ada/notes", "--visibility", "public"}},
      {"invalid argument \"x\" for \"--visibility\" flag: valid values are {public|private}",
       {"edit", "ada/notes", "--visibility", "x", "--accept-visibility-change-consequences"}},
  };
  for (const auto& [why, words] : refused) {
    EXPECT_EQ(run(words), 1) << why;
    EXPECT_TRUE(terminal.complained.starts_with(why)) << terminal.complained;
    EXPECT_TRUE(requester.asked.empty()) << why;
  }
}

TEST_F(CliRepo, EditAsksWhichPropertyAndForItsValue) {
  pages["https://h/api/v1/repos/ada/notes"] = {repo("notes", "private", "old")};
  pages["PATCH https://h/api/v1/repos/ada/notes"] = {repo("notes")};
  interactive("2\nnew\n");
  EXPECT_EQ(run({"edit", "ada/notes"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), R"(PATCH https://h/api/v1/repos/ada/notes {"description":"new"})");
  interactive("3\n1\nn\n");
  EXPECT_EQ(run({"edit", "ada/notes"}), 2);
  EXPECT_EQ(changed(), "");
}

TEST_F(CliRepo, RenameChangesTheNameAndTheRemoteThatHadIt) {
  pages["PATCH https://h/api/v1/repos/ada/notes"] = {repo("book")};
  const std::string remotes = "origin\thttps://h/ada/notes.git (fetch)\n";
  runner.answers = {{0, remotes}, {0, remotes}};
  EXPECT_EQ(run({"rename", "book", "--yes"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), R"(PATCH https://h/api/v1/repos/ada/notes {"name":"book"})");
  ASSERT_FALSE(runner.ran.empty());
  EXPECT_EQ(runner.ran.back(), (Words{"git", "remote", "set-url", "origin", "https://h/ada/book.git"}));
  EXPECT_EQ(run({"rename", "book", "-R", "ada/notes"}), 0) << terminal.complained;
  EXPECT_TRUE(runner.ran.empty());
  // Renamed all the same, so it is not a failure.
  runner.answers = {{0, remotes}, {0, remotes}, {2, ""}};
  EXPECT_EQ(run({"rename", "book", "-y"}), 0);
  EXPECT_TRUE(terminal.complained.starts_with("Warning: unable to update remote \"origin\": ")) << terminal.complained;
}

TEST_F(CliRepo, WhatRenameCannotMeanIsRefused) {
  const std::vector<std::pair<std::string, Words>> refused{
      {"new name argument required when not running interactively", {"rename"}},
      {"--yes required when passing a single argument", {"rename", "book"}},
      {"New repository name cannot contain '/' character", {"rename", "bob/book", "-R", "ada/notes"}},
  };
  for (const auto& [why, words] : refused) {
    EXPECT_EQ(run(words), 1) << why;
    EXPECT_TRUE(terminal.complained.starts_with(why)) << terminal.complained;
    EXPECT_TRUE(requester.asked.empty()) << why;
  }
}

TEST_F(CliRepo, DeleteWantsYesOrTheNameTyped) {
  pages["https://h/api/v1/repos/ada/notes"] = {repo("notes")};
  pages["DELETE https://h/api/v1/repos/ada/notes"] = {"", {}, 204};
  EXPECT_EQ(run({"delete", "ada/notes"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("--yes required when not running interactively")) << terminal.complained;
  EXPECT_EQ(changed(), "");
  EXPECT_EQ(run({"delete", "notes", "--yes"}), 0) << terminal.complained;
  EXPECT_EQ(changed(), "DELETE https://h/api/v1/repos/ada/notes ");
  EXPECT_EQ(terminal.printed, "");
  interactive("notes\nADA/notes\n");
  EXPECT_EQ(run({"delete", "ada/notes"}), 0) << terminal.complained;
  EXPECT_EQ(terminal.complained, "Type ada/notes to confirm deletion: You entered: \"notes\"\nType ada/notes to confirm deletion: ");
  EXPECT_EQ(terminal.printed, "Deleted repository ada/notes\n");
  interactive("no\n");
  EXPECT_EQ(run({"delete", "ada/notes"}), 2);
  EXPECT_EQ(changed(), "");
}

// The working tree's repository is never deleted on a flag alone.
TEST_F(CliRepo, DeleteIgnoresYesWhenNoRepositoryIsNamed) {
  EXPECT_EQ(run({"delete", "--yes"}), 1);
  EXPECT_NE(terminal.complained.find("cannot non-interactively delete current repository. Please specify a repository or run interactively"), std::string::npos)
      << terminal.complained;
  EXPECT_TRUE(requester.asked.empty());
  pages["https://h/api/v1/repos/ada/notes"] = {repo("notes")};
  runner.answers = {{0, "origin\thttps://h/ada/notes.git (fetch)\n"}};
  interactive("");
  EXPECT_EQ(run({"delete", "--yes"}), 2);
  EXPECT_TRUE(terminal.complained.starts_with("Warning: `--yes` is ignored since no repository was specified\nType ada/notes")) << terminal.complained;
  EXPECT_EQ(changed(), "");
}

TEST_F(CliRepo, CloneRunsGitSignedInWithItsFlags) {
  pages["https://h/api/v1/repos/ada/notes"] = {repo("notes")};
  EXPECT_EQ(run({"clone", "ada/notes"}), 0) << terminal.complained;
  EXPECT_EQ(runner.ran, (std::vector<Words>{signed_in({"clone", "https://h/ada/notes.git"})}));
  EXPECT_EQ(run({"clone", "notes", "dir", "--", "--depth=1"}), 0) << terminal.complained;
  EXPECT_EQ(runner.ran, (std::vector<Words>{signed_in({"clone", "--depth=1", "https://h/ada/notes.git", "dir"})}));
  EXPECT_EQ(run({"clone", "notes", "--", "--depth=1"}), 0) << terminal.complained;
  EXPECT_EQ(runner.ran, (std::vector<Words>{signed_in({"clone", "--depth=1", "https://h/ada/notes.git"})}));
  runner.answers = {{128, ""}};
  EXPECT_EQ(run({"clone", "notes"}), 1);
  EXPECT_EQ(terminal.complained, "failed to run git: git clone ended with status 128\n");
  EXPECT_EQ(run({"clone"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("cannot clone: repository argument required\n")) << terminal.complained;
}

TEST_F(CliRepo, CloneSaysWhenItHasNoAddressToUse) {
  std::string none = repo("notes");
  none.replace(none.find(R"("https://h/ada/notes.git")"), 25, "null");
  pages["https://h/api/v1/repos/ada/notes"] = {none};
  EXPECT_EQ(run({"clone", "ada/notes"}), 1);
  EXPECT_EQ(terminal.complained, "h gives no address to clone ada/notes from\n");
  EXPECT_EQ(run({"clone", "git@h:ada/notes.git"}), 1);
  EXPECT_EQ(terminal.complained, "h gives no SSH address for ada/notes: name it by its HTTPS URL or as ada/notes, with git_protocol set to https\n");
  EXPECT_TRUE(runner.ran.empty());
}

TEST_F(CliRepo, SetDefaultKeepsTheChoiceInGitsConfiguration) {
  const Runner::Ended inside{0, ".git\n"}, done{0, ""}, none{1, ""}, chosen{0, "remote.b.ilm-resolved\n"};
  const Runner::Ended two{0, "origin\thttps://h/ada/notes.git (fetch)\nb\thttps://h/bob/notes.git (fetch)\n"};
  pages["https://h/api/v1/repos/bob/notes"] = {repo("notes")};
  for (const std::string named : {"bob/notes", "b"}) {
    runner.answers = {inside, two, none, done};
    EXPECT_EQ(run({"set-default", named}), 0) << terminal.complained;
    ASSERT_FALSE(runner.ran.empty());
    EXPECT_EQ(runner.ran.back(), (Words{"git", "config", "--local", "--add", "remote.b.ilm-resolved", "base"}));
  }
  pages["https://h/api/v1/repos/ada/notes"] = {repo("notes")};
  runner.answers = {inside, two, chosen, done, done};
  EXPECT_EQ(run({"set-default", "origin"}), 0) << terminal.complained;
  ASSERT_EQ(runner.ran.size(), 5U);
  EXPECT_EQ(runner.ran[3], (Words{"git", "config", "--local", "--unset-all", "remote.b.ilm-resolved"}));
  EXPECT_EQ(runner.ran[4], (Words{"git", "config", "--local", "--add", "remote.origin.ilm-resolved", "base"}));
  runner.answers = {inside, two, chosen};
  EXPECT_EQ(run({"set-default", "--view"}), 0);
  EXPECT_EQ(terminal.printed, "bob/notes\n");
  runner.answers = {inside, two, none};
  EXPECT_EQ(run({"set-default", "--view"}), 0);
  EXPECT_EQ(terminal.printed, "");
  EXPECT_TRUE(terminal.complained.starts_with("No default remote repository has been set.")) << terminal.complained;
  runner.answers = {inside, two, chosen, done};
  EXPECT_EQ(run({"set-default", "--unset"}), 0);
  ASSERT_FALSE(runner.ran.empty());
  EXPECT_EQ(runner.ran.back(), (Words{"git", "config", "--local", "--unset-all", "remote.b.ilm-resolved"}));
}

TEST_F(CliRepo, SetDefaultTakesOnlyARemotesRepository) {
  const Runner::Ended inside{0, ".git\n"}, one{0, "origin\thttps://h/ada/notes.git (fetch)\n"};
  runner.answers = {{128, ""}};
  EXPECT_EQ(run({"set-default", "ada/notes"}), 1);
  EXPECT_EQ(terminal.complained, "must be run from inside a git repository\n");
  runner.answers = {inside, one};
  EXPECT_EQ(run({"set-default", "bob/notes"}), 1);
  EXPECT_EQ(terminal.complained, "bob/notes does not correspond to any git remotes\n");
  runner.answers = {inside, one};
  EXPECT_EQ(run({"set-default", "gone"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("given arg is not a valid repo or git remote: ")) << terminal.complained;
  EXPECT_EQ(run({"set-default"}), 1);
  EXPECT_TRUE(terminal.complained.starts_with("repository required when not running interactively")) << terminal.complained;
}

}  // namespace
}  // namespace ilmarinen::cli
