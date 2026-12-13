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

// The links of one object: each id it names, with the type it says it is.
class Links {
 public:
  void add(const git::ObjectId& id, git::ObjectType type, const git::ObjectId& referrer) {
    const auto [at, inserted] = _links.emplace(id, type);
    if (!inserted && at->second != type) {
      throw UnpackError(object_name(referrer) + ": names " + id.hex() + " as a " + std::string(git::type_name(type)) + ", which another names as a " +
                        std::string(git::type_name(at->second)));
    }
  }
  const std::map<git::ObjectId, git::ObjectType>& all() const noexcept { return _links; }

 private:
  std::map<git::ObjectId, git::ObjectType> _links;
};

}  // namespace

ReceivedPack::ReceivedPack(git::ObjectFormat format, ReceiveLimits limits) : _format(format), _limits(limits), _scanner(format, limits.pack) {}

void ReceivedPack::expect(Stage stage, const char* what) const {
  if (_stage != stage) throw std::logic_error(std::string("received pack: ") + what + " out of order");
}

void ReceivedPack::feed(std::span<const uint8_t> bytes) {
  expect(Stage::scanning, "feed");
  try {
    _scanner.feed(bytes, _entries);
  } catch (const git::MalformedPack& error) {
    throw UnpackError(error.what());
  } catch (const git::MalformedObject& error) {
    throw UnpackError(error.what());
  }
  _length += bytes.size();
}

void ReceivedPack::finish() {
  expect(Stage::scanning, "finish");
  try {
    _scanner.finish();
  } catch (const git::MalformedPack& error) {
    throw UnpackError(error.what());
  }
  _stage = Stage::scanned;
}

std::vector<git::ObjectId> ReceivedPack::outside_candidates() const {
  expect(Stage::scanned, "outside_candidates");
  std::set<git::ObjectId> whole;
  for (const auto& entry : _entries) {
    if (entry.id) whole.insert(*entry.id);
  }
  std::set<git::ObjectId> out;
  for (const auto& entry : _entries) {
    if (entry.kind == git::PackEntryKind::ref_delta && !whole.contains(*entry.base_id)) out.insert(*entry.base_id);
  }
  return {out.begin(), out.end()};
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

  Links links;
  std::set<git::ObjectId> gitmodules;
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
                                      for (const auto& blob : git::gitmodules_blobs(entries)) gitmodules.insert(blob);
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

  try {
    _resolved = git::resolve_deltas(_format, _entries, reader, lookup, _limits.pack, fsck);
  } catch (const git::MalformedPack& error) {
    throw UnpackError(error.what());
  } catch (const git::MalformedObject& error) {
    throw UnpackError(error.what());
  }
  for (const auto& object : _resolved.objects) _types.emplace(object.id, object.type);

  for (const auto& [id, type] : links.all()) {
    auto held = type_of_pack(id);
    if (!held) held = present(id);
    if (!held) throw UnpackError("missing necessary objects: " + id.hex());
    if (*held != type) throw UnpackError(object_name(id) + " is a " + std::string(git::type_name(*held)) + ", named as a " + std::string(git::type_name(type)));
  }

  std::set<git::ObjectId> inside;
  for (const auto& blob : gitmodules) {
    if (_types.contains(blob)) {
      inside.insert(blob);
    } else {
      _outside_gitmodules.push_back(blob);
    }
  }
  if (!inside.empty()) {
    const git::ObjectVisitor check_gitmodules{
        [&](git::ObjectType type, const git::ObjectId& id) { return type == git::ObjectType::blob && inside.contains(id); },
        [&](const git::ResolvedObject& object, std::span<const uint8_t> content) {
          refuse_errors(object.id, git::check_gitmodules(content, _limits.max_gitmodules_size));
        }};
    try {
      git::resolve_deltas(_format, _entries, reader, lookup, _limits.pack, check_gitmodules);
    } catch (const git::MalformedPack& error) {
      throw UnpackError(error.what());
    } catch (const git::MalformedObject& error) {
      throw UnpackError(error.what());
    }
  }
  _stage = Stage::checked;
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

std::optional<git::ObjectType> ReceivedPack::type_of_pack(const git::ObjectId& id) const {
  const auto found = _types.find(id);
  if (found == _types.end()) return std::nullopt;
  return found->second;
}

std::optional<git::ObjectType> ReceivedPack::type_of(const git::ObjectId& id) const {
  if (_stage != Stage::checked && _stage != Stage::written) throw std::logic_error("received pack: type_of before check");
  return type_of_pack(id);
}

size_t ReceivedPack::object_count() const noexcept { return _resolved.objects.size() + _resolved.outside_bases.size(); }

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

  if (_resolved.outside_bases.empty()) {
    copy(0, _length, nullptr);
    _stored_length = _length;
  } else {
    // git's --fix-thin: the bases after the entries, as whole objects.
    const auto count = _resolved.objects.size() + _resolved.outside_bases.size();
    if (count > std::numeric_limits<uint32_t>::max()) throw UnpackError("a thin pack completed past 2^32 objects");
    std::vector<uint8_t> tail;
    git::PackWriter appended(_format, static_cast<uint32_t>(_resolved.outside_bases.size()),
                             [&](std::span<const uint8_t> bytes) { tail.insert(tail.end(), bytes.begin(), bytes.end()); });
    for (const auto& id : _resolved.outside_bases) {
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
  git::ResolvedPack stored;
  stored.objects = _resolved.objects;
  stored.objects.insert(stored.objects.end(), _appended.begin(), _appended.end());
  return git::index_of(_format, stored, bytes);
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
