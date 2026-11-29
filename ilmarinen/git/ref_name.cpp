//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/git/ref_name.h"

namespace ilmarinen::git {

namespace {

bool valid_component(std::string_view component) {
  // Rules 1 and 6: no empty component, none beginning with '.' or ending with ".lock".
  if (component.empty() || component.front() == '.') return false;
  if (component.ends_with(".lock")) return false;
  return true;
}

}  // namespace

bool valid_ref_name(std::string_view name) noexcept {
  // Rule 9: not the single character '@'.
  if (name.empty() || name == "@") return false;
  // Rule 7: not ending with '.'.
  if (name.back() == '.') return false;
  // Rule 3: no "..". Rule 8: no "@{".
  if (name.find("..") != std::string_view::npos || name.find("@{") != std::string_view::npos) return false;
  for (const char raw : name) {
    const auto c = static_cast<unsigned char>(raw);
    // Rule 4: no control characters, space, ~, ^ or :. Rule 5: no ?, * or [. Rule 10: no backslash.
    if (c < 0x20 || c == 0x7f || c == ' ' || c == '~' || c == '^' || c == ':' || c == '?' || c == '*' || c == '[' || c == '\\') return false;
  }
  // Rule 2: at least two components. Rules 1 and 6 for each.
  size_t components = 0;
  size_t start = 0;
  while (true) {
    const auto slash = name.find('/', start);
    const auto component = name.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
    if (!valid_component(component)) return false;
    ++components;
    if (slash == std::string_view::npos) break;
    start = slash + 1;
  }
  return components >= 2;
}

}  // namespace ilmarinen::git
