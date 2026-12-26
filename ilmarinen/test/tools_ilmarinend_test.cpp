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
// with a node); a command word it does not know exits 2. A plugin directory that holds no plugin,
// and a Lugh named to a daemon built without Lugh, stop it so, naming the setting
// (TODO/2026-12-24-plugin-api.md, "The trial's wiring").

#include <gtest/gtest.h>
#include <sys/wait.h>

#include <array>
#include <cstdio>
#include <fstream>
#include <string>
#include <utility>

#include "dannan/test/fixtures/temp_dir.h"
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
  for (const char* flag : {"--storage-data-path", "--storage-spool-path", "--storage-blocking-threads", "--init-shards", "--init-admin", "--https-public-url",
                           "--cluster-state", "--admin-cors-origins", "--admin-plugin-path", "--lugh-issuers", "--lugh-ca"})
    EXPECT_NE(printed.find(flag), std::string::npos) << flag;
}

TEST(Ilmarinend, InitWithoutANodesStateIsRefusedAsASetting) {
  const auto [code, printed] = run("init --init-shards 4");
  EXPECT_EQ(code, 2) << printed;
  EXPECT_EQ(printed.rfind("ilmarinend: ", 0), 0u) << printed;
}

// What the settings below are read after: a state directory and a cluster key.
std::string node_flags(const dannan::test::TempDir& dir) {
  std::ofstream(dir.path() / "cluster.key") << "a cluster key of a test and of nothing else";
  return "--cluster-state " + (dir.path() / "state").string() + " --cluster-key " + (dir.path() / "cluster.key").string() + " ";
}

TEST(Ilmarinend, APluginDirectoryWithNoPluginIsRefusedByName) {
  const dannan::test::TempDir dir;
  const auto [code, printed] = run(node_flags(dir) + "--admin-plugin-path " + dir.path().string());
  EXPECT_EQ(code, 2) << printed;
  EXPECT_NE(printed.find("admin.plugin_path"), std::string::npos) << printed;
}

#ifndef ILMARINEN_LUGH
TEST(Ilmarinend, ALughNamedToADaemonBuiltWithoutItIsRefusedByName) {
  const dannan::test::TempDir dir;
  const auto [code, printed] = run(node_flags(dir) + "--lugh-issuers https://lugh.example.org");
  EXPECT_EQ(code, 2) << printed;
  EXPECT_NE(printed.find("lugh.issuers"), std::string::npos) << printed;
}
#endif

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
