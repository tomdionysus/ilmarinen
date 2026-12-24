//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A pattern, and after a NUL the text it is run over (cli/regexp.h). A pattern
// is read, or refused with a RegexpError and nothing else; every match has a
// span for each group, within the text, within the whole match, and in order.

#include <algorithm>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/cli/regexp.h"

namespace {

using namespace ilmarinen;

// What is before the first NUL, and what is after it.
std::pair<std::string_view, std::string_view> halves(std::span<const uint8_t> data) {
  const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
  const auto end = std::min(text.find('\0'), text.size());
  return {text.substr(0, end), end < text.size() ? text.substr(end + 1) : std::string_view()};
}

std::vector<uint8_t> of(std::string_view first, std::string_view second) {
  std::vector<uint8_t> out(first.begin(), first.end());
  out.push_back(0);
  out.insert(out.end(), second.begin(), second.end());
  return out;
}

void check(std::span<const uint8_t> data) {
  constexpr size_t longest_pattern = 256;
  constexpr size_t longest_text = 1024;
  const auto [pattern, text] = halves(data);
  if (pattern.size() > longest_pattern || text.size() > longest_text) return;
  try {
    const cli::Regexp made(pattern);
    const auto matches = made.find_all(text);
    const auto first = made.find(text);
    if (first.has_value() == matches.empty()) throw std::logic_error("find and find_all disagree on whether there is a match");
    size_t last = 0;
    for (const auto& match : matches) {
      if (match.size() != made.names().size()) throw std::logic_error("a match without a span for each group");
      const auto& whole = match.front();
      if (whole.begin < last || whole.begin > whole.end || whole.end > text.size()) throw std::logic_error("a match out of the text or out of order");
      last = whole.end;
      for (const auto& group : match) {
        if (group.begin == std::string_view::npos && group.end == std::string_view::npos) continue;
        if (group.begin > group.end || group.begin < whole.begin || group.end > whole.end) throw std::logic_error("a group out of its match");
      }
    }
  } catch (const cli::RegexpError&) {
  }
}

const dannan::fuzz::Registration registration("regexp", check, [] {
  return std::vector<std::vector<uint8_t>>{
      of("(?P<x>[a-z]+)|(\\d{2,4})", "ab 123 c"),
      of("^(a|b)*?$", "abab"),
      of("\\b\\pL+\\B", "one two"),
      of("[[:alpha:]\\-\\x{61}-z]", "a-z"),
      of("(?ms:^.+$)", "a\nb"),
      of("(a*)*", "aaab"),
      of("", "ab"),
  };
});

}  // namespace
