//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The version rule, for the daemon: `ilmarinend --version` prints the project's number, as
// Dannan's node-program helper words it ("<name> <version> (dannan x.y.z)"), and exits 0.

#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <string>

#include "ilmarinen/version.h"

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
