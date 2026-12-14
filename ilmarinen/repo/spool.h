//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// What a push or an LFS upload names its spool files from: random bytes,
// drawn from the composition root's source (the system's CSPRNG) and from a
// seeded one in tests. Dannan's pinned release has no entropy port; once the
// pin reaches one (dannan::crypto::Entropy), it takes this one's place.

#include <cstdint>
#include <functional>
#include <span>

namespace ilmarinen::repo {

// Fills `out` with random bytes. Called from any thread.
using Entropy = std::function<void(std::span<uint8_t> out)>;

}  // namespace ilmarinen::repo
