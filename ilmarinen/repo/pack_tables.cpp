//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/pack_tables.h"

#include <algorithm>
#include <array>
#include <span>
#include <stdexcept>
#include <string>

namespace ilmarinen::repo {
namespace {

// A read for one lookup, where the next will be elsewhere.
constexpr size_t lookup_window = size_t{8} << 10;

// An entry: offset, length, size, kind, then its base's offset, its base's id
// or its own id, whichever its kind has.
constexpr size_t entry_fields = 8 + 8 + 8 + 1;
// An object, after its id: type, size, offset, depth.
constexpr size_t object_fields = 1 + 8 + 8 + 4;

// The filter on links: its sets, and the ids and types in each. A set's place
// is its ids' first two bytes, which are as good as random. Four to a set, so
// that a directory of ten thousand names passes once and not each time one of
// them changes.
constexpr size_t seen_sets = size_t{1} << 14;
constexpr size_t seen_ways = 4;

// One record as it is put together: no record is wider than its bytes.
class Record {
 public:
  template <typename Number>
  void number(Number value) {
    for (size_t shift = sizeof(Number) * 8; shift > 0; shift -= 8) _bytes[_size++] = static_cast<uint8_t>(value >> (shift - 8));
  }
  void byte(uint8_t value) { _bytes[_size++] = value; }
  void id(const git::ObjectId& id) {
    std::copy(id.raw().begin(), id.raw().end(), _bytes.begin() + static_cast<ptrdiff_t>(_size));
    _size += id.raw().size();
  }
  // Zeros up to `width`.
  void fill(size_t width) { _size = width; }
  std::span<const uint8_t> bytes() const { return {_bytes.data(), _size}; }

