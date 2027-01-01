//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/directory/cluster_settings.h"

#include <cctype>
#include <cstdint>

namespace ilmarinen::directory {

bool valid_public_url(std::string_view url) noexcept {
  constexpr std::string_view scheme = "https://";
  if (!url.starts_with(scheme) || url.size() > 253 + scheme.size() + 6) return false;
  auto rest = url.substr(scheme.size());
  if (rest.empty()) return false;
  if (rest.front() == '[') {
    const auto close = rest.find(']');
    if (close == std::string_view::npos || close == 1) return false;
    for (const char c : rest.substr(1, close - 1))
      if (!std::isxdigit(static_cast<unsigned char>(c)) && c != ':' && c != '.') return false;
    rest.remove_prefix(close + 1);
  } else {
    size_t host = 0;
    while (host < rest.size() && rest[host] != ':') {
      const char c = rest[host];
      if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '.') return false;
      ++host;
    }
    if (host == 0) return false;
    rest.remove_prefix(host);
  }
  if (rest.empty()) return true;
  if (rest.front() != ':' || rest.size() < 2 || rest.size() > 6) return false;
  uint32_t port = 0;
  for (const char c : rest.substr(1)) {
    if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    port = port * 10 + static_cast<uint32_t>(c - '0');
  }
  return port >= 1 && port <= 65535;
}

const SettingSpec* find_setting(std::string_view) noexcept { return nullptr; }

std::string refusal(const SettingSpec&, const SettingValue&) { return {}; }

ClusterValues values_of(const std::map<std::string, SettingValue>&) { return {}; }

}  // namespace ilmarinen::directory
