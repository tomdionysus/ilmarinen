//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/received_pack.h"

#include <algorithm>
#include <limits>
#include <string>
#include <utility>

#include "ilmarinen/git/commit.h"
#include "ilmarinen/git/gitmodules.h"
#include "ilmarinen/git/tree.h"
#include "ilmarinen/repo/pack_resolver.h"

namespace ilmarinen::repo {

namespace {

constexpr size_t pack_header_size = 12;

std::string object_name(const git::ObjectId& id) { return "object " + id.hex(); }

// The first finding of error severity, as git's fsck refuses it.
void refuse_errors(const git::ObjectId& id, const std::vector<git::Finding>& findings) {
  for (const auto& finding : findings) {
    if (finding.severity == git::Severity::error) throw UnpackError(object_name(id) + ": " + finding.id);
  }
}

// What reads or resolves the pack, its refusals told as the push's.
template <typename Step>
auto as_unpack_error(Step&& step) {
  try {
    return step();
  } catch (const git::MalformedPack& error) {
    throw UnpackError(error.what());
  } catch (const git::MalformedObject& error) {
    throw UnpackError(error.what());
  }
}

}  // namespace

ReceivedPack::ReceivedPack(git::ObjectFormat format, const TableSpace& space, ReceiveLimits limits)
    : _format(format),
      _space(space),
      _limits(limits),
      _scanner(format, limits.pack),
      _entries(std::make_unique<PackEntries>(format, space)),
      _objects(format, space) {}

void ReceivedPack::expect(Stage stage, const char* what) const {
  if (_stage != stage) throw std::logic_error(std::string("received pack: ") + what + " out of order");
}

void ReceivedPack::feed(std::span<const uint8_t> bytes) {
  expect(Stage::scanning, "feed");
  as_unpack_error([&] {
    std::vector<git::PackEntry> entries;
    _scanner.feed(bytes, entries);
    for (const auto& entry : entries) _entries->append(entry);
  });
  _length += bytes.size();
}

void ReceivedPack::finish() {
  expect(Stage::scanning, "finish");
  as_unpack_error([&] { _scanner.finish(); });
  _entries->seal();
  _stage = Stage::scanned;
}

std::vector<git::ObjectId> ReceivedPack::outside_candidates() const {
  expect(Stage::scanned, "outside_candidates");
  return _entries->outside_candidates();
}

size_t ReceivedPack::held() const {
  return (_entries ? _entries->held() : 0) + _objects.held() + (_links ? _links->held() : 0) + (_names ? _names->held() : 0);
}

void ReceivedPack::base(const git::ObjectId& id, git::OutsideObject object) {
  expect(Stage::scanned, "base");
  if (git::object_id(_format, object.type, object.content) != id)
    throw DamagedObject("received pack: " + id.hex() + ", a base the repository holds, does not hash to its id");
  if (_bases.contains(id)) return;
  if (object.content.size() > _limits.max_outside_bytes - _base_bytes) throw UnpackError("a thin pack's bases past max_outside_bytes");
  _base_bytes += object.content.size();
  _bases.emplace(id, std::move(object));
}

void ReceivedPack::check(const SpoolReader& spool, const Presence& present) {
  expect(Stage::scanned, "check");
  const auto reader = spool_reader(_format, spool, _limits.pack.max_object_size);
  const git::BaseLookup lookup = [this](const git::ObjectId& id) -> std::optional<git::OutsideObject> {
    const auto found = _bases.find(id);
    if (found == _bases.end()) return std::nullopt;
    return found->second;
  };

  _links = std::make_unique<PackLinks>(_format, _space);
  _names = std::make_unique<PackIds>(_format, _space, "gitmodules");
  auto& links = *_links;
  const git::ObjectVisitor fsck{[](git::ObjectType type, const git::ObjectId&) { return type != git::ObjectType::blob; },
                                [&](const git::ResolvedObject& object, std::span<const uint8_t> content) {
                                  switch (object.type) {
                                    case git::ObjectType::commit: {
                                      refuse_errors(object.id, git::check_commit(_format, content));
                                      const auto commit = git::parse_commit(_format, content);
                                      links.add(commit.tree, git::ObjectType::tree, object.id);
                                      for (const auto& parent : commit.parents) links.add(parent, git::ObjectType::commit, object.id);
                                      break;
                                    }
                                    case git::ObjectType::tree: {
                                      const auto entries = git::parse_tree(_format, content);
                                      refuse_errors(object.id, git::check_tree(entries));
                                      for (const auto& entry : entries) {
                                        if (entry.mode == git::mode_gitlink) continue;
                                        links.add(entry.id, entry.is_tree() ? git::ObjectType::tree : git::ObjectType::blob, object.id);
                                      }
                                      for (const auto& blob : git::gitmodules_blobs(entries)) _names->add(blob);
                                      break;
                                    }
                                    case git::ObjectType::tag: {
                                      refuse_errors(object.id, git::check_tag(_format, content));
                                      const auto tag = git::parse_tag(_format, content);
                                      links.add(tag.object, tag.type, object.id);
                                      break;
                                    }
                                    case git::ObjectType::blob:
                                      break;
                                  }
                                }};

  as_unpack_error([&] { _outside_bases = resolve_pack(*_entries, _objects, reader, lookup, _limits.pack, fsck); });
  links.seal();
  check_links(present);
  _links.reset();
  _names->seal();
  _names = names_inside();
  if (_names->size() > 0) {
    PackIds::Reader names(*_names);
    const git::ObjectVisitor check_gitmodules{
        [&](git::ObjectType type, const git::ObjectId& id) { return type == git::ObjectType::blob && names.contains(id); },
        [&](const git::ResolvedObject& object, std::span<const uint8_t> content) {
          refuse_errors(object.id, git::check_gitmodules(content, _limits.max_gitmodules_size));
        }};
    as_unpack_error([&] { visit_pack(*_entries, reader, lookup, _limits.pack, check_gitmodules); });
  }
  _names.reset();
  _entries.reset();
  _stage = Stage::checked;
}

// Both tables are in order of id, so the pack is gone through once; the
// repository is asked once for each id the pack does not hold.
void ReceivedPack::check_links(const Presence& present) const {
  PackLinks::Reader links(*_links);
  PackObjects::Reader objects(_objects);
  std::optional<git::ResolvedObject> object;
  uint64_t next = 0;
  std::optional<PackLinks::Link> before;
  for (uint64_t index = 0; index < _links->size(); ++index) {
    const auto link = links.at(index);
    if (before && before->id == link.id) {
      if (before->type != link.type) {
        throw UnpackError(object_name(link.referrer) + ": names " + link.id.hex() + " as a " + std::string(git::type_name(link.type)) +
                          ", which another names as a " + std::string(git::type_name(before->type)));
      }
      continue;
    }
    before = link;
    while (next < _objects.size() && (!object || object->id < link.id)) object = objects.at(next++);
    const auto held = object && object->id == link.id ? std::optional(object->type) : present(link.id);
    if (!held) throw UnpackError("missing necessary objects: " + link.id.hex());
    if (*held != link.type) {
      throw UnpackError(object_name(link.id) + " is a " + std::string(git::type_name(*held)) + ", named as a " + std::string(git::type_name(link.type)));
    }
  }
}

// The blobs a tree names .gitmodules: those of the pack are returned, and the
// others are the caller's to read.
std::unique_ptr<PackIds> ReceivedPack::names_inside() {
  auto inside = std::make_unique<PackIds>(_format, _space, "gitmodules-inside");
  PackIds::Reader names(*_names);
  PackObjects::Reader objects(_objects);
  std::optional<git::ObjectId> before;
  for (uint64_t index = 0; index < _names->size(); ++index) {
    const auto id = names.at(index);
    if (before == id) continue;
    before = id;
    if (objects.find(id))
      inside->add(id);
    else
      _outside_gitmodules.push_back(id);
  }
  inside->seal();
  return inside;
}

void ReceivedPack::gitmodules(const git::ObjectId& id, std::span<const uint8_t> content) {
  expect(Stage::checked, "gitmodules");
  if (!std::binary_search(_outside_gitmodules.begin(), _outside_gitmodules.end(), id)) {
    throw std::invalid_argument("received pack: a .gitmodules blob not asked for");
  }
  if (git::object_id(_format, git::ObjectType::blob, content) != id)
    throw DamagedObject("received pack: " + id.hex() + ", a .gitmodules blob the repository holds, does not hash to its id");
  refuse_errors(id, git::check_gitmodules(content, _limits.max_gitmodules_size));
  _gitmodules_checked.insert(id);
}

uint64_t ReceivedPack::write(const SpoolReader& spool, const git::PackSink& sink) {
  expect(Stage::checked, "write");
  if (_gitmodules_checked.size() != _outside_gitmodules.size()) throw std::logic_error("received pack: write before every .gitmodules blob was checked");
  const size_t hash = git::raw_size(_format);
  const uint64_t body_end = _length - hash;
  const auto copy = [&](uint64_t from, uint64_t to, git::Hasher* hasher) {
    while (from < to) {
      const auto piece = spool(from, static_cast<size_t>(std::min<uint64_t>(_limits.spool_read_bytes, to - from)));
      if (hasher) hasher->update(piece);
      sink(piece);
      from += piece.size();
    }
  };

  if (_outside_bases.empty()) {
    copy(0, _length, nullptr);
    _stored_length = _length;
  } else {
    // git's --fix-thin: the bases after the entries, as whole objects.
    const auto count = object_count();
    if (count > std::numeric_limits<uint32_t>::max()) throw UnpackError("a thin pack completed past 2^32 objects");
    std::vector<uint8_t> tail;
    git::PackWriter appended(_format, static_cast<uint32_t>(_outside_bases.size()),
                             [&](std::span<const uint8_t> bytes) { tail.insert(tail.end(), bytes.begin(), bytes.end()); });
    for (const auto& id : _outside_bases) {
      const auto& base = _bases.at(id);
      const uint64_t at = appended.add_object(base.type, base.content);
      _appended.push_back({body_end + at - pack_header_size, base.type, base.content.size(), id, 0});
    }
    appended.finish();
    const auto entries = std::span<const uint8_t>(tail).subspan(pack_header_size, tail.size() - pack_header_size - hash);

    auto header = spool(0, pack_header_size);
    for (int i = 0; i < 4; ++i) header[8 + i] = static_cast<uint8_t>(count >> (24 - 8 * i));
    git::Hasher hasher(_format);
    hasher.update(header);
    sink(header);
    copy(pack_header_size, body_end, &hasher);
    hasher.update(entries);
    sink(entries);
    const auto checksum = hasher.finish();
    sink(checksum.raw());
    _stored_length = body_end + entries.size() + hash;
  }
  _bases.clear();
  _stage = Stage::written;
  return _stored_length;
}

std::vector<uint8_t> ReceivedPack::index(const git::PackBytes& bytes) const {
  expect(Stage::written, "index");
  if (bytes.length != _stored_length) throw std::invalid_argument("received pack: an index for another length than the pack written");
  std::vector<git::IndexEntry> entries;
  entries.reserve(object_count());
  const auto add = [&entries](const git::ResolvedObject& object) { entries.push_back({object.id, object.type, object.size, 0, object.offset}); };
  PackObjects::Reader objects(_objects);
  for (uint64_t index = 0; index < _objects.size(); ++index) add(objects.at(index));
  for (const auto& base : _appended) add(base);
  return git::encode_pack_index(_format, bytes, std::move(entries));
}

git::EntryReader spool_reader(git::ObjectFormat format, SpoolReader spool, uint64_t max_object_size) {
  return [format, spool = std::move(spool), max_object_size](const git::PackEntry& entry) {
    if (entry.size > max_object_size) throw git::MalformedPack("pack entry: an inflated size past max_object_size");
    // A stream deflate wrote is at most a little longer than what it holds;
    // past that, it is padding a reader need not take.
    if (entry.length > git::max_entry_header + entry.size + entry.size / 64 + 1024) throw git::MalformedPack("pack entry: a stream far longer than its size");
    const auto bytes = spool(entry.offset, static_cast<size_t>(entry.length));
    auto at_start = entry;
    at_start.offset = 0;
    return git::memory_reader(bytes, format, max_object_size)(at_start);
  };
}

}  // namespace ilmarinen::repo
