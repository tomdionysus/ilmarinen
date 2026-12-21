//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The real `ilm`, run as a person or a script runs it (TODO/2026-12-14-ilm.md):
// its root wired, its exit statuses `gh`'s, its output and its complaints on
// their own streams, and no configuration or network needed to ask for help.

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "dannan/test/fixtures/child_process.h"
#include "dannan/test/fixtures/temp_dir.h"
#include "ilmarinen/version.h"

namespace {

struct Ended {
  int status = -1;
  std::string out;
  std::string error;
};

class Ilm : public testing::Test {
 protected:
  // With a configuration directory of its own and nothing else set.
  Ended run(std::vector<std::string> words, std::string input = "") {
    words.insert(words.begin(), ILM_BINARY);
    dannan::test::ChildOptions options;
    options.environment = {"ILM_CONFIG_DIR=" + (directory.path() / "ilm").string(), "PATH=/usr/bin:/bin"};
    options.input = std::move(input);
    const auto log = directory.path() / "error";
    dannan::test::ChildProcess child(words, log, options);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    Ended ended;
    ended.out = child.read_all(deadline);
    ended.status = child.wait(deadline).value_or(-1);
    std::ifstream error(log, std::ios::binary);
    ended.error.assign(std::istreambuf_iterator<char>(error), {});
    return ended;
  }

  dannan::test::TempDir directory;
};

TEST_F(Ilm, ItsVersionIsTheProjects) {
  const auto ended = run({"--version"});
  EXPECT_EQ(ended.status, 0) << ended.error;
  EXPECT_EQ(ended.out, "ilm version " + std::string(ilmarinen::kVersion) + "\n");
}

TEST_F(Ilm, HelpNamesEveryGroupOnStandardOutput) {
  const auto ended = run({"--help"});
  EXPECT_EQ(ended.status, 0) << ended.error;
  for (const char* name : {"auth", "api", "config"}) EXPECT_NE(ended.out.find(std::string("  ") + name + ":"), std::string::npos) << name << "\n" << ended.out;
  EXPECT_EQ(ended.error, "");
}

TEST_F(Ilm, AnUnknownCommandFailsOnStandardError) {
  const auto ended = run({"frobnicate"});
  EXPECT_EQ(ended.status, 1);
  EXPECT_EQ(ended.out, "");
  EXPECT_NE(ended.error.find("frobnicate"), std::string::npos) << ended.error;
}

TEST_F(Ilm, ARequestWithNoAccountAsksForASignIn) {
  const auto ended = run({"api", "user"});
  EXPECT_EQ(ended.status, 4) << ended.error;
  EXPECT_EQ(ended.out, "");
  EXPECT_NE(ended.error.find("ilm auth login --with-token"), std::string::npos) << ended.error;
}

TEST_F(Ilm, ASettingIsKeptForTheNextRun) {
  EXPECT_EQ(run({"config", "set", "git_protocol", "https"}).status, 0);
  const auto ended = run({"config", "get", "git_protocol"});
  EXPECT_EQ(ended.status, 0) << ended.error;
  EXPECT_EQ(ended.out, "https\n");
}

}  // namespace
