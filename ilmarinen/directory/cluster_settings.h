//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The cluster-wide settings (TODO/2027-01-01-cluster-settings.md): what a
// value of one must be.

#include <string_view>

namespace ilmarinen::directory {

// Whether `url` is a public URL as https.public_url takes it: "https://", a
// host of letters, digits, '-' and '.', or a bracketed address, an optional
// port, and nothing after.
bool valid_public_url(std::string_view url) noexcept;

}  // namespace ilmarinen::directory
