//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/git/pack_index.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace ilmarinen::git {

namespace {

constexpr std::array<uint8_t, 4> magic{'I', 'L', 'P', 'X'};
constexpr size_t header = 20;
constexpr size_t fanout_size = 256 * 4;

void put32(std::vector<uint8_t>& out, uint32_t value) {
  for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
}

void put64(std::vector<uint8_t>& out, uint64_t value) {
  for (int shift = 56; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
}

uint32_t get32(std::span<const uint8_t> bytes, size_t at) {
  uint32_t value = 0;
  for (size_t index = 0; index < 4; ++index) value = (value << 8) | bytes[at + index];
  return value;
}

uint64_t get64(std::span<const uint8_t> bytes, size_t at) {
  uint64_t value = 0;
  for (size_t index = 0; index < 8; ++index) value = (value << 8) | bytes[at + index];
  return value;
}

uint8_t format_byte(ObjectFormat format) { return format == ObjectFormat::sha1 ? 1 : 2; }

}  // namespace

std::vector<uint8_t> encode_pack_index(ObjectFormat format, uint32_t packs, std::vector<IndexEntry> entries) {
  for (const auto& entry : entries) {
    if (entry.id.format() != format) throw std::invalid_argument("pack index: an id not of the index's format");
    if (entry.pack >= packs) throw std::invalid_argument("pack index: a pack number not below the pack count");
  }
  std::sort(entries.begin(), entries.end(), [](const IndexEntry& a, const IndexEntry& b) { return a.id < b.id; });
  for (size_t at = 1; at < entries.size(); ++at) {
    if (entries[at - 1].id == entries[at].id) throw std::invalid_argument("pack index: the same id twice");
  }
  if (entries.size() > UINT32_MAX) throw std::invalid_argument("pack index: more ids than version 1 counts");

  std::vector<uint8_t> out(magic.begin(), magic.end());
  put32(out, pack_index_version);
  out.push_back(format_byte(format));
  out.insert(out.end(), 3, 0);
  put32(out, packs);
  put32(out, static_cast<uint32_t>(entries.size()));
  std::array<uint32_t, 256> fanout{};
  for (const auto& entry : entries) ++fanout[entry.id.raw()[0]];
  uint32_t running = 0;
  for (const auto count : fanout) {
    running += count;
    put32(out, running);
  }
  for (const auto& entry : entries) out.insert(out.end(), entry.id.raw().begin(), entry.id.raw().end());
  for (const auto& entry : entries) put32(out, entry.pack);
  for (const auto& entry : entries) put64(out, entry.offset);
  return out;
}

PackIndex PackIndex::parse(std::span<const uint8_t> bytes) {
  if (bytes.size() < header + fanout_size) throw MalformedIndex("pack index: shorter than its header");
  if (!std::equal(magic.begin(), magic.end(), bytes.begin())) throw MalformedIndex("pack index: not a pack index");
  if (get32(bytes, 4) != pack_index_version) throw MalformedIndex("pack index: a version other than 1");
  PackIndex index;
  switch (bytes[8]) {
    case 1:
      index._format = ObjectFormat::sha1;
      break;
    case 2:
      index._format = ObjectFormat::sha256;
      break;
    default:
      throw MalformedIndex("pack index: an unknown object format");
  }
  if (bytes[9] != 0 || bytes[10] != 0 || bytes[11] != 0) throw MalformedIndex("pack index: reserved bytes that are not zero");
  index._packs = get32(bytes, 12);
  const uint64_t count = get32(bytes, 16);
  const size_t id_size = raw_size(index._format);
  // Each entry takes its id, a pack number and an offset.
  const uint64_t body = count * (id_size + 4 + 8);
  if (bytes.size() - header - fanout_size != body) throw MalformedIndex("pack index: not the size its count says");
  index._count = static_cast<size_t>(count);
  index._fanout = header;
  index._ids = header + fanout_size;
  index._pack_numbers = index._ids + index._count * id_size;
  index._offsets = index._pack_numbers + index._count * 4;

  uint32_t previous = 0;
  for (size_t byte = 0; byte < 256; ++byte) {
    const auto value = get32(bytes, index._fanout + byte * 4);
    if (value < previous || value > count) throw MalformedIndex("pack index: a fan-out that is not a running count");
    previous = value;
  }
  if (previous != count) throw MalformedIndex("pack index: a fan-out that does not end at the count");
  for (size_t at = 0; at < index._count; ++at) {
    const auto id = bytes.subspan(index._ids + at * id_size, id_size);
    if (at > 0 && std::memcmp(id.data() - id_size, id.data(), id_size) >= 0) throw MalformedIndex("pack index: ids not strictly increasing");
    // The id must lie within its first byte's fan-out range.
    const uint32_t below = id[0] == 0 ? 0 : get32(bytes, index._fanout + (id[0] - 1u) * 4);
    const uint32_t through = get32(bytes, index._fanout + id[0] * 4u);
    if (at < below || at >= through) throw MalformedIndex("pack index: an id outside its fan-out range");
    if (get32(bytes, index._pack_numbers + at * 4) >= index._packs) throw MalformedIndex("pack index: a pack number not below the pack count");
  }
  index._bytes.assign(bytes.begin(), bytes.end());
  return index;
}

IndexEntry PackIndex::entry(size_t index) const {
  if (index >= _count) throw std::out_of_range("pack index: no such entry");
  const size_t id_size = raw_size(_format);
  const std::span<const uint8_t> bytes(_bytes);
  return {*ObjectId::from_raw(_format, bytes.subspan(_ids + index * id_size, id_size)), get32(bytes, _pack_numbers + index * 4),
          get64(bytes, _offsets + index * 8)};
}

std::optional<IndexEntry> PackIndex::find(const ObjectId& id) const {
  if (id.format() != _format || _count == 0) return std::nullopt;
  const std::span<const uint8_t> bytes(_bytes);
  const auto raw = id.raw();
  const size_t id_size = raw.size();
  size_t low = raw[0] == 0 ? 0 : get32(bytes, _fanout + (raw[0] - 1u) * 4);
  size_t high = get32(bytes, _fanout + raw[0] * 4u);
  while (low < high) {
    const size_t middle = low + (high - low) / 2;
    const int order = std::memcmp(bytes.data() + _ids + middle * id_size, raw.data(), id_size);
    if (order == 0) return entry(middle);
    if (order < 0) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return std::nullopt;
}

}  // namespace ilmarinen::git
