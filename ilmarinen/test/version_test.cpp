//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The version rule: the tag, project(ilmarinen VERSION) and what the library reports are one
// number, x.y.z.

#include "ilmarinen/version.h"

#include <gtest/gtest.h>

#include <string>

TEST(Version, LibraryMatchesHeaders) { EXPECT_EQ(std::string(ilmarinen::library_version()), std::string(ilmarinen::kVersion)); }

TEST(Version, IsSemver) {
  EXPECT_EQ(std::string(ilmarinen::kVersion),
            std::to_string(ilmarinen::kVersionMajor) + "." + std::to_string(ilmarinen::kVersionMinor) + "." + std::to_string(ilmarinen::kVersionPatch));
}
