//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Ref names, by git-check-ref-format(1)'s ten rules, a name being at least
// two components (no --allow-onelevel, as a push names refs in full).

#include <gtest/gtest.h>

#include <string>

#include "ilmarinen/git/ref_name.h"

namespace ilmarinen::git {
namespace {

TEST(GitRefName, OrdinaryNamesAreValid) {
  for (const std::string name :
       {"refs/heads/main", "refs/tags/v1.0", "refs/heads/feature/x-y_z", "refs/heads/a.b", "refs/heads/\xc3\xa9t\xc3\xa9", "refs/heads/@x"}) {
    SCOPED_TRACE(name);
    EXPECT_TRUE(valid_ref_name(name));
  }
}

TEST(GitRefName, EachRuleRefuses) {
  for (const std::string name : {
           "refs/heads/.hidden",
           "refs/.heads/x",
           "refs/heads/x.lock",
           "refs/heads.lock/x",  // 1
           "main",
           "",                 // 2
           "refs/heads/a..b",  // 3
           "refs/heads/a b",
           "refs/heads/a~1",
           "refs/heads/a^",
           "refs/heads/a:b",
           "refs/heads/a\x7f",
           "refs/heads/a\tb",  // 4
           "refs/heads/a?",
           "refs/heads/a*",
           "refs/heads/a[",  // 5
           "/refs/heads/a",
           "refs/heads/a/",
           "refs//heads/a",     // 6
           "refs/heads/a.",     // 7
           "refs/heads/a@{1}",  // 8
           "@",                 // 9
           "refs/heads/a\\b",   // 10
       }) {
    SCOPED_TRACE(name);
    EXPECT_FALSE(valid_ref_name(name));
  }
}

}  // namespace
}  // namespace ilmarinen::git
