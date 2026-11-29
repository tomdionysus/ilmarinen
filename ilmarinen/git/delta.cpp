//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/git/delta.h"

namespace ilmarinen::git {

namespace {

// A little-endian base-128 number at `at`, which moves past it.
uint64_t read_size(std::span<const uint8_t> delta, size_t& at) {
  uint64_t value = 0;
  unsigned shift = 0;
  while (true) {
    if (at >= delta.size()) throw MalformedDelta("delta: a size cut off");
    const uint8_t byte = delta[at++];
    const uint64_t bits = byte & 0x7fu;
    if (shift >= 64 || (shift > 0 && (bits >> (64 - shift)) != 0)) throw MalformedDelta("delta: a size past 64 bits");
    value |= bits << shift;
    if ((byte & 0x80u) == 0) return value;
    shift += 7;
  }
}

}  // namespace

DeltaSizes delta_sizes(std::span<const uint8_t> delta) {
  size_t at = 0;
  const auto base = read_size(delta, at);
  const auto result = read_size(delta, at);
  return {base, result};
}

std::vector<uint8_t> apply_delta(std::span<const uint8_t> base, std::span<const uint8_t> delta, uint64_t max_result) {
  size_t at = 0;
  const auto base_size = read_size(delta, at);
  const auto result_size = read_size(delta, at);
  if (base_size != base.size()) throw MalformedDelta("delta: the base is not the size the delta was made against");
  if (result_size > max_result) throw MalformedDelta("delta: a result past the limit");

  std::vector<uint8_t> out;
  out.reserve(static_cast<size_t>(result_size));
  while (at < delta.size()) {
    const uint8_t op = delta[at++];
    if (op & 0x80u) {
      uint64_t offset = 0;
      uint64_t size = 0;
      for (unsigned bit = 0; bit < 4; ++bit) {
        if (op & (1u << bit)) {
          if (at >= delta.size()) throw MalformedDelta("delta: a copy cut off");
          offset |= uint64_t{delta[at++]} << (8 * bit);
        }
      }
      for (unsigned bit = 0; bit < 3; ++bit) {
        if (op & (0x10u << bit)) {
          if (at >= delta.size()) throw MalformedDelta("delta: a copy cut off");
          size |= uint64_t{delta[at++]} << (8 * bit);
        }
      }
      if (size == 0) size = 0x10000;
      if (offset > base.size() || size > base.size() - offset) throw MalformedDelta("delta: a copy past the base");
      if (size > result_size - out.size()) throw MalformedDelta("delta: a result longer than declared");
      out.insert(out.end(), base.begin() + static_cast<std::ptrdiff_t>(offset), base.begin() + static_cast<std::ptrdiff_t>(offset + size));
    } else if (op != 0) {
      const size_t size = op;
      if (size > delta.size() - at) throw MalformedDelta("delta: an insert past the delta");
      if (size > result_size - out.size()) throw MalformedDelta("delta: a result longer than declared");
      out.insert(out.end(), delta.begin() + static_cast<std::ptrdiff_t>(at), delta.begin() + static_cast<std::ptrdiff_t>(at + size));
      at += size;
    } else {
      throw MalformedDelta("delta: the reserved instruction 0");
    }
  }
  if (out.size() != result_size) throw MalformedDelta("delta: a result shorter than declared");
  return out;
}

}  // namespace ilmarinen::git
