//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/repack.h"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace ilmarinen::repo {
namespace {

[[noreturn]] void overflow() { throw std::invalid_argument("geometric repack: object counts past what 64 bits hold"); }

// factor * value, refusing what overflows.
uint64_t times(uint32_t factor, uint64_t value) {
  if (value > UINT64_MAX / factor) overflow();
  return value * factor;
}

uint64_t plus(uint64_t a, uint64_t b) {
  if (a > UINT64_MAX - b) overflow();
  return a + b;
}

}  // namespace

std::vector<PackId> geometric_roll_up(std::vector<PackWeight> packs, uint32_t factor) {
  if (factor < 2) throw std::invalid_argument("geometric repack: a factor below two");
  std::sort(packs.begin(), packs.end(), [](const PackWeight& a, const PackWeight& b) {
    if (a.objects != b.objects) return a.objects < b.objects;
    return a.pack < b.pack;
  });
  std::vector<PackId> ids;
  for (const auto& weight : packs) ids.push_back(weight.pack);
  std::sort(ids.begin(), ids.end());
  if (std::adjacent_find(ids.begin(), ids.end()) != ids.end()) throw std::invalid_argument("geometric repack: a pack listed twice");

  // From the largest down, the first pack less than `factor` times the next
  // smaller: everything below it is out of progression.
  size_t split = 0;
  for (size_t at = packs.size(); at-- > 1;) {
    if (packs[at].objects < times(factor, packs[at - 1].objects)) {
      split = at;
      break;
    }
  }
  if (split > 0) {
    // The roll-up grows past each pack less than `factor` times it.
    uint64_t total = 0;
    for (size_t at = 0; at < split; ++at) total = plus(total, packs[at].objects);
    while (split < packs.size() && packs[split].objects < times(factor, total)) {
      total = plus(total, packs[split].objects);
      ++split;
    }
  }
  std::vector<PackId> out;
  for (size_t at = 0; at < split; ++at) out.push_back(packs[at].pack);
  return out;
}

std::vector<uint64_t> kept_by_source(std::span<const RollSource> sources) {
  std::vector<uint64_t> out;
  for (size_t source = 0; source < sources.size(); ++source) {
    if (!sources[source].index) throw std::invalid_argument("repack: a pack with no index");
    const auto& index = *sources[source].index;
    uint64_t kept = 0;
    for (size_t at = 0; at < index.size(); ++at) {
      const auto id = index.entry(at).id;
      bool older = false;
      for (size_t before = 0; before < source && !older; ++before) older = sources[before].index->locate(id).has_value();
      if (!older) ++kept;
    }
    out.push_back(kept);
  }
  return out;
}

std::vector<RollWriter::Source> RollWriter::prepared(git::ObjectFormat format, const std::vector<RollSource>& sources) {
  if (sources.empty()) throw std::invalid_argument("repack: no packs to roll up");
  const auto hash = git::raw_size(format);
  std::vector<Source> out;
  for (const auto& source : sources) {
    if (!source.index) throw std::invalid_argument("repack: a pack with no index");
    const auto& index = *source.index;
    if (index.multi()) throw std::invalid_argument("repack: a multi-pack index given as a pack");
    if (index.format() != format) throw std::invalid_argument("repack: a pack of another object format");
    if (index.size() != source.header_count)
      throw std::invalid_argument("repack: a pack whose header counts " + std::to_string(source.header_count) + " entries and whose index lists " +
                                  std::to_string(index.size()));
    const auto length = index.pack_bytes().length;
    if (length < 12 + hash) throw std::invalid_argument("repack: a pack shorter than its header and checksum");
    Source prepared_source;
    prepared_source.index = &index;
    for (size_t at = 0; at < index.size(); ++at) {
      const auto entry = index.entry(at);
      bool older = false;
      for (size_t before = 0; before < out.size() && !older; ++before) older = out[before].index->locate(entry.id).has_value();
      prepared_source.entries.push_back({entry.offset, 0, static_cast<uint32_t>(at), !older, std::nullopt});
    }
    auto& entries = prepared_source.entries;
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.offset < b.offset; });
    const uint64_t end = length - hash;
    if (entries.empty() ? end != 12 : entries.front().offset != 12)
      throw std::invalid_argument("repack: a pack holding bytes before the first entry its index lists");
    for (size_t at = 0; at < entries.size(); ++at) {
      const uint64_t next = at + 1 < entries.size() ? entries[at + 1].offset : end;
      if (next <= entries[at].offset) throw std::invalid_argument("repack: an index entry outside its pack or two at one offset");
      entries[at].length = next - entries[at].offset;
    }
    prepared_source.by_position.resize(entries.size());
    for (size_t at = 0; at < entries.size(); ++at) prepared_source.by_position[entries[at].position] = static_cast<uint32_t>(at);
    out.push_back(std::move(prepared_source));
  }
  return out;
}

