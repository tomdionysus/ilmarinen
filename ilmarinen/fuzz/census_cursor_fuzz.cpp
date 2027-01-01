//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A copy census cursor as a client sent it (`after` on the census's route).
// Nothing escapes; a cursor taken is at most census_cursor_max long and
// writes back to exactly its text, its one canonical form.

#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/repo/copy_census.h"

namespace {

using namespace ilmarinen::repo;

void check(std::span<const uint8_t> data) {
  const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
  const auto cursor = parse_census_cursor(text);
  if (!cursor) return;
  if (text.size() > census_cursor_max) throw std::logic_error("a cursor longer than census_cursor_max taken");
  if (to_string(*cursor) != text) throw std::logic_error("a cursor taken that does not write back to its text");
}

std::vector<uint8_t> bytes_of(std::string_view text) { return {text.begin(), text.end()}; }

const dannan::fuzz::Registration registration("census_cursor", check, [] {
  const std::string a(64, 'a'), b = std::string(63, '0') + "1";
  return std::vector<std::vector<uint8_t>>{
      bytes_of("1.m...0"),
      bytes_of("1.r.." + b + ".0"),
      bytes_of("1.p...0"),
      bytes_of("1.p." + a + "..7"),
      bytes_of("1.p." + b + "..18446744073709551615"),
      bytes_of("1.l." + a + "..0"),
      bytes_of("1.l." + a + "." + b + ".12"),
  };
});

}  // namespace
