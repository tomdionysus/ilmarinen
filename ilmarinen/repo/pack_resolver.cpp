//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/pack_resolver.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <utility>

#include "ilmarinen/git/delta.h"

namespace ilmarinen::repo {
namespace {

class Resolver {
 public:
  using Each = std::function<void(const git::ResolvedObject& object)>;

  Resolver(const PackEntries& entries, const git::EntryReader& reader, const git::BaseLookup& lookup, const git::PackLimits& limits,
           const git::ObjectVisitor& visitor, Each each)
      : _entries(entries),
        _table(entries),
        _reader(reader),
        _lookup(lookup),
        _limits(limits),
        _visitor(visitor),
        _each(std::move(each)),
        _taken(entries.ref_deltas()) {}

  // The outside bases used, in order of id.
  std::vector<git::ObjectId> run() {
    for (uint64_t number = 0; number < _entries.size(); ++number) {
      const auto entry = _table.next(number);
      if (entry.is_delta()) continue;
      const git::ResolvedObject whole{entry.offset, static_cast<git::ObjectType>(entry.kind), entry.size, *entry.id, 0};
      resolved(whole);
      const auto on_offset = _table.on_offset(entry.offset);
      const auto on_id = take(_table.on_id(whole.id));
      const bool wanted = wants(whole);
      if (!wanted && on_offset.empty() && on_id.empty()) continue;
      const auto content = _reader(entry);
      if (wanted) _visitor.visit(whole, content);
      descend(content, whole.type, on_offset, on_id, 0);
    }

    // What is left names a base the pack does not have whole. One the
    // repository has not may still be a delta here, on another outside base.
    std::vector<git::ObjectId> outside;
    for (uint64_t position = 0; position < _entries.ref_deltas();) {
      const auto group = _table.from_id(position);
      position = group.last;
      if (_taken[group.first]) continue;
      const auto id = _table.base_at(group.first);
      const auto base = _lookup ? _lookup(id) : std::nullopt;
      if (!base) continue;
      if (base->content.size() > _limits.max_object_size) throw git::MalformedPack("pack entry: an outside base past max_object_size");
      outside.push_back(id);
      descend(base->content, base->type, {}, take(group), 0);
    }
    if (_resolved != _entries.size()) throw git::MalformedPack("pack entry: a delta whose base neither the pack nor the repository holds");
    return outside;
  }

 private:
  using Range = PackEntries::Reader::Range;

  bool wants(const git::ResolvedObject& object) const { return _visitor.visit && (!_visitor.wants || _visitor.wants(object.type, object.id)); }

  void resolved(const git::ResolvedObject& object) {
    ++_resolved;
    _each(object);
  }

  // The deltas on one id, the first time they are asked for; after that none,
  // for an id twice in the pack, or in it and in the repository too.
  Range take(Range group) {
    if (group.empty()) return group;
    if (_taken[group.first]) return {};
    _taken[group.first] = true;
    return group;
  }

  // Every delta on `base`, then theirs: one chain of contents held at a time.
  void descend(std::span<const uint8_t> base, git::ObjectType type, Range on_offset, Range on_id, uint32_t depth) {
    for (auto position = on_offset.first; position < on_offset.last; ++position) apply(base, type, _table.number_on_offset(position), depth + 1);
    for (auto position = on_id.first; position < on_id.last; ++position) apply(base, type, _table.number_on_id(position), depth + 1);
  }

  void apply(std::span<const uint8_t> base, git::ObjectType type, uint64_t number, uint32_t depth) {
    if (depth > _limits.max_delta_depth) throw git::MalformedPack("pack entry: a delta chain past max_delta_depth");
    const auto entry = _table.at(number);
    std::vector<uint8_t> content;
    try {
      content = git::apply_delta(base, _reader(entry), _limits.max_object_size);
    } catch (const git::MalformedDelta& error) {
      throw git::MalformedPack(std::string("pack entry: ") + error.what());
    }
    const git::ResolvedObject object{entry.offset, type, content.size(), git::object_id(_entries.format(), type, content), depth};
    resolved(object);
    if (wants(object)) _visitor.visit(object, content);
    const auto on_offset = _table.on_offset(entry.offset);
    const auto on_id = take(_table.on_id(object.id));
    descend(content, type, on_offset, on_id, depth);
  }

  const PackEntries& _entries;
  PackEntries::Reader _table;
  const git::EntryReader& _reader;
  const git::BaseLookup& _lookup;
  const git::PackLimits& _limits;
  const git::ObjectVisitor& _visitor;
  const Each _each;
  // By a base's first position among the ref-deltas: its deltas are resolved,
  // or being.
  std::vector<bool> _taken;
  uint64_t _resolved = 0;
};

}  // namespace

std::vector<git::ObjectId> resolve_pack(const PackEntries& entries, PackObjects& objects, const git::EntryReader& reader, const git::BaseLookup& lookup,
                                        const git::PackLimits& limits, const git::ObjectVisitor& visitor) {
  auto outside = Resolver(entries, reader, lookup, limits, visitor, [&](const git::ResolvedObject& object) { objects.append(object); }).run();
  objects.seal();
  if (!outside.empty()) {
    PackObjects::Reader held(objects);
    std::erase_if(outside, [&](const git::ObjectId& id) { return held.find(id).has_value(); });
  }
  return outside;
}

void visit_pack(const PackEntries& entries, const git::EntryReader& reader, const git::BaseLookup& lookup, const git::PackLimits& limits,
                const git::ObjectVisitor& visitor) {
  Resolver(entries, reader, lookup, limits, visitor, [](const git::ResolvedObject&) {}).run();
}

}  // namespace ilmarinen::repo
