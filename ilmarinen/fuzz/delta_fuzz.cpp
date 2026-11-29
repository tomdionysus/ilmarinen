//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A delta and its base as a pack carries them: the first byte is the base's
// length, then the base, then the delta. Only MalformedDelta may escape, and
// a delta that applies gives exactly the size it declares and no more than
// the limit.

#include <algorithm>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/fuzz/seeds.h"
#include "ilmarinen/git/delta.h"

namespace {

using namespace ilmarinen::git;

void fail(const char* what) { throw std::logic_error(std::string("delta: ") + what); }

constexpr uint64_t limit = 1u << 20;

void check(std::span<const uint8_t> data) {
  if (data.empty()) return;
  const size_t base_size = std::min<size_t>(data[0], data.size() - 1);
  const auto base = data.subspan(1, base_size);
  const auto delta = data.subspan(1 + base_size);
  try {
    const auto sizes = delta_sizes(delta);
    const auto result = apply_delta(base, delta, limit);
    if (result.size() != sizes.result || result.size() > limit) fail("a result not the size it declared");
  } catch (const MalformedDelta&) {
  }
  // Creation, with the same bytes as a target: what it makes applies back
  // to exactly the target, and is never as large as it was told to stay under.
  const size_t bound = delta.size() + 64;
  if (const auto made = create_delta(base, delta, bound)) {
    if (made->size() >= bound) fail("a delta past its bound");
    std::vector<uint8_t> back;
    try {
      back = apply_delta(base, *made, limit);
    } catch (const MalformedDelta&) {
      fail("a created delta that does not apply");
    }
    if (!std::equal(back.begin(), back.end(), delta.begin(), delta.end())) fail("a created delta that does not give its target");
  }
}

const dannan::fuzz::Registration registration("delta", check, [] {
  using namespace std::string_view_literals;
  // Escapes are split from the letters after them: "\x05" "abcde", not "\x05abcde".
  return ilmarinen::fuzz::seeds(
      {"\x0b"
       "hello world\x0b\x0d\x91\x06\x05\x04, hi\x90\x04"sv,
       "\x05"
       "abcde\x05\x05\x90\x05"sv,
       "\x00\x00\x03\x03"
       "abc"sv});
});

}  // namespace
