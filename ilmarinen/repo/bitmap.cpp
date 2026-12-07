//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/bitmap.h"

#include <algorithm>
#include <bit>
#include <string>

namespace ilmarinen::repo {

namespace {

constexpr uint32_t fill_bit = uint32_t{1} << 31;
constexpr uint32_t clean_max = fill_bit - 1;
constexpr uint64_t ones = ~uint64_t{0};

size_t words_for(uint32_t bits) { return (static_cast<size_t>(bits) + 63) / 64; }

// The bits of the last word that lie within the set.
uint64_t last_mask(uint32_t bits) { return bits % 64 == 0 ? ones : (uint64_t{1} << (bits % 64)) - 1; }

bool clean(uint64_t word) { return word == 0 || word == ones; }

void put32(std::vector<uint8_t>& out, uint32_t value) {
  for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
}

void put64(std::vector<uint8_t>& out, uint64_t value) {
  for (int shift = 56; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
}

uint64_t get(std::span<const uint8_t> bytes, size_t at, size_t width) {
  uint64_t value = 0;
  for (size_t index = 0; index < width; ++index) value = (value << 8) | bytes[at + index];
  return value;
}

[[noreturn]] void malformed(const char* what) { throw MalformedBitmap(std::string("bitmap: ") + what); }

// Each run of `bytes`, checked as the coding requires: `fill(value, count)`
// for its clean words, `literal(word)` for each literal.
template <class Fill, class Literal>
void read_runs(std::span<const uint8_t> bytes, uint32_t bits, Fill fill, Literal literal) {
  const uint64_t words = words_for(bits);
  const bool partial = bits % 64 != 0;
  uint64_t at_word = 0;
  size_t at = 0;
  bool first = true;
  // The previous run's fill, when it ended with clean words: the next run
  // must not continue it unless it stopped at the bound.
  bool open = false;
  bool open_value = false;
  while (at < bytes.size()) {
    if (bytes.size() - at < 8) malformed("a run cut short");
    const auto head = static_cast<uint32_t>(get(bytes, at, 4));
    const auto literals = static_cast<uint32_t>(get(bytes, at + 4, 4));
    at += 8;
    const bool value = (head & fill_bit) != 0;
    const uint32_t count = head & clean_max;
    if (count == 0 && (value || !first)) malformed("a run of no clean words that is not the first, or fills with one");
    if (count == 0 && literals == 0) malformed("an empty run");
    if (open && count > 0 && value == open_value) malformed("clean words split across runs");
    if (at_word + count + literals > words) malformed("more words than the set holds");
    if (value && partial && at_word + count == words) malformed("a fill of ones over the last partial word");
    if ((bytes.size() - at) / 8 < literals) malformed("literals cut short");
    fill(value, count);
    at_word += count;
    for (uint32_t index = 0; index < literals; ++index, at += 8, ++at_word) {
      const uint64_t word = get(bytes, at, 8);
      if (clean(word)) malformed("a clean literal");
      if (at_word + 1 == words && (word & ~last_mask(bits)) != 0) malformed("a bit past the set's size");
      literal(word);
    }
    open = literals == 0 && count < clean_max;
    open_value = value;
    first = false;
  }
  if (at_word != words) malformed("fewer words than the set holds");
}

}  // namespace

Bitmap::Bitmap(uint32_t bits) : _bits(bits), _words(words_for(bits), 0) {}

bool Bitmap::test(uint32_t position) const {
  if (position >= _bits) throw std::out_of_range("bitmap: a position past the set");
  return (_words[position / 64] >> (position % 64)) & 1;
}

void Bitmap::set(uint32_t position) {
  if (position >= _bits) throw std::out_of_range("bitmap: a position past the set");
  _words[position / 64] |= uint64_t{1} << (position % 64);
}

Bitmap& Bitmap::operator|=(const Bitmap& other) {
  if (other._bits != _bits) throw std::invalid_argument("bitmap: sets of different sizes");
  for (size_t index = 0; index < _words.size(); ++index) _words[index] |= other._words[index];
  return *this;
}

Bitmap& Bitmap::subtract(const Bitmap& other) {
  if (other._bits != _bits) throw std::invalid_argument("bitmap: sets of different sizes");
  for (size_t index = 0; index < _words.size(); ++index) _words[index] &= ~other._words[index];
  return *this;
}

uint64_t Bitmap::count() const noexcept {
  uint64_t total = 0;
  for (const uint64_t word : _words) total += static_cast<uint64_t>(std::popcount(word));
  return total;
}

std::vector<uint32_t> Bitmap::positions() const {
  std::vector<uint32_t> out;
  for (size_t index = 0; index < _words.size(); ++index) {
    for (uint64_t word = _words[index]; word != 0; word &= word - 1)
      out.push_back(static_cast<uint32_t>(index * 64 + static_cast<size_t>(std::countr_zero(word))));
  }
  return out;
}

std::vector<uint8_t> encode_bitmap(const Bitmap& bitmap) {
  const auto& words = bitmap.words();
  std::vector<uint8_t> out;
  size_t at = 0;
  while (at < words.size()) {
    bool value = false;
    uint32_t count = 0;
    if (clean(words[at])) {
      const uint64_t fill = words[at];
      value = fill == ones;
      for (; at < words.size() && words[at] == fill && count < clean_max; ++at) ++count;
    }
    const size_t start = at;
    while (at < words.size() && !clean(words[at])) ++at;
    put32(out, (value ? fill_bit : 0) | count);
    put32(out, static_cast<uint32_t>(at - start));
    for (size_t index = start; index < at; ++index) put64(out, words[index]);
  }
  return out;
}

void check_bitmap(std::span<const uint8_t> bytes, uint32_t bits) {
  read_runs(bytes, bits, [](bool, uint32_t) {}, [](uint64_t) {});
}

Bitmap decode_bitmap(std::span<const uint8_t> bytes, uint32_t bits) {
  check_bitmap(bytes, bits);
  Bitmap out(bits);
  size_t at = 0;
  read_runs(
      bytes, bits,
      [&](bool value, uint32_t count) {
        std::fill_n(out._words.begin() + static_cast<ptrdiff_t>(at), count, value ? ones : 0);
        at += count;
      },
      [&](uint64_t word) { out._words[at++] = word; });
  return out;
}

}  // namespace ilmarinen::repo
