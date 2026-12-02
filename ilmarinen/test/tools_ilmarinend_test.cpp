//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The version rule, for the daemon: `ilmarinend --version` prints the project's number, as
// Dannan's node-program helper words it ("<name> <version> (dannan x.y.z)"), and exits 0.
// Its settings are the helper's and Ilmarinen's (node/settings.h), listed by --help; a setting
// that cannot be used stops it with exit 2, `ilmarinend init` included (it runs the helper again,
// with a node); a command word it does not know exits 2.

#include <gtest/gtest.h>
#include <sys/wait.h>

#include <array>
#include <cstdio>
#include <string>
#include <utility>

#include "ilmarinen/version.h"

namespace {

// Runs the daemon with `arguments` and no ILMARINEN_* variable (the build nodes have no
// /etc/ilmarinen): its exit code and what it printed, both streams.
std::pair<int, std::string> run(const std::string& arguments) {
  const std::string command = "env -i " ILMARINEND_BINARY " " + arguments + " 2>&1";
  FILE* pipe = popen(command.c_str(), "r");
  if (pipe == nullptr) return {-1, "popen failed"};
  std::string printed;
  std::array<char, 256> buffer{};
  while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) printed += buffer.data();
  const int status = pclose(pipe);
  return {WIFEXITED(status) ? WEXITSTATUS(status) : -1, printed};
}

}  // namespace

TEST(Ilmarinend, HelpListsIlmarinensSettings) {
  const auto [code, printed] = run("--help");
  EXPECT_EQ(code, 0) << printed;
  for (const char* flag :
       {"--storage-data-path", "--storage-spool-path", "--storage-blocking-threads", "--init-shards", "--init-admin", "--https-public-url", "--cluster-state"})
    EXPECT_NE(printed.find(flag), std::string::npos) << flag;
}

TEST(Ilmarinend, InitWithoutANodesStateIsRefusedAsASetting) {
  const auto [code, printed] = run("init --init-shards 4");
  EXPECT_EQ(code, 2) << printed;
  EXPECT_EQ(printed.rfind("ilmarinend: ", 0), 0u) << printed;
}

TEST(Ilmarinend, AnUnknownCommandWordExitsTwo) {
  const auto [code, printed] = run("frobnicate");
  EXPECT_EQ(code, 2) << printed;
}

TEST(Ilmarinend, VersionFlagPrintsTheProjectVersion) {
  FILE* pipe = popen(ILMARINEND_BINARY " --version", "r");
  ASSERT_NE(pipe, nullptr);
  std::string printed;
  std::array<char, 256> buffer{};
  while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) printed += buffer.data();
  EXPECT_EQ(pclose(pipe), 0);
  const std::string expected = "ilmarinend " + std::string(ilmarinen::kVersion) + " (dannan ";
  EXPECT_EQ(printed.substr(0, expected.size()), expected) << printed;
}
