//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/reach_select.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>

#include "ilmarinen/git/commit.h"
#include "ilmarinen/git/object.h"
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
  return position ? had.test(*position) : had_outside.contains(id);
}

ReachSelect::ReachSelect(std::shared_ptr<const ReachView> view, const std::vector<git::ObjectId>& wants, const std::vector<git::ObjectId>& haves,
                         const std::vector<protocol::Filter>& filter, const Deepen& deepen, WalkLimits limits)
    : _view(std::move(view)), _limits(limits) {
  if (!_view) throw std::invalid_argument("reach select: no index");
  if (deepen.deepens() || !deepen.shallows.empty() || !only_blob_none(filter)) return;
  _answers = true;
  _no_blobs = !filter.empty();
  _wants = wants;
  _wanted = Bitmap(_view->objects());
  _had = Bitmap(_view->objects());
  _queued = Bitmap(_view->objects());
  for (const auto& id : haves) visit(id, std::nullopt);
}

void ReachSelect::start_wants() {
  _wanting = true;
  _queued = Bitmap(_view->objects());
  _met.clear();
  for (const auto& id : _wants) visit(id, std::nullopt);
}

void ReachSelect::read_later(uint32_t position, bool first) {
  if (settled(position) || _queued.test(position)) return;
  _queued.set(position);
  const auto entry = _view->object(position);
  (first ? _first : _later).push_back({entry.id, entry.type, position, first});
}

void ReachSelect::visit(const git::ObjectId& id, std::optional<git::ObjectType> expected) {
  if (const auto position = _view->position(id)) return visit_inside(*position);
  if (_had_outside.contains(id)) return;
  const bool blob = expected == git::ObjectType::blob;
  // The wants are met before anything below them, so a wanted blob is not left out here.
  if (blob && _wanting && _no_blobs) return;
  if (!_met.insert(id).second) return;
  if (blob && !_wanting) {
    _had_outside.insert(id);
    return;
  }
  const bool first = !blob && expected != git::ObjectType::tree;
  (first ? _first : _later).push_back({id, expected, std::nullopt, first});
}

void ReachSelect::visit_inside(uint32_t position) {
  if (settled(position)) return;
  if (const auto bitmap = _view->bitmap(position)) {
    reached() |= *bitmap;
    return;
  }
  const auto from = _view->commit_at(position);
  if (!from) {
    const auto type = _view->object(position).type;
    if (type == git::ObjectType::blob) {
      reached().set(position);
    } else {
      read_later(position, type != git::ObjectType::tree);
    }
    return;
  }
  const auto& commits = _view->commits();
  std::vector<uint32_t> todo{*from};
  while (!todo.empty()) {
    const auto& commit = commits[todo.back()];
    todo.pop_back();
    if (settled(commit.position)) continue;
    if (const auto bitmap = _view->bitmap(commit.position)) {
      reached() |= *bitmap;
      continue;
    }
    // The graph does not say which commit a parent outside is.
    if (std::ranges::find(commit.parents, reach_outside) != commit.parents.end()) {
      read_later(commit.position, true);
      continue;
    }
    reached().set(commit.position);
    read_later(commit.tree, false);
    todo.insert(todo.end(), commit.parents.begin(), commit.parents.end());
  }
}

std::vector<git::ObjectId> ReachSelect::ask(std::vector<Read>& queue) {
  std::vector<git::ObjectId> out;
  for (auto& read : std::exchange(queue, {})) {
    // A bitmap joined after it was queued may already give it.
    if (read.position && settled(*read.position)) continue;
    if (++_reads > _limits.max_objects) too_many(_limits.max_objects);
    out.push_back(read.id);
    if (read.first) ++_first_asked;
    _asked.emplace(read.id, read);
  }
  return out;
}

std::vector<git::ObjectId> ReachSelect::requests() {
  while (_answers && !_done) {
    if (auto out = ask(_first); !out.empty()) return out;
    if (_first_asked > 0) return {};
    if (auto out = ask(_later); !out.empty()) return out;
    if (!_asked.empty()) return {};
    if (_wanting) {
      _done = true;
    } else {
      start_wants();
    }
  }
  return {};
}

void ReachSelect::supply(const git::ObjectId& id, std::optional<Looked> looked) {
  const auto asked = _asked.find(id);
  if (asked == _asked.end()) throw std::logic_error("reach select: an object not asked for, or answered twice");
  const Read read = asked->second;
  _asked.erase(asked);
  if (read.first) --_first_asked;
  if (_wanting) {
    if (!looked) throw WalkError("fetch: no object " + id.hex() + ", which is wanted or a wanted object reaches");
    if (read.expected && *read.expected != looked->type)
      throw WalkError("fetch: " + id.hex() + " is a " + std::string(git::type_name(looked->type)) + " where a " + std::string(git::type_name(*read.expected)) +
                      " is named");
  }
  if (read.position) {
    reached().set(*read.position);
  } else if (_wanting) {
    _outside.push_back({id, looked->type});
  } else if (looked) {
    _had_outside.insert(id);
  }
  if (!looked) return;
  try {
    visit_named(id, *looked);
  } catch (const git::MalformedObject&) {
    if (_wanting) throw WalkError("fetch: " + std::string(git::type_name(looked->type)) + " " + id.hex() + " does not parse");
  }
}

// What a commit, a tag or a tree names. A gitlink is not followed.
void ReachSelect::visit_named(const git::ObjectId& id, const Looked& looked) {
  switch (looked.type) {
    case git::ObjectType::commit: {
      const auto commit = git::parse_commit(id.format(), looked.content);
      visit(commit.tree, git::ObjectType::tree);
      for (const auto& parent : commit.parents) visit(parent, git::ObjectType::commit);
      break;
    }
    case git::ObjectType::tag:
      visit(git::parse_tag(id.format(), looked.content).object, std::nullopt);
      break;
    case git::ObjectType::tree:
      for (const auto& entry : git::parse_tree(id.format(), looked.content))
        if ((entry.mode & 0170000) != git::mode_gitlink) visit(entry.id, entry.is_tree() ? git::ObjectType::tree : git::ObjectType::blob);
      break;
    case git::ObjectType::blob:
      break;
  }
}

ReachSelection ReachSelect::take() {
  if (!finished()) throw std::logic_error("reach select: taken before it is finished");
  Bitmap wanted = std::move(_wanted);
  wanted.subtract(_had);
  if (_outside.size() + wanted.count() > _limits.max_objects) too_many(_limits.max_objects);
  Bitmap kept(_view->objects());
  for (const auto& id : _wants)
    if (const auto position = _view->position(id)) kept.set(*position);
  ReachSelection out;
  out.listed = std::move(_outside);
  for (const uint32_t position : wanted.positions()) {
    const auto entry = _view->object(position);
    if (_no_blobs && entry.type == git::ObjectType::blob && !kept.test(position)) continue;
    out.listed.push_back({entry.id, entry.type});
  }
  out.view = _view;
  out.had = std::move(_had);
  out.had_outside = std::move(_had_outside);
  _answers = false;
  return out;
}

}  // namespace ilmarinen::repo
