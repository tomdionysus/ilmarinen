//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include "dannan/contract/time_source.h"
#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/configuration.h"
#include "ilmarinen/cli/forge.h"
#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli {

// `ilm token`: the access tokens of the user signed in, or for an
// administrator of any (TODO/2026-12-14-ilm.md, "Administration"). A new
// token's text is given once, in the new file `--output` names or else on
// standard output, and nowhere else; the forge keeps none. All that it is given must outlive the command.
Command token_command(Forge& forge, Configuration& configuration, Files& files, Terminal& terminal, const dannan::contract::WallClock& wall);

}  // namespace ilmarinen::cli
