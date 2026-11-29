//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/git/pack.h"

#include <algorithm>
#include <map>
#include <string>

#include "ilmarinen/git/delta.h"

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
      _offsets.push_back(_entry.offset);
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
          if (back == 0 || back > _entry.offset) throw MalformedPack("pack entry: an ofs-delta base before the pack");
          const uint64_t base = _entry.offset - back;
          if (!std::binary_search(_offsets.begin(), _offsets.end(), base)) throw MalformedPack("pack entry: an ofs-delta base that is not an entry");
          _entry.base_offset = base;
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

namespace {

class Resolver {
 public:
  Resolver(ObjectFormat format, std::span<const PackEntry> entries, const EntryReader& reader, const PackLimits& limits)
      : _format(format), _entries(entries), _reader(reader), _limits(limits), _resolved(entries.size()) {
    for (size_t i = 0; i < entries.size(); ++i) {
      const auto& entry = entries[i];
      if (entry.kind == PackEntryKind::ofs_delta) {
        if (!entry.base_offset) throw MalformedPack("pack entry: an ofs-delta without its base");
        _by_offset[*entry.base_offset].push_back(i);
      } else if (entry.kind == PackEntryKind::ref_delta) {
        if (!entry.base_id) throw MalformedPack("pack entry: a ref-delta without its base");
        _by_id[*entry.base_id].push_back(i);
      } else {
        if (!entry.id) throw MalformedPack("pack entry: a whole object without its id");
        _resolved[i] = ResolvedObject{entry.offset, object_type(entry.kind), entry.size, *entry.id, 0};
      }
    }
  }

  ResolvedPack run(const BaseLookup& lookup) {
    ResolvedPack out;
    for (size_t i = 0; i < _entries.size(); ++i) {
      if (_entries[i].is_delta()) continue;
      const auto& whole = *_resolved[i];
      if (!has_children(&_entries[i].offset, whole.id)) continue;
      const auto content = _reader(_entries[i]);
      descend(content, whole.type, &_entries[i].offset, whole.id, 0);
    }
    for (size_t i = 0; i < _entries.size(); ++i) {
      if (_resolved[i] || _entries[i].kind != PackEntryKind::ref_delta) continue;
      const auto& base = *_entries[i].base_id;
      auto outside = lookup ? lookup(base) : std::nullopt;
      if (!outside) throw MalformedPack("pack entry: a delta whose base neither the pack nor the repository holds");
      if (outside->content.size() > _limits.max_object_size) throw MalformedPack("pack entry: an outside base past max_object_size");
      out.outside_bases.push_back(base);
      descend(outside->content, outside->type, nullptr, base, 0);
    }
    for (auto& object : _resolved) {
      if (!object) throw MalformedPack("pack entry: a delta that cannot be resolved");
      out.objects.push_back(*object);
    }
    std::vector<ObjectId> ids;
    ids.reserve(out.objects.size());
    for (const auto& object : out.objects) ids.push_back(object.id);
    std::sort(ids.begin(), ids.end());
    if (std::adjacent_find(ids.begin(), ids.end()) != ids.end()) throw MalformedPack("pack: an object twice");
    std::sort(out.outside_bases.begin(), out.outside_bases.end());
    out.outside_bases.erase(std::unique(out.outside_bases.begin(), out.outside_bases.end()), out.outside_bases.end());
    return out;
  }

 private:
  bool has_children(const uint64_t* offset, const ObjectId& id) const { return (offset && _by_offset.contains(*offset)) || _by_id.contains(id); }

  // Every delta on `base`, then theirs: one chain of contents held at a time.
  void descend(const std::vector<uint8_t>& base, ObjectType type, const uint64_t* offset, const ObjectId& id, uint32_t depth) {
    std::vector<size_t> children;
    if (offset) {
      if (const auto found = _by_offset.find(*offset); found != _by_offset.end()) children = found->second;
    }
    if (const auto found = _by_id.find(id); found != _by_id.end()) children.insert(children.end(), found->second.begin(), found->second.end());
    for (const size_t child : children) {
      if (_resolved[child]) continue;
      if (depth + 1 > _limits.max_delta_depth) throw MalformedPack("pack entry: a delta chain past max_delta_depth");
      const auto& entry = _entries[child];
      std::vector<uint8_t> content;
      try {
        content = apply_delta(base, _reader(entry), _limits.max_object_size);
      } catch (const MalformedDelta& error) {
        throw MalformedPack(std::string("pack entry: ") + error.what());
      }
      const auto child_id = object_id(_format, type, content);
      _resolved[child] = ResolvedObject{entry.offset, type, content.size(), child_id, depth + 1};
      descend(content, type, &entry.offset, child_id, depth + 1);
    }
  }

  ObjectFormat _format;
  std::span<const PackEntry> _entries;
  const EntryReader& _reader;
  const PackLimits& _limits;
  std::vector<std::optional<ResolvedObject>> _resolved;
  std::map<uint64_t, std::vector<size_t>> _by_offset;
  std::map<ObjectId, std::vector<size_t>> _by_id;
};

}  // namespace

ResolvedPack resolve_deltas(ObjectFormat format, std::span<const PackEntry> entries, const EntryReader& reader, const BaseLookup& lookup,
                            const PackLimits& limits) {
  return Resolver(format, entries, reader, limits).run(lookup);
}

}  // namespace ilmarinen::git
