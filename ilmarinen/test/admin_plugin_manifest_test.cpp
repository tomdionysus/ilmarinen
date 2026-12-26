//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The Tir Admin plugin's manifest as a node reads it at its start
// (TODO/2026-12-24-plugin-api.md, "The trial's wiring", tests 2): what the
// build writes is taken and answered as Tir Admin's plugins.md gives it; a
// manifest that could not be served as it says is refused, naming its file.

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

#include "dannan/json/json.h"
#include "dannan/storage/file_system.h"
#include "dannan/test/fixtures/temp_dir.h"
#include "ilmarinen/admin/plugin_manifest.h"

namespace ilmarinen::admin {
namespace {

class PluginManifestTest : public ::testing::Test {
 protected:
  void SetUp() override { put("plugin-3f9c.js", "export {};\n"); }

  void put(const std::string& name, const std::string& text) { std::ofstream(directory.path() / name, std::ios::binary) << text; }

  PluginManifest read(const std::string& manifest) {
    put("tir-admin.json", manifest);
    return read_plugin_manifest(files, directory.path());
  }

  // What the refusal of `manifest` says; empty when it was taken.
  std::string refusal(const std::string& manifest) {
    try {
      (void)read(manifest);
    } catch (const std::runtime_error& refused) {
      return refused.what();
    }
    return {};
  }

  dannan::test::TempDir directory;
  dannan::storage::PosixFileSystem files;
};

TEST_F(PluginManifestTest, WhatTheBuildWritesIsTakenAndAnswered) {
  const auto manifest = read(R"({"contract":1,"version":"1.4.0","entry":"/admin/plugin-3f9c.js"})");
  EXPECT_EQ(manifest.version, "1.4.0");
  EXPECT_EQ(manifest.entry, "/admin/plugin-3f9c.js");
  EXPECT_EQ(dannan::json::value(manifest.document()), dannan::json::parse(R"({"contract":1,"version":"1.4.0","entry":"/admin/plugin-3f9c.js"})"));
}

TEST_F(PluginManifestTest, AFieldTheNodeDoesNotServeIsNotAnswered) {
  const auto manifest = read(R"({"contract":1,"version":"1.4.0","entry":"/admin/plugin-3f9c.js","password":"/session"})");
  EXPECT_EQ(dannan::json::value(manifest.document()), dannan::json::parse(R"({"contract":1,"version":"1.4.0","entry":"/admin/plugin-3f9c.js"})"));
}

TEST_F(PluginManifestTest, ADirectoryWithoutAManifestIsRefusedByItsPath) {
  try {
    (void)read_plugin_manifest(files, directory.path());
    FAIL() << "taken without a manifest";
  } catch (const std::runtime_error& refused) {
    EXPECT_NE(std::string(refused.what()).find((directory.path() / "tir-admin.json").string()), std::string::npos) << refused.what();
  }
}

TEST_F(PluginManifestTest, AManifestThatIsNotOneIsRefusedNamingTheFile) {
  for (const std::string bad : {"", "{", "[]", "null", R"({"contract":1,"version":"1.4.0","entry":"/admin/plugin-3f9c.js"} x)"}) {
    const auto said = refusal(bad);
    EXPECT_NE(said.find("tir-admin.json"), std::string::npos) << bad << ": " << said;
  }
}

TEST_F(PluginManifestTest, AnotherContractOrNoVersionIsRefused) {
  for (const std::string bad : {R"("contract":2,"version":"1.4.0",)", R"("contract":"1","version":"1.4.0",)", R"("version":"1.4.0",)", R"("contract":1,)",
                                R"("contract":1,"version":"",)", R"("contract":1,"version":14,)"}) {
    EXPECT_NE(refusal("{" + bad + R"("entry":"/admin/plugin-3f9c.js"})"), "") << bad;
  }
}

TEST_F(PluginManifestTest, AnEntryThatIsNoFileOfThePluginIsRefused) {
  std::filesystem::create_directory(directory.path() / "chunks");
  std::ofstream(directory.path().parent_path() / "outside.js") << "export {};\n";
  for (const std::string bad : {"", "/", "/admin/", "/admin", "plugin-3f9c.js", "/other/plugin-3f9c.js", "https://elsewhere.example/admin/plugin-3f9c.js",
                                "/admin/../outside.js", "/admin/./plugin-3f9c.js", "/admin//plugin-3f9c.js", "/admin/plugin-3f9c.js/",
                                "/admin/plugin-3f9c.js?x", "/admin/plugin-3f9c.js#x", "/admin/%70lugin-3f9c.js", "/admin/plugin-gone.js", "/admin/chunks"}) {
    EXPECT_NE(refusal(R"({"contract":1,"version":"1.4.0","entry":")" + bad + "\"}"), "") << bad;
  }
  std::filesystem::remove(directory.path().parent_path() / "outside.js");
}

}  // namespace
}  // namespace ilmarinen::admin
