//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Where a repository's git object is (design, section 4.1): "one binary
// search in the multi-pack index, then a search of the indexes of the packs
// added since it was written, newest first". A repository's record names its
// packs, newest first, and its multi-pack indexes: one, or two after two
// repacks made apart, either serving. A multi-pack index may name a pack a
// later repack withdrew, whose bytes are no longer kept, so its entries count
// only for the packs the record still names; an object a withdrawn pack held
// is in the pack that replaced it, which the other index or the pack's own
// index finds. The packs no multi-pack index names are the ones whose own
// indexes a lookup reads: `uncovered` says which, so only those are loaded.
//
// It reads nothing: the caller loads the indexes (through a bounded cache,
// discipline 5) and builds a Locator over them. Immutable once built, so
// thread-safe; it holds the indexes by pointer, which outlive it.

#include <optional>
#include <span>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack_index.h"

namespace ilmarinen::repo {

struct Location {
  git::PackName pack;
  uint64_t offset;
  git::ObjectType type;
  // The object's size, not its delta's.
  uint64_t size;
  friend bool operator==(const Location&, const Location&) = default;
};

// The packs of `packs` (newest first) that no index of `multis` names, in
// the same order: the packs whose own indexes a lookup searches. Throws
// std::invalid_argument for a null index or one that is not a multi-pack index.
std::vector<git::PackName> uncovered(std::span<const git::PackName> packs, std::span<const git::PackIndex* const> multis);

class Locator {
 public:
  // `packs`: the record's packs, newest first. `multis`: its multi-pack
  // indexes. `indexes`: each uncovered pack's own index, by name. Throws
  // std::invalid_argument for an index of another format than `format`, a
  // multi-pack index that is not one, an uncovered pack without its index,
  // a pack's index that is a multi-pack index, or a pack named twice.
  Locator(git::ObjectFormat format, std::vector<git::PackName> packs, std::vector<const git::PackIndex*> multis, std::vector<git::IndexedPack> indexes);

  // Where the object is, or nothing when no pack the record names holds it.
  std::optional<Location> find(const git::ObjectId& id) const;

 private:
  struct Multi {
    const git::PackIndex* index;
    // Whether each of its pack numbers names a pack the record still names.
    std::vector<bool> present;
  };
  std::vector<Multi> _multis;
  std::vector<git::IndexedPack> _uncovered;
};

}  // namespace ilmarinen::repo
