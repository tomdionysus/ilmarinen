//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/git/pack_index.h"

#include <algorithm>
#include <cstring>

namespace ilmarinen::git {

namespace {

constexpr std::array<uint8_t, 4> magic{'I', 'L', 'P', 'X'};
constexpr size_t header = 20;
constexpr size_t fanout_size = 256 * 4;
constexpr size_t name_size = std::tuple_size_v<PackName>;
// Each entry's type, pack number, offset and size, besides its id.
constexpr size_t entry_fields = 1 + 4 + 8 + 8;

constexpr uint8_t kind_pack = 1;
constexpr uint8_t kind_multi = 2;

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

bool valid_type(uint8_t type) { return type >= 1 && type <= 4; }

bool names_repeat(std::vector<PackName> names) {
  std::sort(names.begin(), names.end());
  return std::adjacent_find(names.begin(), names.end()) != names.end();
}

// A pack's header, before its first entry.
constexpr uint64_t pack_header = 12;
// A pack index's pack section: its length and piece size, before the pieces.
constexpr size_t pack_section = 16;

// The pieces `length` bytes take at `piece_bytes` each; length is nonzero.
uint64_t pieces_for(uint64_t length, uint64_t piece_bytes) { return (length - 1) / piece_bytes + 1; }

// Whether an entry at `offset` lies within a pack of `length`: after its
// header, before its checksum.
bool within(uint64_t offset, uint64_t length, ObjectFormat format) { return offset >= pack_header && offset < length - raw_size(format); }

std::vector<uint8_t> encode(ObjectFormat format, uint8_t kind, std::span<const PackName> names, uint32_t packs, std::vector<IndexEntry> entries,
                            const PackBytes* pack = nullptr) {
  if (pack) {
    if (pack->length < pack_header + raw_size(format)) throw std::invalid_argument("pack index: a pack shorter than its header and checksum");
    if (pack->piece_bytes == 0) throw std::invalid_argument("pack index: pieces of no bytes");
    if (pack->pieces.size() != pieces_for(pack->length, pack->piece_bytes)) throw std::invalid_argument("pack index: pieces other than the length takes");
  }
  for (const auto& entry : entries) {
    if (entry.id.format() != format) throw std::invalid_argument("pack index: an id not of the index's format");
    if (entry.pack >= packs) throw std::invalid_argument("pack index: a pack number not below the pack count");
    if (!valid_type(static_cast<uint8_t>(entry.type))) throw std::invalid_argument("pack index: not an object's type");
    if (pack && !within(entry.offset, pack->length, format)) throw std::invalid_argument("pack index: an entry outside its pack");
  }
  std::sort(entries.begin(), entries.end(), [](const IndexEntry& a, const IndexEntry& b) { return a.id < b.id; });
  for (size_t at = 1; at < entries.size(); ++at) {
    if (entries[at - 1].id == entries[at].id) throw std::invalid_argument("pack index: the same id twice");
  }
  if (entries.size() > UINT32_MAX) throw std::invalid_argument("pack index: more ids than version 1 counts");

  std::vector<uint8_t> out(magic.begin(), magic.end());
  put32(out, pack_index_version);
  out.push_back(format_byte(format));
  out.push_back(kind);
  out.insert(out.end(), 2, 0);
  put32(out, packs);
  put32(out, static_cast<uint32_t>(entries.size()));
  if (pack) {
    put64(out, pack->length);
    put64(out, pack->piece_bytes);
    for (const auto& piece : pack->pieces) out.insert(out.end(), piece.begin(), piece.end());
  }
  for (const auto& name : names) out.insert(out.end(), name.begin(), name.end());
  std::array<uint32_t, 256> fanout{};
  for (const auto& entry : entries) ++fanout[entry.id.raw()[0]];
  uint32_t running = 0;
  for (const auto count : fanout) {
    running += count;
    put32(out, running);
  }
  for (const auto& entry : entries) out.insert(out.end(), entry.id.raw().begin(), entry.id.raw().end());
  for (const auto& entry : entries) out.push_back(static_cast<uint8_t>(entry.type));
  for (const auto& entry : entries) put32(out, entry.pack);
  for (const auto& entry : entries) put64(out, entry.offset);
  for (const auto& entry : entries) put64(out, entry.size);
  return out;
}

}  // namespace

std::vector<uint8_t> encode_pack_index(ObjectFormat format, const PackBytes& bytes, std::vector<IndexEntry> entries) {
  return encode(format, kind_pack, {}, 1, std::move(entries), &bytes);
}

uint64_t pack_index_size(ObjectFormat format, uint64_t objects, uint64_t length, uint64_t piece_bytes) {
  return header + pack_section + pieces_for(length, piece_bytes) * name_size + fanout_size + objects * (raw_size(format) + entry_fields);
}

std::vector<uint8_t> encode_multi_pack_index(ObjectFormat format, std::span<const PackName> packs, std::vector<IndexEntry> entries) {
  if (packs.size() > UINT32_MAX) throw std::invalid_argument("pack index: more packs than version 1 counts");
  if (names_repeat({packs.begin(), packs.end()})) throw std::invalid_argument("pack index: the same pack named twice");
  return encode(format, kind_multi, packs, static_cast<uint32_t>(packs.size()), std::move(entries));
}

std::vector<uint8_t> multi_pack_index_of(ObjectFormat format, std::span<const IndexedPack> packs) {
  if (packs.size() > UINT32_MAX) throw std::invalid_argument("pack index: more packs than version 1 counts");
  std::vector<PackName> names;
  std::vector<IndexEntry> entries;
  for (size_t number = 0; number < packs.size(); ++number) {
    const auto* index = packs[number].index;
    if (!index) throw std::invalid_argument("pack index: a pack without its index");
    if (index->multi()) throw std::invalid_argument("pack index: a multi-pack index where a pack's index belongs");
    if (index->format() != format) throw std::invalid_argument("pack index: a pack's index of another format");
    names.push_back(packs[number].name);
    for (size_t at = 0; at < index->size(); ++at) {
      auto entry = index->entry(at);
      entry.pack = static_cast<uint32_t>(number);
      entries.push_back(entry);
    }
  }
  // Stable, so of one id the newest pack's entry, added first, stays first.
  std::stable_sort(entries.begin(), entries.end(), [](const IndexEntry& a, const IndexEntry& b) { return a.id < b.id; });
  entries.erase(std::unique(entries.begin(), entries.end(), [](const IndexEntry& a, const IndexEntry& b) { return a.id == b.id; }), entries.end());
  return encode_multi_pack_index(format, names, std::move(entries));
}

PackIndex PackIndex::parse(std::span<const uint8_t> bytes) {
  if (bytes.size() < header) throw MalformedIndex("pack index: shorter than its header");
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
  switch (bytes[9]) {
    case kind_pack:
      index._multi = false;
      break;
    case kind_multi:
      index._multi = true;
      break;
    default:
      throw MalformedIndex("pack index: an unknown kind");
  }
  if (bytes[10] != 0 || bytes[11] != 0) throw MalformedIndex("pack index: reserved bytes that are not zero");
  index._packs = get32(bytes, 12);
  if (!index._multi && index._packs != 1) throw MalformedIndex("pack index: a pack's index of other than one pack");
  const uint64_t count = get32(bytes, 16);
  const size_t id_size = raw_size(index._format);
  uint64_t section = 0;
  if (!index._multi) {
    if (bytes.size() < header + pack_section) throw MalformedIndex("pack index: shorter than its pack section");
    index._pack.length = get64(bytes, header);
    index._pack.piece_bytes = get64(bytes, header + 8);
    if (index._pack.length < pack_header + id_size) throw MalformedIndex("pack index: a pack shorter than its header and checksum");
    if (index._pack.piece_bytes == 0) throw MalformedIndex("pack index: pieces of no bytes");
    const uint64_t pieces = pieces_for(index._pack.length, index._pack.piece_bytes);
    // Bounded by the bytes before it is multiplied.
    if (pieces > (bytes.size() - header - pack_section) / name_size) throw MalformedIndex("pack index: not the size its counts say");
    section = pack_section + pieces * name_size;
    index._pack.pieces.resize(static_cast<size_t>(pieces));
    for (size_t at = 0; at < index._pack.pieces.size(); ++at)
      std::memcpy(index._pack.pieces[at].data(), bytes.data() + header + pack_section + at * name_size, name_size);
  }
  // Every size is at most 2^32 times a small constant, so none overflows.
  const uint64_t names = index._multi ? uint64_t{index._packs} * name_size : 0;
  const uint64_t body = count * (id_size + entry_fields);
  if (bytes.size() - header - section != names + fanout_size + body) throw MalformedIndex("pack index: not the size its counts say");
  index._count = static_cast<size_t>(count);
  index._fanout = header + static_cast<size_t>(section + names);
  index._ids = index._fanout + fanout_size;
  index._types = index._ids + index._count * id_size;
  index._pack_numbers = index._types + index._count;
  index._offsets = index._pack_numbers + index._count * 4;
  index._sizes = index._offsets + index._count * 8;

  if (index._multi) {
    index._names.resize(index._packs);
    for (size_t at = 0; at < index._names.size(); ++at) std::memcpy(index._names[at].data(), bytes.data() + header + at * name_size, name_size);
    if (names_repeat(index._names)) throw MalformedIndex("pack index: the same pack named twice");
  }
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
    if (!valid_type(bytes[index._types + at])) throw MalformedIndex("pack index: not an object's type");
    if (get32(bytes, index._pack_numbers + at * 4) >= index._packs) throw MalformedIndex("pack index: a pack number not below the pack count");
    if (!index._multi && !within(get64(bytes, index._offsets + at * 8), index._pack.length, index._format))
      throw MalformedIndex("pack index: an entry outside its pack");
  }
  index._bytes.assign(bytes.begin(), bytes.end());
  return index;
}

