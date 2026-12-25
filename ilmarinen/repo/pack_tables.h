//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A received pack's records, one an object, in tables on the spool
// (repo/spool_table.h), so what a push holds in memory does not grow with its
// pack: the entries as the scanner finds them, with their deltas in order of
// the base they name, the objects they resolve to, in order of id, and what
// those name, in order of id too.
//
// Each is filled, sealed, then read, on one thread at a time or, once sealed,
// by a reader for each thread. Every operation may wait on the disk and runs on
// the blocking executor.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/repo/spool_table.h"

namespace ilmarinen::repo {

// Where one request's tables go: each is `base` with its name after it.
// `files` and `room` outlive every table made.
struct TableSpace {
  Spool& files;
  SpoolRoom& room;
  std::filesystem::path base;
  SpoolTableOptions options = {};

  std::unique_ptr<SpoolTable> table(std::string_view name, size_t width, SpoolTable::Order order) const;
};

// The pack's entries, in the pack's order.
class PackEntries {
 public:
  PackEntries(git::ObjectFormat format, const TableSpace& space);

  // The next entry. Throws git::MalformedPack for a delta without its base, or
  // a whole object without its id.
  void append(const git::PackEntry& entry);
  void seal();

  git::ObjectFormat format() const noexcept { return _format; }
  uint64_t size() const { return _entries->size(); }
  // The deltas that name their base by id.
  uint64_t ref_deltas() const { return _by_id->size(); }
  // The bytes of memory the tables hold for their records.
  size_t held() const;

  // The ids a thin pack may need from the repository, sorted: each ref-delta's
  // base that no whole object of the pack is.
  std::vector<git::ObjectId> outside_candidates() const;

  class Reader {
   public:
    // `entries`, sealed, outlives it.
    explicit Reader(const PackEntries& entries);
    // Entry `number`, for a caller going through them in order.
    git::PackEntry next(uint64_t number);
    // Entry `number`, for one that is not.
    git::PackEntry at(uint64_t number);

    // Deltas on one base: positions [first, last) in the order of bases.
    struct Range {
      uint64_t first = 0;
      uint64_t last = 0;
      bool empty() const noexcept { return first == last; }
    };
    Range on_offset(uint64_t base);
    Range on_id(const git::ObjectId& base);
    // The deltas on the base of the ref-delta at `position`, from there.
    Range from_id(uint64_t position);
    // The entry number of the delta at a position of either order.
    uint64_t number_on_offset(uint64_t position);
    uint64_t number_on_id(uint64_t position);
    // The base named at a position of the ref-deltas' order.
    git::ObjectId base_at(uint64_t position);

   private:
    const PackEntries& _entries;
    SpoolTable::Reader _in_order;
    SpoolTable::Reader _anywhere;
    SpoolTable::Reader _by_offset;
    SpoolTable::Reader _by_id;
  };

 private:
  const git::ObjectFormat _format;
  std::unique_ptr<SpoolTable> _entries;
  std::unique_ptr<SpoolTable> _whole;      // the whole objects' ids
  std::unique_ptr<SpoolTable> _by_offset;  // ofs-deltas: base offset, number
  std::unique_ptr<SpoolTable> _by_id;      // ref-deltas: base id, number
};

// The pack's objects, in order of id.
class PackObjects {
 public:
  PackObjects(git::ObjectFormat format, const TableSpace& space);

  void append(const git::ResolvedObject& object);
  // Throws git::MalformedPack when an object is there twice.
  void seal();

  uint64_t size() const { return _objects->size(); }
  size_t held() const { return _objects->held(); }

  class Reader {
   public:
    // `objects`, sealed, outlives it.
    explicit Reader(const PackObjects& objects);
    // Object `index`, for a caller going through them in order of id.
    git::ResolvedObject at(uint64_t index);
    std::optional<git::ResolvedObject> find(const git::ObjectId& id);

   private:
    const PackObjects& _objects;
    SpoolTable::Reader _in_order;
    SpoolTable::Reader _anywhere;
  };

 private:
  const git::ObjectFormat _format;
  std::unique_ptr<SpoolTable> _objects;
};

// What the pack's commits, trees and tags name, in order of id: each id, the
// type its referrer says it is, and a referrer that says so. Successive trees
// share most of their entries, so a pack names far more than it holds; a
// filter of fixed size keeps out most of what has just been added, and what
// passes it twice is only there twice.
class PackLinks {
 public:
  PackLinks(git::ObjectFormat format, const TableSpace& space);

  void add(const git::ObjectId& id, git::ObjectType type, const git::ObjectId& referrer);
  void seal() { _links->seal(); }

  uint64_t size() const { return _links->size(); }
  size_t held() const { return _links->held() + _seen.capacity(); }

  struct Link {
    git::ObjectId id;
    git::ObjectType type;
    git::ObjectId referrer;
  };
  class Reader {
   public:
    // `links`, sealed, outlives it.
    explicit Reader(const PackLinks& links) : _links(links), _in_order(*links._links) {}
    // Link `index`, for a caller going through them in order.
    Link at(uint64_t index);

   private:
    const PackLinks& _links;
    SpoolTable::Reader _in_order;
  };

 private:
  // Whether the id and type were among the last few of their set; they are now.
  bool seen(std::span<const uint8_t> key);

  const git::ObjectFormat _format;
  std::unique_ptr<SpoolTable> _links;
  std::vector<uint8_t> _seen;  // sets of ids and types, the latest first
};

// Ids in order, some of them perhaps more than once.
class PackIds {
 public:
  PackIds(git::ObjectFormat format, const TableSpace& space, std::string_view name);

  // An id the same as the one before it is left out.
  void add(const git::ObjectId& id);
  void seal() { _ids->seal(); }

  uint64_t size() const { return _ids->size(); }
  size_t held() const { return _ids->held(); }

  class Reader {
   public:
    // `ids`, sealed, outlives it.
    explicit Reader(const PackIds& ids);
    git::ObjectId at(uint64_t index);
    bool contains(const git::ObjectId& id);

   private:
    const PackIds& _ids;
    SpoolTable::Reader _in_order;
    SpoolTable::Reader _anywhere;
  };

 private:
  const git::ObjectFormat _format;
  std::unique_ptr<SpoolTable> _ids;
  std::optional<git::ObjectId> _last;
};

}  // namespace ilmarinen::repo
