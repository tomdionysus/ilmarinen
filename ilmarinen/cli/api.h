//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <functional>
#include <string>

#include "dannan/contract/time_source.h"
#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/forge.h"

namespace ilmarinen::cli {

// `ilm api`: one request of the forge's REST API, as `gh api` makes one of
// GitHub's. Everything must outlive the command. `placeholder` answers for
// "owner", "repo" and "branch" from the repository worked in, or throws.
Command api_command(Forge& forge, Files& files, Terminal& terminal, const dannan::contract::WallClock& wall,
                    std::function<std::string(const std::string& name)> placeholder);

}  // namespace ilmarinen::cli
