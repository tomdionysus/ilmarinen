//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "dannan/json/json.h"
#include "ilmarinen/cli/flags.h"
#include "ilmarinen/cli/forge.h"

namespace ilmarinen::cli {

// The most a list shows: its `--limit`, 30 unless given. Throws UsageError for
// what is no count.
size_t limit_of(const Arguments& arguments);

struct Listing {
  std::vector<dannan::json::value> items;
  // There are, or with a filter may be, more than were asked for.
  bool more = false;
};

// Up to `limit` items of the forge's list at `path`, page after page and no
// further than it must go; only those `wanted` answers true for, when it is
// given. `what` names one item for the message when the answer is no list.
Listing listing(Forge& forge, const std::string& host, const std::string& path, size_t limit, const std::string& what,
                const std::function<bool(const dannan::json::value&)>& wanted = {});

}  // namespace ilmarinen::cli