 private:
  std::array<uint8_t, 80> _bytes{};
  size_t _size = 0;
};

template <typename Number>
Number number_at(std::span<const uint8_t> record, size_t at) {
  Number out = 0;
  for (size_t i = 0; i < sizeof(Number); ++i) out = static_cast<Number>((out << 8) | record[at + i]);
  return out;
}

git::ObjectId id_at(git::ObjectFormat format, std::span<const uint8_t> record, size_t at) {
  return *git::ObjectId::from_raw(format, record.subspan(at, git::raw_size(format)));
}

git::PackEntry entry_from(git::ObjectFormat format, std::span<const uint8_t> record) {
  git::PackEntry out;
  out.offset = number_at<uint64_t>(record, 0);
  out.length = number_at<uint64_t>(record, 8);
  out.size = number_at<uint64_t>(record, 16);
  out.kind = static_cast<git::PackEntryKind>(record[24]);
  if (out.kind == git::PackEntryKind::ofs_delta)
    out.base_offset = number_at<uint64_t>(record, entry_fields);
  else if (out.kind == git::PackEntryKind::ref_delta)
    out.base_id = id_at(format, record, entry_fields);
  else
    out.id = id_at(format, record, entry_fields);
  return out;
}

git::ResolvedObject object_from(git::ObjectFormat format, std::span<const uint8_t> record) {
  const auto at = git::raw_size(format);
  return {number_at<uint64_t>(record, at + 9), static_cast<git::ObjectType>(record[at]), number_at<uint64_t>(record, at + 1), id_at(format, record, 0),
          number_at<uint32_t>(record, at + 17)};
}

}  // namespace

std::unique_ptr<SpoolTable> TableSpace::table(std::string_view name, size_t width, SpoolTable::Order order) const {
  auto path = base;
  path += "." + std::string(name);
  return std::make_unique<SpoolTable>(files, room, std::move(path), width, order, options);
}

PackEntries::PackEntries(git::ObjectFormat format, const TableSpace& space)
    : _format(format),
      _entries(space.table("entries", entry_fields + git::raw_size(format), SpoolTable::Order::appended)),
      _whole(space.table("whole", git::raw_size(format), SpoolTable::Order::sorted)),
      _by_offset(space.table("offsets", 8 + 8, SpoolTable::Order::sorted)),
      _by_id(space.table("bases", git::raw_size(format) + 8, SpoolTable::Order::sorted)) {}

void PackEntries::append(const git::PackEntry& entry) {
  const auto number = _entries->size();
  Record record;
  record.number(entry.offset);
  record.number(entry.length);
  record.number(entry.size);
  record.byte(static_cast<uint8_t>(entry.kind));
  Record key;
  if (entry.kind == git::PackEntryKind::ofs_delta) {
    if (!entry.base_offset) throw git::MalformedPack("pack entry: an ofs-delta without its base");
    record.number(*entry.base_offset);
    key.number(*entry.base_offset);
    key.number(number);
    _by_offset->append(key.bytes());
  } else if (entry.kind == git::PackEntryKind::ref_delta) {
    if (!entry.base_id) throw git::MalformedPack("pack entry: a ref-delta without its base");
    record.id(*entry.base_id);
    key.id(*entry.base_id);
    key.number(number);
    _by_id->append(key.bytes());
  } else {
    if (!entry.id) throw git::MalformedPack("pack entry: a whole object without its id");
    record.id(*entry.id);
    _whole->append(entry.id->raw());
  }
  record.fill(_entries->width());
  _entries->append(record.bytes());
}

void PackEntries::seal() {
  _entries->seal();
  _whole->seal();
  _by_offset->seal();
  _by_id->seal();
}

size_t PackEntries::held() const { return _entries->held() + _whole->held() + _by_offset->held() + _by_id->held(); }

std::vector<git::ObjectId> PackEntries::outside_candidates() const {
  std::vector<git::ObjectId> out;
  SpoolTable::Reader whole(*_whole);
  SpoolTable::Reader bases(*_by_id);
  uint64_t at = 0;
  for (uint64_t position = 0; position < _by_id->size(); ++position) {
    const auto base = id_at(_format, bases.at(position), 0);
    if (!out.empty() && out.back() == base) continue;
    while (at < _whole->size() && id_at(_format, whole.at(at), 0) < base) ++at;
    if (at == _whole->size() || id_at(_format, whole.at(at), 0) != base) out.push_back(base);
  }
  return out;
}

PackEntries::Reader::Reader(const PackEntries& entries)
    : _entries(entries),
      _in_order(*entries._entries),
      _anywhere(*entries._entries, lookup_window),
      _by_offset(*entries._by_offset, lookup_window),
      _by_id(*entries._by_id, lookup_window) {}

git::PackEntry PackEntries::Reader::next(uint64_t number) { return entry_from(_entries._format, _in_order.at(number)); }
git::PackEntry PackEntries::Reader::at(uint64_t number) { return entry_from(_entries._format, _anywhere.at(number)); }

PackEntries::Reader::Range PackEntries::Reader::on_offset(uint64_t base) {
  Record key;
  key.number(base);
  Range out;
  out.first = _by_offset.lower_bound(key.bytes());
  out.last = out.first;
  while (out.last < _entries._by_offset->size() && number_at<uint64_t>(_by_offset.at(out.last), 0) == base) ++out.last;
  return out;
}

PackEntries::Reader::Range PackEntries::Reader::on_id(const git::ObjectId& base) {
  const auto first = _by_id.lower_bound(base.raw());
  if (first == _entries._by_id->size() || base_at(first) != base) return {first, first};
  return from_id(first);
}

PackEntries::Reader::Range PackEntries::Reader::from_id(uint64_t position) {
  const auto base = base_at(position);
  Range out{position, position + 1};
  while (out.last < _entries._by_id->size() && base_at(out.last) == base) ++out.last;
  return out;
}

uint64_t PackEntries::Reader::number_on_offset(uint64_t position) { return number_at<uint64_t>(_by_offset.at(position), 8); }
uint64_t PackEntries::Reader::number_on_id(uint64_t position) { return number_at<uint64_t>(_by_id.at(position), git::raw_size(_entries._format)); }
git::ObjectId PackEntries::Reader::base_at(uint64_t position) { return id_at(_entries._format, _by_id.at(position), 0); }

PackObjects::PackObjects(git::ObjectFormat format, const TableSpace& space)
    : _format(format), _objects(space.table("objects", git::raw_size(format) + object_fields, SpoolTable::Order::sorted)) {}

void PackObjects::append(const git::ResolvedObject& object) {
  Record record;
  record.id(object.id);
  record.byte(static_cast<uint8_t>(object.type));
  record.number(object.size);
  record.number(object.offset);
  record.number(object.depth);
  _objects->append(record.bytes());
}

void PackObjects::seal() {
  _objects->seal();
  SpoolTable::Reader reader(*_objects);
  std::optional<git::ObjectId> before;
  for (uint64_t index = 0; index < _objects->size(); ++index) {
    const auto id = id_at(_format, reader.at(index), 0);
    if (before == id) throw git::MalformedPack("pack: an object twice");
    before = id;
  }
}

PackObjects::Reader::Reader(const PackObjects& objects) : _objects(objects), _in_order(*objects._objects), _anywhere(*objects._objects, lookup_window) {}

git::ResolvedObject PackObjects::Reader::at(uint64_t index) { return object_from(_objects._format, _in_order.at(index)); }

std::optional<git::ResolvedObject> PackObjects::Reader::find(const git::ObjectId& id) {
  const auto index = _anywhere.lower_bound(id.raw());
  if (index == _objects._objects->size()) return std::nullopt;
  auto object = object_from(_objects._format, _anywhere.at(index));
  if (object.id != id) return std::nullopt;
  return object;
}

PackLinks::PackLinks(git::ObjectFormat format, const TableSpace& space)
    : _format(format),
      _links(space.table("links", git::raw_size(format) + 1 + git::raw_size(format), SpoolTable::Order::sorted)),
      _seen(seen_sets * seen_ways * (git::raw_size(format) + 1)) {}

void PackLinks::add(const git::ObjectId& id, git::ObjectType type, const git::ObjectId& referrer) {
  Record record;
  record.id(id);
  record.byte(static_cast<uint8_t>(type));
  if (seen(record.bytes())) return;
  record.id(referrer);
  _links->append(record.bytes());
}

// No type is 0, so an empty place matches no key.
bool PackLinks::seen(std::span<const uint8_t> key) {
  const auto set = ((size_t{key[0]} << 8) | key[1]) % seen_sets;
  const auto first = _seen.begin() + static_cast<ptrdiff_t>(set * seen_ways * key.size());
  const auto width = static_cast<ptrdiff_t>(key.size());
  size_t way = 0;
  while (way < seen_ways && !std::equal(key.begin(), key.end(), first + static_cast<ptrdiff_t>(way) * width)) ++way;
  const bool found = way < seen_ways;
  // Those before it, or all but the last, move down one, and it goes first.
  const auto moved = static_cast<ptrdiff_t>(found ? way : seen_ways - 1) * width;
  std::copy_backward(first, first + moved, first + moved + width);
  std::copy(key.begin(), key.end(), first);
  return found;
}

PackLinks::Link PackLinks::Reader::at(uint64_t index) {
  const auto record = _in_order.at(index);
  const auto width = git::raw_size(_links._format);
  return {id_at(_links._format, record, 0), static_cast<git::ObjectType>(record[width]), id_at(_links._format, record, width + 1)};
}

PackIds::PackIds(git::ObjectFormat format, const TableSpace& space, std::string_view name)
    : _format(format), _ids(space.table(name, git::raw_size(format), SpoolTable::Order::sorted)) {}

void PackIds::add(const git::ObjectId& id) {
  if (_last == id) return;
  _ids->append(id.raw());
  _last = id;
}

PackIds::Reader::Reader(const PackIds& ids) : _ids(ids), _in_order(*ids._ids), _anywhere(*ids._ids, lookup_window) {}

git::ObjectId PackIds::Reader::at(uint64_t index) { return id_at(_ids._format, _in_order.at(index), 0); }

bool PackIds::Reader::contains(const git::ObjectId& id) {
  const auto index = _anywhere.lower_bound(id.raw());
  return index < _ids.size() && id_at(_ids._format, _anywhere.at(index), 0) == id;
}

}  // namespace ilmarinen::repo
