//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Seeds written in the targets themselves, as text: each target's seeds are
// valid inputs of its format, so a mutation starts past the first check.

#include <cstdint>
#include <initializer_list>
#include <string_view>
#include <vector>

namespace ilmarinen::fuzz {

inline std::vector<std::vector<uint8_t>> seeds(std::initializer_list<std::string_view> texts) {
  std::vector<std::vector<uint8_t>> out;
  for (const auto text : texts) out.emplace_back(text.begin(), text.end());
  return out;
}

}  // namespace ilmarinen::fuzz
