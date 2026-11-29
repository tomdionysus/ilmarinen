//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A ref's name, by git's rules (git-check-ref-format(1)): what a push may
// create, and what a tag object may call itself. A push names refs in full
// ("refs/heads/main"), so a valid name has at least two components; HEAD is
// git's own and is never pushed.

#include <string_view>

namespace ilmarinen::git {

// git-check-ref-format's rules 1 to 10, with at least two components.
bool valid_ref_name(std::string_view name) noexcept;

}  // namespace ilmarinen::git
