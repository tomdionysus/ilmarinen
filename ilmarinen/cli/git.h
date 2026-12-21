//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <string>
#include <vector>

namespace ilmarinen::cli {

// git, run by `ilm` for its user. git takes its credentials from helpers it
// runs in a shell, and `ilm auth git-credential` is one: here are the words
// that name it. Pure. `self` is the path of this program.

// The value of a `credential.*.helper` setting.
std::string credential_helper(const std::string& self);

// The command line of git that signs in to `host` as `ilm` does, whatever the
// user's own git configuration says, with `words` after it.
std::vector<std::string> signed_in_git(const std::string& self, const std::string& host, const std::vector<std::string>& words);

}  // namespace ilmarinen::cli
