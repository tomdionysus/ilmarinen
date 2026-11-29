//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/git/delta.h"

#include <algorithm>
#include <cstdint>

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

namespace {

constexpr size_t block = 16;
constexpr uint32_t multiplier = 0x01000193;
// git's HASH_LIMIT: a bucket keeps at most this many offsets, so a base of
// one repeated block cannot make every lookup walk the whole base.
constexpr uint32_t bucket_limit = 64;
constexpr size_t max_copy = 0x10000;
constexpr size_t max_insert = 127;

uint32_t block_hash(const uint8_t* bytes) {
  uint32_t hash = 0;
  for (size_t index = 0; index < block; ++index) hash = hash * multiplier + bytes[index];
  return hash;
}

void write_size(std::vector<uint8_t>& out, uint64_t value) {
  while (value >= 0x80) {
    out.push_back(static_cast<uint8_t>(value | 0x80));
    value >>= 7;
  }
  out.push_back(static_cast<uint8_t>(value));
}

void write_insert(std::vector<uint8_t>& out, std::span<const uint8_t> bytes) {
  while (!bytes.empty()) {
    const size_t take = std::min(bytes.size(), max_insert);
    out.push_back(static_cast<uint8_t>(take));
    out.insert(out.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(take));
    bytes = bytes.subspan(take);
  }
}

void write_copy(std::vector<uint8_t>& out, size_t offset, size_t size) {
  while (size > 0) {
    const size_t take = std::min(size, max_copy);
    const size_t at = out.size();
    out.push_back(0x80);
    for (unsigned byte = 0; byte < 4; ++byte) {
      const auto value = static_cast<uint8_t>(offset >> (8 * byte));
      if (value != 0) {
        out[at] = static_cast<uint8_t>(out[at] | (1u << byte));
        out.push_back(value);
      }
    }
    // A size of 0x10000 is written as none: the format reads 0 as 0x10000.
    if (take != max_copy) {
      for (unsigned byte = 0; byte < 3; ++byte) {
        const auto value = static_cast<uint8_t>(take >> (8 * byte));
        if (value != 0) {
          out[at] = static_cast<uint8_t>(out[at] | (0x10u << byte));
          out.push_back(value);
        }
      }
    }
    offset += take;
    size -= take;
  }
}

}  // namespace

std::optional<std::vector<uint8_t>> create_delta(std::span<const uint8_t> base, std::span<const uint8_t> target, size_t max_size, size_t max_base) {
  if (base.size() > max_base || base.size() > UINT32_MAX) return std::nullopt;
  std::vector<uint8_t> out;
  write_size(out, base.size());
  write_size(out, target.size());

  // The base's blocks at every 16th offset, chained by hash.
  const size_t blocks = base.size() / block;
  size_t buckets = 1;
  while (buckets < blocks / 4 + 1) buckets <<= 1;
  constexpr uint32_t none = UINT32_MAX;
  std::vector<uint32_t> heads(buckets, none);
  std::vector<uint32_t> counts(buckets, 0);
  std::vector<uint32_t> next(blocks, none);
  for (size_t index = 0; index < blocks; ++index) {
    const auto slot = block_hash(base.data() + index * block) & (buckets - 1);
    if (counts[slot] >= bucket_limit) continue;
    ++counts[slot];
    next[index] = heads[slot];
    heads[slot] = static_cast<uint32_t>(index);
  }

  // Multiplier to the 15th power, to take the oldest byte out of a rolling hash.
  uint32_t oldest = 1;
  for (size_t index = 1; index < block; ++index) oldest *= multiplier;

  size_t literal = 0;
  size_t at = 0;
  bool fresh = true;
  uint32_t hash = 0;
  while (blocks > 0 && at + block <= target.size()) {
    if (fresh) {
      hash = block_hash(target.data() + at);
      fresh = false;
    }
    size_t best_length = 0;
    size_t best_offset = 0;
    for (auto index = heads[hash & (buckets - 1)]; index != none; index = next[index]) {
      const size_t offset = size_t{index} * block;
      size_t length = 0;
      while (offset + length < base.size() && at + length < target.size() && base[offset + length] == target[at + length]) ++length;
      if (length > best_length) {
        best_length = length;
        best_offset = offset;
      }
    }
    if (best_length >= block) {
      // Take back what the literal run already has that the base matches too.
      while (best_offset > 0 && at > literal && base[best_offset - 1] == target[at - 1]) {
        --best_offset;
        --at;
        ++best_length;
      }
      write_insert(out, target.subspan(literal, at - literal));
      write_copy(out, best_offset, best_length);
      at += best_length;
      literal = at;
      fresh = true;
      if (out.size() >= max_size) return std::nullopt;
      continue;
    }
    if (at + block >= target.size()) break;
    hash = (hash - target[at] * oldest) * multiplier + target[at + block];
    ++at;
    if (at - literal >= max_insert && out.size() + (at - literal) >= max_size) return std::nullopt;
  }
  write_insert(out, target.subspan(literal));
  if (out.size() >= max_size) return std::nullopt;
  return out;
}

}  // namespace ilmarinen::git
