//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A reachability bitmap (design, section 4.5, "The reachability index"): a
// set of object positions, bit n for the object at position n, held in
// 64-bit words, and its run-length coding, which is how the index stores it.
//
// The coding is git's EWAH in spirit: a sequence of runs, each a count of
// clean words (all zero, or all one, by the run's fill bit) followed by a
// count of literal words and those words. All integers big-endian:
//   per run: fill (u32: bit 31 the fill value, bits 0 to 30 the count of
//   clean words), literal count (u32), the literals (u64 each).
// Only the greedy encoding is accepted, so every set has exactly one: a
// run's clean words are as many as follow it (to the 31-bit bound), a fill
// of ones never covers the last word when it is partial, a run of no clean
// words fills with zero and comes first, no run is empty, no literal is
// clean, and no bit is set past the set's size.
//
// Bytes come from other nodes: `check_bitmap` validates them without
// building the set, so a small coding cannot make a large allocation before
// its caller has bounded it. Not thread-safe; a const Bitmap may be read from
// any thread.

#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace ilmarinen::repo {

class MalformedBitmap : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

class Bitmap {
 public:
  Bitmap() = default;
  // A set of `bits` positions, none set.
  explicit Bitmap(uint32_t bits);

  uint32_t size() const noexcept { return _bits; }
  // Throws std::out_of_range for a position not below size().
  bool test(uint32_t position) const;
  void set(uint32_t position);
  // Every position either holds. Throws std::invalid_argument for sets of
  // different sizes.
  Bitmap& operator|=(const Bitmap& other);
  // The positions this holds and `other` does not. Throws as `|=` does.
  Bitmap& subtract(const Bitmap& other);
  // How many positions are set.
  uint64_t count() const noexcept;
  // Each position set, ascending.
  std::vector<uint32_t> positions() const;
  const std::vector<uint64_t>& words() const noexcept { return _words; }

  friend bool operator==(const Bitmap&, const Bitmap&) = default;

 private:
  friend Bitmap decode_bitmap(std::span<const uint8_t> bytes, uint32_t bits);

  uint32_t _bits = 0;
  std::vector<uint64_t> _words;
};

// The one coding of `bitmap`.
std::vector<uint8_t> encode_bitmap(const Bitmap& bitmap);
// Throws MalformedBitmap unless `bytes` is the one coding of a set of `bits`
// positions. Allocates nothing.
void check_bitmap(std::span<const uint8_t> bytes, uint32_t bits);
// The set `bytes` codes, checked as check_bitmap checks it.
Bitmap decode_bitmap(std::span<const uint8_t> bytes, uint32_t bits);

}  // namespace ilmarinen::repo
