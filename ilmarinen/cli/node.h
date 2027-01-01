//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include "dannan/config/config.h"
#include "dannan/contract/time_source.h"
#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/configuration.h"
#include "ilmarinen/cli/forge.h"
#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli {

// `ilm node`: the cluster's checks, an administrator's (TODO/2026-12-14-ilm.md,
// "Administration"). Each prints the evidence it was answered with, and a check
// that does not pass is exit code 1, its evidence printed all the same. The
// copy census waits on `pause` between asks of a page the node could not make
// yet, and bounds them by `time`, the steady one. All that it is given must
// outlive the command.
Command node_command(Forge& forge, Configuration& configuration, const dannan::config::Environment& environment, Terminal& terminal, Runner& git, Pause& pause,
                     const dannan::contract::TimeSource& time, const Surroundings& surroundings);

}  // namespace ilmarinen::cli
