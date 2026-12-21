//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <string>
#include <vector>

#include "ilmarinen/cli/command.h"

namespace ilmarinen::cli {

// `ilm` itself: the commands it is given, `version`, and the topics that
// `ilm help` has beside them.
Command root_command(const std::string& version, std::vector<Command> commands, Terminal& terminal);

}  // namespace ilmarinen::cli
