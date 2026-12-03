//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A reachability index bound to the multi-pack index it was built with
// (design, section 4.5): what the walk asks of it. Binding checks what the
// index's parser could not, the types at its positions: every commit is a
// commit, every commit's tree a tree, every bitmap at a commit or a tag;
// and the index names this multi-pack index, has its format and as many
// objects. It answers an object's position (one binary search in the
// multi-pack index, then the inverse of the order), the object at a
// position, a position's commit, and a position's bitmap, decoded on
// asking, since an index's bitmaps were checked but never built.
//
// Whether every pack the multi-pack index names is still present is the
// caller's question, asked before binding (design: the index is used only
// while every pack it covers is present).
//
// It reads nothing. Immutable once built, so thread-safe. It holds the
// multi-pack index by pointer, which outlives it, or, made from a shared
// one, holds it too, so a view kept in a cache keeps its index.

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/bitmap.h"
#include "ilmarinen/repo/reach_index.h"

namespace ilmarinen::repo {

class ReachView {
 public:
  // `midx` is named `midx_name`. Throws MalformedReach for an index its
  // parser would refuse or one that does not fit it (see above),
  // std::invalid_argument for a null index or one
  // that is not a multi-pack index.
  ReachView(ReachIndex index, const git::PackIndex* midx, const git::PackName& midx_name);
  // As above, holding `midx`.
  ReachView(ReachIndex index, std::shared_ptr<const git::PackIndex> midx, const git::PackName& midx_name);

  // The name of the multi-pack index it is bound to.
  const git::PackName& midx() const noexcept { return _index.midx; }

  uint32_t objects() const noexcept { return static_cast<uint32_t>(_index.order.size()); }
  // The object's position, or nothing for one the index does not hold.
  std::optional<uint32_t> position(const git::ObjectId& id) const;
  // The multi-pack index's entry at `position`. Throws std::out_of_range.
  git::IndexEntry object(uint32_t position) const;
  // The number of the commit at `position`, or nothing when it is not one.
  std::optional<uint32_t> commit_at(uint32_t position) const;
  const std::vector<ReachCommit>& commits() const noexcept { return _index.commits; }
  // The set `position` reaches, when it has a bitmap.
  std::optional<Bitmap> bitmap(uint32_t position) const;

 private:
  ReachIndex _index;
  std::shared_ptr<const git::PackIndex> _held;
  const git::PackIndex* _midx;
  // For each multi-pack index entry, its position.
  std::vector<uint32_t> _positions;
};

}  // namespace ilmarinen::repo
