//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// git signs in to the forge as `ilm` does, for that host alone
// (TODO/2026-12-14-ilm.md, "Conformance to gh").

#include <gtest/gtest.h>

#include "ilmarinen/cli/git.h"

namespace ilmarinen::cli {
namespace {

// git hands a helper that starts with "!" to a shell.
TEST(CliGit, TheHelperNamesThisProgramWhateverItsPathHolds) {
  EXPECT_EQ(credential_helper("/usr/bin/ilm"), "!/usr/bin/ilm auth git-credential");
  EXPECT_EQ(credential_helper("/my tools/ilm"), "!'/my tools/ilm' auth git-credential");
  EXPECT_EQ(credential_helper("/it's/ilm"), "!'/it'\\''s/ilm' auth git-credential");
  EXPECT_EQ(credential_helper("/a;b/ilm"), "!'/a;b/ilm' auth git-credential");
}

// The empty helper first: git forgets those the user's configuration named.
TEST(CliGit, GitIsGivenTheHelperForThatHostAlone) {
  EXPECT_EQ(signed_in_git("/bin/ilm", "h:8443", {"push", "origin"}),
            (std::vector<std::string>{"git", "-c", "credential.https://h:8443.helper=", "-c", "credential.https://h:8443.helper=!/bin/ilm auth git-credential",
                                      "push", "origin"}));
}

}  // namespace
}  // namespace ilmarinen::cli
