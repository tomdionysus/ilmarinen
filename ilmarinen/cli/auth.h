//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <string>

#include "dannan/contract/time_source.h"
#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/configuration.h"
#include "ilmarinen/cli/forge.h"
#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli {

// `ilm auth`, as `gh auth` but for the browser: a token comes on standard
// input and nowhere else. It is asked of its forge before it is kept, and
// printed only by `token`, `status --show-token` and git's credential helper.
// `self` is this program as git is to run it. All must outlive the command.
Command auth_command(Forge& forge, Configuration& configuration, Terminal& terminal, Runner& runner, const dannan::contract::WallClock& wall,
                     const std::string& self);

}  // namespace ilmarinen::cli
