//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/directory/cluster_settings.h"

#include <cctype>
#include <cstdint>
#include <stdexcept>
#include <variant>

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

const SettingSpec* find_setting(std::string_view name) noexcept {
  for (const auto& spec : cluster_settings)
    if (spec.name == name) return &spec;
  return nullptr;
}

// What is said of a refused value: the setting and what it takes, never the value.
std::string refusal(const SettingSpec& spec, const SettingValue& value) {
  const auto refused = [&] { return std::string(spec.name) + " takes " + std::string(spec.bounds); };
  if (spec.form == SettingForm::number) {
    const auto* number = std::get_if<uint64_t>(&value);
    if (!number || *number < spec.least || *number > spec.most) return refused();
    return {};
  }
  const auto* text = std::get_if<std::string>(&value);
  if (!text || text->size() > setting_text_max || !valid_public_url(*text)) return refused();
  return {};
}

ClusterValues values_of(const std::map<std::string, SettingValue>& set) {
  ClusterValues out;
  for (const auto& [name, value] : set) {
    const auto* spec = find_setting(name);
    if (!spec) throw std::invalid_argument("not a cluster setting: " + name);
    if (auto why = refusal(*spec, value); !why.empty()) throw std::invalid_argument(why);
    const auto number = [&] { return std::get<uint64_t>(value); };
    if (name == "lfs.max_object_bytes")
      out.lfs_max_object_bytes = number();
    else if (name == "ls_refs.max_prefixes")
      out.ls_refs_max_prefixes = static_cast<size_t>(number());
    else if (name == "https.public_url")
      out.public_url = std::get<std::string>(value);
    else if (name == "https.idle_ms")
      out.idle = std::chrono::milliseconds(number());
    else if (name == "maintenance.index.max_unnamed_packs")
      out.max_unnamed_packs = static_cast<size_t>(number());
    else if (name == "maintenance.index.growth_divisor")
      out.growth_divisor = static_cast<uint32_t>(number());
  }
  return out;
}

}  // namespace ilmarinen::directory