uint32_t RollWriter::counted(const std::vector<Source>& sources) {
  uint64_t count = 0;
  for (const auto& source : sources)
    for (const auto& entry : source.entries) count += entry.kept ? 1 : 0;
  if (count > UINT32_MAX) throw std::invalid_argument("repack: objects past the 2^32 - 1 a pack header counts");
  return static_cast<uint32_t>(count);
}

RollWriter::RollWriter(git::ObjectFormat format, std::vector<RollSource> sources, git::PackSink sink)
    : _format(format), _sources(prepared(format, sources)), _count(counted(_sources)), _writer(format, _count, std::move(sink)) {}

void RollWriter::next_entry() {
  _begun = false;
  _done = 0;
  _held.clear();
  ++_entry;
}

uint64_t RollWriter::kept_offset(const git::ObjectId& id) const {
  // The first source holding it holds the kept copy.
  for (const auto& source : _sources) {
    const auto position = source.index->locate(id);
    if (!position) continue;
    const auto& entry = source.entries[source.by_position[*position]];
    if (!entry.moved) throw git::MalformedPack("repack: a delta's base is not written before it");
    return *entry.moved;
  }
  throw git::MalformedPack("repack: a delta's base is in no pack rolled up");
}

void RollWriter::begin(Entry& entry, const git::EntryHeader& header) {
  std::optional<uint64_t> base;
  if (header.kind == git::PackEntryKind::ofs_delta) {
    const auto& source = _sources[_source];
    const auto at = std::lower_bound(source.entries.begin(), source.entries.end(), *header.base_offset,
                                     [](const Entry& candidate, uint64_t offset) { return candidate.offset < offset; });
    if (at == source.entries.end() || at->offset != *header.base_offset) throw git::MalformedPack("repack: an OFS_DELTA base that is not an entry of its pack");
    base = kept_offset(source.index->entry(at->position).id);
  }
  entry.moved = _writer.begin_copy(header.kind, header.size, base, header.base_id);
}

void RollWriter::feed(std::span<const uint8_t> bytes) {
  while (!bytes.empty()) {
    while (_source < _sources.size() && _entry == _sources[_source].entries.size()) {
      ++_source;
      _entry = 0;
    }
    if (_source == _sources.size()) throw std::invalid_argument("repack: bytes past the packs rolled up");
    auto& entry = _sources[_source].entries[_entry];
    if (entry.kept && !_begun) {
      // The header first, up to its longest, which never runs past the entry.
      const auto want = static_cast<size_t>(std::min<uint64_t>(entry.length, git::max_entry_header));
      const auto take = std::min(want - _held.size(), bytes.size());
      _held.insert(_held.end(), bytes.begin(), bytes.begin() + static_cast<ptrdiff_t>(take));
      _done += take;
      bytes = bytes.subspan(take);
      const auto header = git::parse_entry_header(_format, entry.offset, _held);
      if (!header) {
        if (_held.size() == want) throw git::MalformedPack("repack: an entry's header runs past its entry");
        continue;
      }
      begin(entry, *header);
      _begun = true;
      _writer.copy_more(std::span<const uint8_t>(_held).subspan(header->length));
      _held.clear();
    } else {
      const auto take = static_cast<size_t>(std::min<uint64_t>(entry.length - _done, bytes.size()));
      if (entry.kept) _writer.copy_more(bytes.first(take));
      _done += take;
      bytes = bytes.subspan(take);
    }
    if (_done == entry.length) next_entry();
  }
}

git::ObjectId RollWriter::finish() {
  while (_source < _sources.size() && _entry == _sources[_source].entries.size()) {
    ++_source;
    _entry = 0;
  }
  if (_source != _sources.size()) throw std::invalid_argument("repack: the packs' bytes ended early");
  auto checksum = _writer.finish();
  _finished = true;
  return checksum;
}

std::vector<git::IndexEntry> RollWriter::entries() const {
  if (!_finished) throw std::logic_error("repack: entries before finish()");
  std::vector<git::IndexEntry> out;
  out.reserve(_count);
  for (const auto& source : _sources) {
    for (const auto& entry : source.entries) {
      if (!entry.kept) continue;
      auto indexed = source.index->entry(entry.position);
      indexed.pack = 0;
      indexed.offset = *entry.moved;
      out.push_back(indexed);
    }
  }
  return out;
}

}  // namespace ilmarinen::repo
