//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/reach_select.h"

#include <stdexcept>
#include <string>
#include <utility>

#include "ilmarinen/git/tree.h"

namespace ilmarinen::repo {

namespace {

bool only_blob_none(const std::vector<protocol::Filter>& filter) {
  for (const auto& one : filter)
    if (one.kind != protocol::Filter::Kind::blob_none) return false;
  return true;
}

[[noreturn]] void too_many(size_t max) { throw WalkError("fetch: more than " + std::to_string(max) + " objects to send"); }

}  // namespace

bool ReachSelection::client_has(const git::ObjectId& id) const {
  const auto position = view->position(id);
  return position && had.test(*position);
}

ReachSelect::ReachSelect(std::shared_ptr<const ReachView> view, const std::vector<git::ObjectId>& wants, const std::vector<git::ObjectId>& haves,
                         const std::vector<protocol::Filter>& filter, const Deepen& deepen, WalkLimits limits)
    : _view(std::move(view)), _limits(limits) {
  if (!_view) throw std::invalid_argument("reach select: no index");
  if (deepen.deepens() || !deepen.shallows.empty() || !only_blob_none(filter)) return;
  const uint32_t objects = _view->objects();
  _wanted = Bitmap(objects);
  for (const auto& id : wants) {
    const auto position = _view->position(id);
    if (!position) return;
    const auto bitmap = _view->bitmap(*position);
    if (!bitmap) return;
    _wanted |= *bitmap;
    _want_positions.push_back(*position);
  }
  // A have newer than the index holds what the index cannot say: dropped, all
  // the client has below it would be sent again. The walk follows it down.
  for (const auto& id : haves)
    if (!_view->position(id)) return;
  _answers = true;
  _no_blobs = !filter.empty();
  _had = Bitmap(objects);
  _queued = Bitmap(objects);
  _walked.assign(_view->commits().size(), false);
  for (const auto& id : haves) add_have(*_view->position(id));
}

void ReachSelect::read_later(uint32_t position) {
  if (_had.test(position) || _queued.test(position)) return;
  _queued.set(position);
  _to_read.push_back(position);
}

// What a have the index holds gives the client: its bitmap, or, without
// one, the commits below it walked back over the commit-graph to the
// bitmapped ones, and their bitmaps; the trees of the commits passed are
// read later.
void ReachSelect::add_have(uint32_t position) {
  if (const auto bitmap = _view->bitmap(position)) {
    _had |= *bitmap;
    return;
  }
  const auto first = _view->commit_at(position);
  if (!first) {
    if (_view->object(position).type == git::ObjectType::tree) {
      read_later(position);
    } else {
      _had.set(position);
    }
    return;
  }
  const auto& commits = _view->commits();
  std::vector<uint32_t> todo{*first};
  while (!todo.empty()) {
    const uint32_t at = todo.back();
    todo.pop_back();
    if (_walked[at]) continue;
    _walked[at] = true;
    const auto& commit = commits[at];
    if (const auto bitmap = _view->bitmap(commit.position)) {
      _had |= *bitmap;
      continue;
    }
    _had.set(commit.position);
    read_later(commit.tree);
    for (const uint32_t parent : commit.parents)
      if (parent != reach_outside && !_walked[parent]) todo.push_back(parent);
  }
}

std::vector<git::ObjectId> ReachSelect::requests() {
  std::vector<git::ObjectId> out;
  for (const uint32_t position : _to_read) {
    // A bitmap joined after it was queued may already give it.
    if (_had.test(position)) continue;
    if (++_reads > _limits.max_objects) too_many(_limits.max_objects);
    out.push_back(_view->object(position).id);
    ++_asked;
  }
  _to_read.clear();
  return out;
}

void ReachSelect::supply(const git::ObjectId& id, std::optional<Looked> looked) {
  const auto position = _view->position(id);
  if (!position || !_queued.test(*position) || _had.test(*position) || _asked == 0)
    throw std::logic_error("reach select: a tree not asked for, or answered twice");
  --_asked;
  _had.set(*position);
  if (!looked || looked->type != git::ObjectType::tree) return;
  for (const auto& entry : git::parse_tree(id.format(), looked->content)) {
    if ((entry.mode & 0170000) == git::mode_gitlink) continue;
    const auto child = _view->position(entry.id);
    if (!child) continue;
    if (entry.is_tree()) {
      read_later(*child);
    } else {
      _had.set(*child);
    }
  }
}

ReachSelection ReachSelect::take() {
  if (!finished()) throw std::logic_error("reach select: taken before it is finished");
  Bitmap wanted = std::move(_wanted);
  wanted.subtract(_had);
  if (wanted.count() > _limits.max_objects) too_many(_limits.max_objects);
  Bitmap kept(_view->objects());
  for (const uint32_t position : _want_positions) kept.set(position);
  ReachSelection out;
  for (const uint32_t position : wanted.positions()) {
    const auto entry = _view->object(position);
    if (_no_blobs && entry.type == git::ObjectType::blob && !kept.test(position)) continue;
    out.listed.push_back({entry.id, entry.type});
  }
  out.view = _view;
  out.had = std::move(_had);
  _answers = false;
  return out;
}

}  // namespace ilmarinen::repo
