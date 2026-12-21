//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

// Which file of a commit is its README, as GitHub chooses it for a
// repository's page: the first in .github, then the root, then docs. In one
// directory the names are taken in any case and in this order: readme.md,
// readme.markdown, readme with any other one extension, readme alone, then
// the rest (README.fr.md); names of one rank go in the tree's order.
//
// A symbolic link is followed as git follows one inside a tree (tree-walk.c,
// get_tree_entry_follow_symlinks): from the directory it lies in, never out of
// the tree, at most `links_max` in all, git's own bound. One that leads
// nowhere, out of the tree, or to what is no file is passed over for the next
// name. A target longer than `target_max`, which no file system's path holds,
// leads nowhere.
//
// It reads nothing itself: wanted() names the next object and supply() gives
// it. A README's own content is not asked for, only its size.
// One thread at a time; waits on nothing.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/tree.h"
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo {

struct Readme {
  // As it is named in the tree, a link by its own name.
  std::string path;
  // The blob holding its content.
  git::ObjectId id;
  uint64_t size = 0;
};

class ReadmeSearch {
 public:
  static constexpr size_t links_max = 40;
  static constexpr uint64_t target_max = 4096;

  // `at`: a commit, a tree, or a tag of either.
  ReadmeSearch(git::ObjectFormat format, const git::ObjectId& at);

  // The object to supply next and whether a blob's content is wanted; none
  // once the search has ended.
  std::optional<std::pair<git::ObjectId, bool>> wanted() const;
  // What the store holds of it. Throws std::logic_error when none is wanted,
  // and StoredPackError for one the repository names and lacks, or that is
  // not what it is named as. `at` itself may be missing: there is no README.
  void supply(const std::optional<Looked>& looked);
  // The README, once the search has ended; none when there is none.
  const std::optional<Readme>& found() const noexcept { return _found; }

 private:
  using Tree = std::shared_ptr<const std::vector<git::TreeEntry>>;
  enum class Wants { nothing, start, root, directory, step, target_size, target, readme };

  bool want(Wants what, const git::ObjectId& id);
  Tree tree_of(const Looked& looked) const;
  // Lists the next directory's candidates or wants its tree; false when none is left.
  bool next_directory();
  void list(const Tree& tree);
  // Resolves candidates until an object is wanted or the search ends.
  void advance();
  // Whether an object is wanted for the path being resolved; false when it leads to no file.
  bool resolve();

  git::ObjectFormat _format;
  Wants _wants = Wants::start;
  git::ObjectId _id;
  // Nothing past `at` was read yet.
  bool _first = true;
  size_t _directories = 0;
  std::string _prefix;
  Tree _root;
  Tree _listed;
  // Names in `_listed` still to be tried, the best first.
  std::deque<std::string> _candidates;
  std::string _path;
  // The trees from the root to where the resolving is, and what is left of the path.
  std::vector<Tree> _trail;
  std::deque<std::string> _rest;
  size_t _links = 0;
  std::optional<Readme> _found;
};

}  // namespace ilmarinen::repo
