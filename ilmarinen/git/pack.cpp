//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/git/pack.h"

#include <algorithm>
#include <array>
#include <string>

namespace ilmarinen::git {

namespace {

constexpr size_t pack_header_size = 12;
constexpr size_t inflate_buffer_size = 64 * 1024;

bool valid_kind(uint8_t kind) noexcept { return (kind >= 1 && kind <= 4) || kind == 6 || kind == 7; }

ObjectType object_type(PackEntryKind kind) noexcept { return static_cast<ObjectType>(kind); }

uint32_t read_u32(std::span<const uint8_t> bytes) noexcept {
  return (uint32_t{bytes[0]} << 24) | (uint32_t{bytes[1]} << 16) | (uint32_t{bytes[2]} << 8) | uint32_t{bytes[3]};
}

// One more byte of an entry's size: seven bits at `shift`. Throws past 64 bits.
void add_size_bits(uint64_t& size, int& shift, uint8_t byte) {
  const uint64_t bits = byte & 0x7f;
  if (shift >= 64 || (shift > 57 && (bits >> (64 - shift)) != 0)) throw MalformedPack("pack entry: a size past 64 bits");
  size |= bits << shift;
  shift += 7;
}

// One more byte of an ofs-delta's negative offset, as git encodes it: each
// continuation adds one before shifting, so no offset has two spellings.
void add_offset_byte(uint64_t& offset, bool first, uint8_t byte) {
  if (!first) {
    if (offset >= (uint64_t{1} << 56)) throw MalformedPack("pack entry: a base offset past 64 bits");
    offset = ((offset + 1) << 7);
  }
  offset |= byte & 0x7f;
}

}  // namespace

std::optional<EntryHeader> parse_entry_header(ObjectFormat format, uint64_t offset, std::span<const uint8_t> bytes) {
  if (bytes.empty()) return std::nullopt;
  const uint8_t kind = (bytes[0] >> 4) & 0x7;
  if (!valid_kind(kind)) throw MalformedPack("pack entry: a type other than the four objects and the two deltas");
  EntryHeader header{static_cast<PackEntryKind>(kind), uint64_t{bytes[0]} & 0x0f, std::nullopt, std::nullopt, 0};
  size_t at = 1;
  int shift = 4;
  bool more = (bytes[0] & 0x80) != 0;
  while (more) {
    if (at == bytes.size()) return std::nullopt;
    add_size_bits(header.size, shift, bytes[at]);
    more = (bytes[at++] & 0x80) != 0;
  }
  if (header.kind == PackEntryKind::ref_delta) {
    if (bytes.size() - at < raw_size(format)) return std::nullopt;
    header.base_id = ObjectId::from_raw(format, bytes.subspan(at, raw_size(format)));
    at += raw_size(format);
  } else if (header.kind == PackEntryKind::ofs_delta) {
    uint64_t back = 0;
    bool first = true;
    do {
      if (at == bytes.size()) return std::nullopt;
      add_offset_byte(back, first, bytes[at]);
      first = false;
      more = (bytes[at++] & 0x80) != 0;
    } while (more);
    if (back == 0 || back > offset || offset - back < pack_header_size) throw MalformedPack("pack entry: an ofs-delta base outside the pack before it");
    header.base_offset = offset - back;
  }
  header.length = at;
  return header;
}

PackScanner::PackScanner(ObjectFormat format, PackLimits limits) : _format(format), _limits(limits), _pack(format), _buffer(inflate_buffer_size) {}

void PackScanner::finish() const {
  if (_state != State::done) throw MalformedPack("pack: it ends before its checksum");
}

void PackScanner::start_stream() {
  if (_entry.size > _limits.max_object_size) throw MalformedPack("pack entry: an inflated size past max_object_size");
  _inflater.reset(dannan::encoding::Inflater::Limits{_entry.size});
  if (_entry.is_delta()) {
    _object.reset();
  } else {
    _object.emplace(_format, object_type(_entry.kind), _entry.size);
  }
  _state = State::stream;
}

size_t PackScanner::inflate(std::span<const uint8_t> bytes, std::vector<PackEntry>& entries) {
  size_t used = 0;
  for (;;) {
    dannan::encoding::Inflater::Step step;
    try {
      step = _inflater.inflate(bytes.subspan(used), _buffer);
    } catch (const std::runtime_error& error) {
      throw MalformedPack(std::string("pack entry: its stream does not inflate: ") + error.what());
    }
    used += step.consumed;
    if (_object && step.produced > 0) _object->update(std::span<const uint8_t>(_buffer).first(step.produced));
    if (step.finished) {
      if (_inflater.total_out() != _entry.size) throw MalformedPack("pack entry: it inflates short of its size");
      _entry.length = _offset + used - _entry.offset;
      if (_object) _entry.id = _object->finish();
      entries.push_back(_entry);
      ++_seen;
      _state = _seen == _count ? State::trailer : State::entry_header;
      return used;
    }
    if (used == bytes.size() && step.produced < _buffer.size()) return used;
    if (step.consumed == 0 && step.produced == 0) return used;
  }
}

void PackScanner::feed(std::span<const uint8_t> bytes, std::vector<PackEntry>& entries) {
  if (bytes.size() > _limits.max_pack_bytes - std::min(_offset, _limits.max_pack_bytes)) throw MalformedPack("pack: past max_pack_bytes");
  size_t at = 0;
  while (at < bytes.size()) {
    const auto rest = bytes.subspan(at);
    size_t used = 0;
    bool hashed = true;
    switch (_state) {
      case State::header: {
        used = std::min(rest.size(), pack_header_size - _held.size());
        _held.insert(_held.end(), rest.begin(), rest.begin() + static_cast<ptrdiff_t>(used));
        if (_held.size() == pack_header_size) {
          if (!std::equal(_held.begin(), _held.begin() + 4, "PACK")) throw MalformedPack("pack: no PACK signature");
          const auto version = read_u32(std::span(_held).subspan(4, 4));
          if (version != 2 && version != 3) throw MalformedPack("pack: a version other than 2 or 3");
          _count = read_u32(std::span(_held).subspan(8, 4));
          if (_count > _limits.max_objects) throw MalformedPack("pack: an object count past max_objects");
          _held.clear();
          _state = _count == 0 ? State::trailer : State::entry_header;
        }
        break;
      }
      case State::entry_header: {
        used = 1;
        const uint8_t byte = rest[0];
        if (_held.empty()) {
          _entry = PackEntry{};
          _entry.offset = _offset;
          const uint8_t kind = (byte >> 4) & 0x7;
          if (!valid_kind(kind)) throw MalformedPack("pack entry: a type other than the four objects and the two deltas");
          _entry.kind = static_cast<PackEntryKind>(kind);
          _entry.size = byte & 0x0f;
          _shift = 4;
        } else {
          add_size_bits(_entry.size, _shift, byte);
        }
        _held.push_back(byte);
        if ((byte & 0x80) == 0) {
          _held.clear();
          if (_entry.is_delta()) {
            _entry.base_offset.reset();
            _state = State::base;
          } else {
            start_stream();
          }
        }
        break;
      }
      case State::base: {
        if (_entry.kind == PackEntryKind::ref_delta) {
          used = std::min(rest.size(), raw_size(_format) - _held.size());
          _held.insert(_held.end(), rest.begin(), rest.begin() + static_cast<ptrdiff_t>(used));
          if (_held.size() == raw_size(_format)) {
            _entry.base_id = ObjectId::from_raw(_format, _held);
            _held.clear();
            start_stream();
          }
          break;
        }
        used = 1;
        const uint8_t byte = rest[0];
        uint64_t back = _entry.base_offset.value_or(0);
        add_offset_byte(back, _held.empty(), byte);
        _entry.base_offset = back;
        _held.push_back(byte);
        if ((byte & 0x80) == 0) {
          _held.clear();
          if (back == 0 || back > _entry.offset || _entry.offset - back < pack_header_size) {
            throw MalformedPack("pack entry: an ofs-delta base outside the pack before it");
          }
          _entry.base_offset = _entry.offset - back;
          start_stream();
        }
        break;
      }
      case State::stream:
        used = inflate(rest, entries);
        // zlib with input and room always moves; never spin on it.
        if (used == 0) throw MalformedPack("pack entry: its stream makes no progress");
        break;
      case State::trailer: {
        hashed = false;
        if (!_expected) _expected = _pack.finish();
        used = std::min(rest.size(), raw_size(_format) - _held.size());
        _held.insert(_held.end(), rest.begin(), rest.begin() + static_cast<ptrdiff_t>(used));
        if (_held.size() == raw_size(_format)) {
          if (!std::equal(_held.begin(), _held.end(), _expected->raw().begin(), _expected->raw().end())) {
            throw MalformedPack("pack: its checksum is not its bytes'");
          }
          _held.clear();
          _checksum = _expected;
          _state = State::done;
        }
        break;
      }
      case State::done:
        throw MalformedPack("pack: bytes after its checksum");
    }
    if (hashed) _pack.update(rest.first(used));
    at += used;
    _offset += used;
  }
}

EntryReader memory_reader(std::span<const uint8_t> pack, ObjectFormat format, uint64_t max_object_size) {
  return [pack, format, max_object_size](const PackEntry& entry) {
    if (entry.offset >= pack.size() || entry.length > pack.size() - entry.offset) throw MalformedPack("pack entry: past the pack's bytes");
    const auto bytes = pack.subspan(entry.offset, entry.length);
    size_t at = 0;
    while (at < bytes.size() && (bytes[at] & 0x80) != 0) ++at;
    ++at;
    if (entry.kind == PackEntryKind::ofs_delta) {
      while (at < bytes.size() && (bytes[at] & 0x80) != 0) ++at;
      ++at;
    } else if (entry.kind == PackEntryKind::ref_delta) {
      at += raw_size(format);
    }
    if (at > bytes.size()) throw MalformedPack("pack entry: its header runs past it");
    if (entry.size > max_object_size) throw MalformedPack("pack entry: an inflated size past max_object_size");
    try {
      auto inflated = dannan::encoding::inflate(bytes.subspan(at), entry.size);
      if (inflated.bytes.size() != entry.size) throw MalformedPack("pack entry: it inflates short of its size");
      return std::move(inflated.bytes);
    } catch (const MalformedPack&) {
      throw;
    } catch (const std::runtime_error& error) {
      throw MalformedPack(std::string("pack entry: its stream does not inflate: ") + error.what());
    }
  };
}

std::vector<uint8_t> index_of(ObjectFormat format, const ResolvedPack& pack, const PackBytes& bytes) {
  std::vector<IndexEntry> entries;
  entries.reserve(pack.objects.size());
  for (const auto& object : pack.objects) entries.push_back({object.id, object.type, object.size, 0, object.offset});
  return encode_pack_index(format, bytes, std::move(entries));
}

PackWriter::PackWriter(ObjectFormat format, uint32_t count, PackSink sink, int level)
    : _format(format), _count(count), _sink(std::move(sink)), _level(level), _hasher(format) {
  if (level < 0 || level > 9) throw std::logic_error("pack writer: a level outside 0 to 9");
  const std::array<uint8_t, pack_header_size> header = {'P',
                                                        'A',
                                                        'C',
                                                        'K',
                                                        0,
                                                        0,
                                                        0,
                                                        2,
                                                        static_cast<uint8_t>(count >> 24),
                                                        static_cast<uint8_t>(count >> 16),
                                                        static_cast<uint8_t>(count >> 8),
                                                        static_cast<uint8_t>(count)};
  emit(header);
}

void PackWriter::emit(std::span<const uint8_t> bytes) {
  if (bytes.empty()) return;
  _hasher.update(bytes);
  _offset += bytes.size();
  _sink(bytes);
}

uint64_t PackWriter::begin_entry(PackEntryKind kind, uint64_t size, std::optional<uint64_t> base_offset, const std::optional<ObjectId>& base_id) {
  if (_finished) throw std::logic_error("pack writer: an entry after finish()");
  if (_offsets.size() == _count) throw std::logic_error("pack writer: more entries than its count");
  const uint64_t offset = _offset;
  std::vector<uint8_t> head;
  uint8_t byte = static_cast<uint8_t>((static_cast<uint8_t>(kind) << 4) | (size & 0x0f));
  size >>= 4;
  while (size != 0) {
    head.push_back(byte | 0x80);
    byte = size & 0x7f;
    size >>= 7;
  }
  head.push_back(byte);
  if (kind == PackEntryKind::ofs_delta) {
    if (!base_offset || !std::binary_search(_offsets.begin(), _offsets.end(), *base_offset)) {
      throw std::logic_error("pack writer: an ofs-delta base that is not an earlier entry");
    }
    // git's encoding: each continuation takes one off before shifting.
    uint64_t back = offset - *base_offset;
    std::array<uint8_t, 10> spelled{};
    size_t at = spelled.size() - 1;
    spelled[at] = back & 0x7f;
    while ((back >>= 7) != 0) {
      --back;
      spelled[--at] = static_cast<uint8_t>(0x80 | (back & 0x7f));
    }
    head.insert(head.end(), spelled.begin() + static_cast<ptrdiff_t>(at), spelled.end());
  } else if (kind == PackEntryKind::ref_delta) {
    if (!base_id || base_id->format() != _format) throw std::logic_error("pack writer: a ref-delta base of another format");
    head.insert(head.end(), base_id->raw().begin(), base_id->raw().end());
  }
  emit(head);
  _offsets.push_back(offset);
  return offset;
}

void PackWriter::deflate(std::span<const uint8_t> content) {
  dannan::encoding::Deflater deflater(_level);
  std::vector<uint8_t> buffer(inflate_buffer_size);
  size_t used = 0;
  for (;;) {
    const auto step = deflater.deflate(content.subspan(used), buffer, true);
    used += step.consumed;
    emit(std::span<const uint8_t>(buffer).first(step.produced));
    if (step.finished) return;
  }
}

uint64_t PackWriter::add_object(ObjectType type, std::span<const uint8_t> content) {
  const auto offset = begin_entry(static_cast<PackEntryKind>(type), content.size(), std::nullopt, std::nullopt);
  deflate(content);
  return offset;
}

uint64_t PackWriter::add_ofs_delta(uint64_t base_offset, std::span<const uint8_t> delta) {
  const auto offset = begin_entry(PackEntryKind::ofs_delta, delta.size(), base_offset, std::nullopt);
  deflate(delta);
  return offset;
}

uint64_t PackWriter::add_ref_delta(const ObjectId& base, std::span<const uint8_t> delta) {
  const auto offset = begin_entry(PackEntryKind::ref_delta, delta.size(), std::nullopt, base);
  deflate(delta);
  return offset;
}

uint64_t PackWriter::copy_entry(PackEntryKind kind, uint64_t size, std::optional<uint64_t> base_offset, std::optional<ObjectId> base_id,
                                std::span<const uint8_t> stream) {
  const auto offset = begin_entry(kind, size, base_offset, base_id);
  emit(stream);
  return offset;
}

uint64_t PackWriter::begin_copy(PackEntryKind kind, uint64_t size, std::optional<uint64_t> base_offset, std::optional<ObjectId> base_id) {
  return begin_entry(kind, size, base_offset, base_id);
}

void PackWriter::copy_more(std::span<const uint8_t> stream) {
  if (_finished) throw std::logic_error("pack writer: an entry after finish()");
  if (_offsets.empty()) throw std::logic_error("pack writer: a stream before any entry");
  emit(stream);
}

ObjectId PackWriter::finish() {
  if (_finished) throw std::logic_error("pack writer: finish() twice");
  if (_offsets.size() != _count) throw std::logic_error("pack writer: finish() short of its count");
  _finished = true;
  const auto checksum = _hasher.finish();
  _sink(checksum.raw());
  return checksum;
}

}  // namespace ilmarinen::git
