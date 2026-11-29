//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// git's delta encoding, as a pack carries a deltified object
// (gitformat-pack, "Deltified representation"): the base's size and the
// result's size as little-endian base-128 numbers, then instructions, each
// either a copy of a range of the base or an insert of the bytes that
// follow it. Applying a delta is bounded: the result's declared size is
// checked against the caller's limit before anything is allocated, and every
// copy against the base.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace ilmarinen::git {

class MalformedDelta : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct DeltaSizes {
  uint64_t base;
  uint64_t result;
};

// The sizes a delta declares, without applying it. Throws MalformedDelta when
// they are truncated or past 64 bits.
DeltaSizes delta_sizes(std::span<const uint8_t> delta);

// The result of `delta` applied to `base`. Throws MalformedDelta when the
// declared base size is not base's, the declared result is past
// `max_result`, an instruction is the reserved 0, a copy reaches past the
// base, an insert past the delta, or the result is not the declared size.
std::vector<uint8_t> apply_delta(std::span<const uint8_t> base, std::span<const uint8_t> delta, uint64_t max_result);

// A delta that turns `base` into `target`, as git's diff-delta makes one:
// the base indexed in 16-byte blocks, the target scanned for the longest
// match at each step, copies of at most 0x10000 bytes, inserts of at most
// 127. Nothing when the delta would be `max_size` bytes or more, which is
// how a packer says "store this object whole instead". The index holds at
// most `max_base` bytes of the base; past that, nothing.
std::optional<std::vector<uint8_t>> create_delta(std::span<const uint8_t> base, std::span<const uint8_t> target, size_t max_size,
                                                 size_t max_base = size_t{64} << 20);

}  // namespace ilmarinen::git
