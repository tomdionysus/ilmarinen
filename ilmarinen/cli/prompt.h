//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <string>
#include <vector>

#include "ilmarinen/cli/configuration.h"
#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli {

// Whether a question may be asked: both streams are a terminal and the
// setting `prompt` is enabled.
bool can_prompt(const Terminal& terminal, Configuration& configuration);

// Asks which of `options` and answers its place. Anything but one of their
// numbers is asked again; throws Cancelled at the end of input.
size_t choose(Terminal& terminal, const std::string& question, const std::vector<std::string>& options);

// Asks yes or no; a line with nothing on it is `otherwise`. Throws Cancelled at
// the end of input.
bool confirm(Terminal& terminal, const std::string& question, bool otherwise);

// Asks for a line; one with nothing on it is `otherwise`. Throws Cancelled at
// the end of input.
std::string ask_for(Terminal& terminal, const std::string& question, const std::string& otherwise);

// Waits for `text` to be typed, whatever its case, before what cannot be
// undone. Anything else is asked again; throws Cancelled at the end of input.
void confirm_by_typing(Terminal& terminal, const std::string& text);

}  // namespace ilmarinen::cli