IndexEntry PackIndex::entry(size_t index) const {
  if (index >= _count) throw std::out_of_range("pack index: no such entry");
  const size_t id_size = raw_size(_format);
  const std::span<const uint8_t> bytes(_bytes);
  return {*ObjectId::from_raw(_format, bytes.subspan(_ids + index * id_size, id_size)), static_cast<ObjectType>(bytes[_types + index]),
          get64(bytes, _sizes + index * 8), get32(bytes, _pack_numbers + index * 4), get64(bytes, _offsets + index * 8)};
}

std::optional<IndexEntry> PackIndex::find(const ObjectId& id) const {
  const auto at = locate(id);
  if (!at) return std::nullopt;
  return entry(*at);
}

std::optional<size_t> PackIndex::locate(const ObjectId& id) const {
  if (id.format() != _format || _count == 0) return std::nullopt;
  const std::span<const uint8_t> bytes(_bytes);
  const auto raw = id.raw();
  const size_t id_size = raw.size();
  size_t low = raw[0] == 0 ? 0 : get32(bytes, _fanout + (raw[0] - 1u) * 4);
  size_t high = get32(bytes, _fanout + raw[0] * 4u);
  while (low < high) {
    const size_t middle = low + (high - low) / 2;
    const int order = std::memcmp(bytes.data() + _ids + middle * id_size, raw.data(), id_size);
    if (order == 0) return middle;
    if (order < 0) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return std::nullopt;
}

}  // namespace ilmarinen::git
