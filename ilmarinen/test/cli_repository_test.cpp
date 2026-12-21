//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Which repository a command is for (TODO/2026-12-14-ilm.md, "Conformance to
// gh"): `--repo`, then ILM_REPO, then git's remotes.

#include <gtest/gtest.h>

#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/repository.h"
#include "ilmarinen/test/cli_fakes.h"

namespace ilmarinen::cli {
namespace {

struct CliRepository : ::testing::Test {
  testing::FakeEnvironment environment;
  testing::FakeFiles files;
  testing::FakeRunner git;

  CliRepository() {
    environment.set["ILM_CONFIG_DIR"] = "/c";
    files.held["/c/hosts.yml"] = "h:8443: {user: ada, users: {ada: {oauth_token: t}}}\n";
  }
  Repository find(const std::optional<std::string>& named = std::nullopt) {
    Configuration configuration(environment, files);
    return find_repository(named, environment, configuration, git);
  }
  Repository of_remotes(const std::string& listed) {
    git.answers = {{0, listed}};
    return find();
  }
};

TEST_F(CliRepository, TheForms) {
  const Repository there{"h:8443", "ada", "engine"};
  EXPECT_EQ(parse_repository("ada/engine", "h:8443"), there);
  EXPECT_EQ(parse_repository("H:8443/ada/engine", std::nullopt), there);
  EXPECT_EQ(parse_repository("https://h:8443/ada/engine.git", std::nullopt), there);
  EXPECT_EQ(parse_repository("https://ada@h:8443/ada/engine/", std::nullopt), there);
  EXPECT_EQ(parse_repository("git@h:ada/engine.git", "o"), (Repository{"h", "ada", "engine"}));
  EXPECT_EQ(parse_repository("ssh://git@h:2222/ada/engine", "o"), (Repository{"h", "ada", "engine"}));
}

TEST_F(CliRepository, WhatIsNotARepositoryIsRefused) {
  for (const std::string text : {"", "engine", "/engine", "ada/", "a/b/c/d", "ada/..", "ada/en gine", "ada/engine?x", "ada/engine#x", "https://h/ada",
                                 "https:///ada/engine", "ftp://h/ada/engine", "https://h/ada/engine/tree"}) {
    try {
      const auto got = parse_repository(text, "h");
      ADD_FAILURE() << text << " was taken as " << got.host << " " << got.path();
    } catch (const std::runtime_error& error) {
      EXPECT_EQ(std::string(error.what()), "expected the \"[HOST/]OWNER/REPO\" format, got \"" + text + "\"");
    }
  }
  EXPECT_THROW(parse_repository("ada/engine", std::nullopt), SignInNeeded);
}

TEST_F(CliRepository, TheOneNamedThenTheEnvironmentsThenGits) {
  environment.set["ILM_REPO"] = "bob/car";
  EXPECT_EQ(find("ada/engine"), (Repository{"h:8443", "ada", "engine"}));
  EXPECT_EQ(find(), (Repository{"h:8443", "bob", "car"}));
  EXPECT_TRUE(git.ran.empty());
  environment.set.erase("ILM_REPO");
  EXPECT_EQ(of_remotes("origin\thttps://h:8443/cy/boat.git (fetch)\norigin\thttps://h:8443/cy/push.git (push)\n"), (Repository{"h:8443", "cy", "boat"}));
  EXPECT_EQ(git.ran, (std::vector<std::vector<std::string>>{{"git", "remote", "-v"}}));
}

TEST_F(CliRepository, TheRemotesAreTakenInGhsOrder) {
  const std::string other = "a\thttps://h:8443/x/a (fetch)\n";
  const std::string origin = "origin\thttps://h:8443/x/o (fetch)\n";
  const std::string upstream = "upstream\thttps://h:8443/x/u (fetch)\n";
  EXPECT_EQ(of_remotes(other + origin + upstream).name, "u");
  EXPECT_EQ(of_remotes(other + origin).name, "o");
  EXPECT_EQ(of_remotes("b\thttps://h:8443/x/b (fetch)\n" + other).name, "b");
}

TEST_F(CliRepository, OnlyARemoteOfAKnownHostIsTaken) {
  EXPECT_EQ(of_remotes("origin\tgit@github.com:ada/engine.git (fetch)\nforge\tssh://git@H:2222/ada/engine.git (fetch)\n"),
            (Repository{"h:8443", "ada", "engine"}));
  EXPECT_THROW(of_remotes("origin\thttps://h/ada/engine (fetch)\n"), std::runtime_error);
  EXPECT_THROW(of_remotes("origin\t/srv/engine.git (fetch)\n"), std::runtime_error);
  environment.set["ILM_HOST"] = "o";
  EXPECT_EQ(of_remotes("origin\thttps://h:8443/ada/engine (fetch)\nb\thttps://o:443/ada/boat (fetch)\n"), (Repository{"o", "ada", "boat"}));
}

TEST_F(CliRepository, GitsFailuresAreTold) {
  const auto why = [&](Runner::Ended ended) {
    git.answers = {ended};
    try {
      find();
    } catch (const std::runtime_error& error) {
      return std::string(error.what());
    }
    return std::string("nothing");
  };
  EXPECT_EQ(why({128, ""}), "failed to run git: git remote ended with status 128");
  EXPECT_EQ(why({0, ""}), "no git remotes found");
}

// `ilm repo set-default` outranks the order, and is asked for only where there
// is a choice. One that names a remote since removed chooses nothing.
TEST_F(CliRepository, TheDefaultRemoteComesFirst) {
  const std::string two = "a\thttps://h:8443/x/a (fetch)\norigin\thttps://h:8443/x/o (fetch)\n";
  git.answers = {{0, two}, {0, "remote.a.ilm-resolved\n"}};
  EXPECT_EQ(find().name, "a");
  git.answers = {{0, two}, {0, "remote.gone.ilm-resolved\n"}};
  EXPECT_EQ(find().name, "o");
  git.answers = {{0, two}, {1, ""}};
  EXPECT_EQ(find().name, "o");
}

TEST_F(CliRepository, TheBranchIsTheOneCheckedOut) {
  git.answers = {{0, "feature/x\n"}, {1, ""}};
  EXPECT_EQ(current_branch(git), "feature/x");
  EXPECT_THROW(current_branch(git), std::runtime_error);
}

}  // namespace
}  // namespace ilmarinen::cli
