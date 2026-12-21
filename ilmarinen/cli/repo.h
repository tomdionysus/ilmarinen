//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <string>

#include "dannan/config/config.h"
#include "dannan/contract/time_source.h"
#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/configuration.h"
#include "ilmarinen/cli/forge.h"
#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli {

// `ilm repo`: the forge's repositories, as `gh repo` has GitHub's. All that it
// is given must outlive the command. `wall` is for how long ago a thing was,
// `self` the path of this program, which git asks for the forge's token.
Command repo_command(Forge& forge, Configuration& configuration, const dannan::config::Environment& environment, Terminal& terminal, Runner& git,
                     const dannan::contract::WallClock& wall, const std::string& self);

}  // namespace ilmarinen::cli
