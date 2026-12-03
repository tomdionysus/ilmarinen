//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/reach_view.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace ilmarinen::repo {

namespace {

git::ObjectType type_at(const git::PackIndex& midx, const ReachIndex& index, uint32_t position) { return midx.entry(index.order[position]).type; }

}  // namespace

ReachView::ReachView(ReachIndex index, const git::PackIndex* midx, const git::PackName& midx_name) : _index(std::move(index)), _midx(midx) {
  if (_midx == nullptr || !_midx->multi()) throw std::invalid_argument("reach view: not a multi-pack index");
  check_reach_index(_index);
  if (_index.midx != midx_name) throw MalformedReach("reach index: built with another multi-pack index");
  if (_index.format != _midx->format()) throw MalformedReach("reach index: of another object format");
  if (_index.order.size() != _midx->size()) throw MalformedReach("reach index: another count of objects than its multi-pack index");
  // Checked above: the order is a permutation of as many entries.
  _positions.resize(_index.order.size());
  for (uint32_t at = 0; at < _index.order.size(); ++at) _positions[_index.order[at]] = at;
  for (const auto& commit : _index.commits) {
    if (type_at(*_midx, _index, commit.position) != git::ObjectType::commit) throw MalformedReach("reach index: a commit that is not one");
    if (type_at(*_midx, _index, commit.tree) != git::ObjectType::tree) throw MalformedReach("reach index: a commit's tree that is not one");
  }
  for (const auto& bitmap : _index.bitmaps) {
    const auto type = type_at(*_midx, _index, bitmap.position);
    if (type != git::ObjectType::commit && type != git::ObjectType::tag) throw MalformedReach("reach index: a bitmap at neither a commit nor a tag");
  }
}

ReachView::ReachView(ReachIndex index, std::shared_ptr<const git::PackIndex> midx, const git::PackName& midx_name)
    : ReachView(std::move(index), midx.get(), midx_name) {
  _held = std::move(midx);
}

std::optional<uint32_t> ReachView::position(const git::ObjectId& id) const {
  const auto entry = _midx->locate(id);
  if (!entry) return std::nullopt;
  return _positions[*entry];
}

git::IndexEntry ReachView::object(uint32_t position) const {
  if (position >= _index.order.size()) throw std::out_of_range("reach view: no such position");
  return _midx->entry(_index.order[position]);
}

std::optional<uint32_t> ReachView::commit_at(uint32_t position) const {
  const auto& commits = _index.commits;
  const auto found = std::lower_bound(commits.begin(), commits.end(), position, [](const ReachCommit& commit, uint32_t at) { return commit.position < at; });
  if (found == commits.end() || found->position != position) return std::nullopt;
  return static_cast<uint32_t>(found - commits.begin());
}

std::optional<Bitmap> ReachView::bitmap(uint32_t position) const {
  const auto& bitmaps = _index.bitmaps;
  const auto found = std::lower_bound(bitmaps.begin(), bitmaps.end(), position, [](const ReachBitmap& bitmap, uint32_t at) { return bitmap.position < at; });
  if (found == bitmaps.end() || found->position != position) return std::nullopt;
  return decode_bitmap(found->coded, objects());
}

}  // namespace ilmarinen::repo
