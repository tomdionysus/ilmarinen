//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "ilmarinen/repo/readme.h"

#include <algorithm>
#include <stdexcept>
#include <string_view>

#include "ilmarinen/git/commit.h"
#include "ilmarinen/git/object.h"
#include "ilmarinen/repo/object_reader.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectType;

constexpr std::string_view directories[] = {".github", "", "docs"};

bool is_file(const git::TreeEntry& entry) { return (entry.mode & 0170000) == 0100000; }
bool is_link(const git::TreeEntry& entry) { return (entry.mode & 0170000) == git::mode_symlink; }

// A name's rank among a directory's READMEs, the best 0; none when it is not one.
std::optional<int> rank_of(std::string_view name) {
  std::string lower(name);
  for (char& c : lower) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  if (lower == "readme.md") return 0;
  if (lower == "readme.markdown") return 1;
  if (lower == "readme") return 3;
  if (!lower.starts_with("readme.")) return std::nullopt;
  return lower.find('.', 7) == std::string::npos ? 2 : 4;
}

}  // namespace

ReadmeSearch::ReadmeSearch(git::ObjectFormat format, const git::ObjectId& at) : _format(format), _id(at) {}

std::optional<std::pair<git::ObjectId, bool>> ReadmeSearch::wanted() const {
  if (_wants == Wants::nothing) return std::nullopt;
  return std::pair{_id, _wants == Wants::target};
}

bool ReadmeSearch::want(Wants what, const git::ObjectId& id) {
  _wants = what;
  _id = id;
  return true;
}

ReadmeSearch::Tree ReadmeSearch::tree_of(const Looked& looked) const {
  if (looked.type != ObjectType::tree) throw StoredPackError("object " + _id.hex() + " is named as a tree and is not one");
  return std::make_shared<const std::vector<git::TreeEntry>>(git::parse_tree(_format, looked.content));
}

void ReadmeSearch::supply(const std::optional<Looked>& looked) {
  if (_wants == Wants::nothing) throw std::logic_error("ReadmeSearch::supply: nothing is wanted");
  if (!looked) {
    if (!_first) throw StoredPackError("object " + _id.hex() + " is named and missing");
    _wants = Wants::nothing;
    return;
  }
  _first = false;
  try {
    switch (_wants) {
      case Wants::start:
        if (looked->type == ObjectType::commit) {
          want(Wants::root, git::parse_commit(_format, looked->content).tree);
          return;
        }
        if (looked->type == ObjectType::tag) {
          want(Wants::start, git::parse_tag(_format, looked->content).object);
          return;
        }
        if (looked->type == ObjectType::blob) {
          _wants = Wants::nothing;
          return;
        }
        [[fallthrough]];
      case Wants::root:
        _root = tree_of(*looked);
        break;
      case Wants::directory:
        list(tree_of(*looked));
        break;
      case Wants::step:
        _trail.push_back(tree_of(*looked));
        if (resolve()) return;
        break;
      case Wants::target_size:
        if (looked->type != ObjectType::blob) throw StoredPackError("object " + _id.hex() + " is named as a link and is no blob");
        if (looked->size == 0 || looked->size > target_max) break;
        _wants = Wants::target;
        return;
      case Wants::target: {
        const std::string_view target(reinterpret_cast<const char*>(looked->content.data()), looked->content.size());
        if (target.empty() || target.front() == '/') break;
        std::deque<std::string> parts;
        for (size_t from = 0; from <= target.size();) {
          const size_t to = std::min(target.find('/', from), target.size());
          parts.emplace_back(target.substr(from, to - from));
          from = to + 1;
        }
        _rest.insert(_rest.begin(), parts.begin(), parts.end());
        if (resolve()) return;
        break;
      }
      case Wants::readme:
        if (looked->type != ObjectType::blob) throw StoredPackError("object " + _id.hex() + " is named as a file and is no blob");
        _found = Readme{_path, _id, looked->size};
        _wants = Wants::nothing;
        return;
      case Wants::nothing:
        return;
    }
  } catch (const git::MalformedObject& error) {
    throw StoredPackError("object " + _id.hex() + " cannot be read: " + error.what());
  }
  advance();
}

bool ReadmeSearch::next_directory() {
  while (_directories < std::size(directories)) {
    const auto name = directories[_directories++];
    if (name.empty()) {
      _prefix.clear();
      list(_root);
      return true;
    }
    const auto it = std::find_if(_root->begin(), _root->end(), [&](const auto& entry) { return entry.name == name && entry.is_tree(); });
    if (it == _root->end()) continue;
    _prefix = std::string(name) + "/";
    return want(Wants::directory, it->id);
  }
  return false;
}

void ReadmeSearch::list(const Tree& tree) {
  _listed = tree;
  std::vector<std::pair<int, std::string>> ranked;
  for (const auto& entry : *tree) {
    const auto rank = rank_of(entry.name);
    if (rank && (is_file(entry) || is_link(entry))) ranked.emplace_back(*rank, entry.name);
  }
  std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  _candidates.clear();
  for (auto& [rank, name] : ranked) _candidates.push_back(std::move(name));
}

void ReadmeSearch::advance() {
  _wants = Wants::nothing;
  while (true) {
    if (_candidates.empty()) {
      if (!next_directory() || _wants == Wants::directory) return;
      continue;
    }
    const std::string name = std::move(_candidates.front());
    _candidates.pop_front();
    _path = _prefix + name;
    _trail = {_root};
    if (!_prefix.empty()) _trail.push_back(_listed);
    _rest = {name};
    if (resolve()) return;
  }
}

bool ReadmeSearch::resolve() {
  while (!_rest.empty()) {
    const std::string name = std::move(_rest.front());
    _rest.pop_front();
    if (name.empty() || name == ".") continue;
    if (name == "..") {
      if (_trail.size() == 1) return false;
      _trail.pop_back();
      continue;
    }
    const auto& tree = *_trail.back();
    const auto it = std::find_if(tree.begin(), tree.end(), [&](const auto& entry) { return entry.name == name; });
    if (it == tree.end()) return false;
    if (it->is_tree()) return want(Wants::step, it->id);
    if (is_link(*it)) return ++_links <= links_max && want(Wants::target_size, it->id);
    return is_file(*it) && _rest.empty() && want(Wants::readme, it->id);
  }
  return false;
}

}  // namespace ilmarinen::repo
