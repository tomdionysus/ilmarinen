//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/configuration.h"
#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli {

// `ilm config get`, `set` and `list`, as `gh config`. Both must outlive it.
Command config_command(Configuration& configuration, Terminal& terminal);

}  // namespace ilmarinen::cli
