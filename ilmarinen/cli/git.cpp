//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/git.h"

#include <algorithm>
#include <string_view>

namespace ilmarinen::cli {
namespace {

// One word of the shell git runs its helper in.
std::string shell_word(const std::string& text) {
  const auto plain = [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || std::string_view("/._-+:@%,=").find(c) != std::string_view::npos;
  };
  if (!text.empty() && std::all_of(text.begin(), text.end(), plain)) return text;
  std::string out = "'";
  for (const char c : text) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
  return out + "'";
}

}  // namespace

std::string credential_helper(const std::string& self) { return "!" + shell_word(self) + " auth git-credential"; }

std::vector<std::string> signed_in_git(const std::string& self, const std::string& host, const std::vector<std::string>& words) {
  const std::string helper = "credential.https://" + host + ".helper=";
  // The empty one first: git forgets the helpers named before it.
  std::vector<std::string> out{"git", "-c", helper, "-c", helper + credential_helper(self)};
  out.insert(out.end(), words.begin(), words.end());
  return out;
}

}  // namespace ilmarinen::cli
