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

// A user as the forge's API gives it.
struct User {
  std::string id;
  std::string name;
  std::string full_name;
  std::string email;
  bool admin = false;
  // "active" or "suspended".
  std::string state;
  bool needs_rename = false;
  std::string created_at;
};

// The user `name` names, whatever its case. Only an administrator's token may
// ask. Throws std::runtime_error when there is none.
User find_user(Forge& forge, const std::string& host, const std::string& name);
// The user a host is signed in to as.
User signed_in_user(Forge& forge, const std::string& host);

// `ilm user`: the forge's users, an administrator's to manage. gh has no such
// group; it has the shape of gh's others (TODO/2026-12-14-ilm.md). All that it
// is given must outlive the command.
Command user_command(Forge& forge, Configuration& configuration, Terminal& terminal, const dannan::contract::WallClock& wall);

}  // namespace ilmarinen::cli
