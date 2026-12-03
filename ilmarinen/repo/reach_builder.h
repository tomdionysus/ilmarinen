//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Builds a repository's reachability index (design, section 4.5) over one
// multi-pack index, from the repository's ref tips.
//
// The order: the multi-pack index's entries, their packs oldest first (the
// highest pack number, as a multi-pack index numbers its packs newest
// first), each by offset. The commit-graph: every commit a tip reaches,
// read once: its tree, its parents (a parent the multi-pack index lacks is
// outside, as a shallow history's is), its commit time, its generation.
// The selected: every tip that is a commit, every tip that is an annotated
// tag, and on each tip's first-parent line every commit whose first-parent
// depth (1 at a root) is a multiple of `every`, so that the choice depends
// only on the history below and is the same build after build.
//
// Bitmaps are built in generation order, so a commit's bitmapped ancestors
// are built before it, as git's are: a selected object's set is the union
// of the bitmaps of the nearest bitmapped commits below it, and the objects
// a walk from it reaches that are not in that union. A bitmap holds all an
// object reaches, so the walk never enters what the union holds. Commits
// come from the commit-graph and types from the multi-pack index, so the
// walk reads only trees.
//
// Sans-IO, as the fetch walk is: its caller asks `requests()` which objects
// to read, reads them, and answers each with `supply()`; the build is
// finished when it asks for nothing more. One thread at a time.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/reach_index.h"
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo {

// A repository the index cannot be built over: a tip, a commit's tree or a
// tree's entry the multi-pack index lacks or holds as another type, an
// object the store does not answer, a commit that does not parse, a cycle.
// The message names the id, never the content.
class ReachBuildError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct ReachBuildLimits {
  // Objects asked for at once.
  size_t batch = 256;
  // One first-parent commit in this many is selected.
  uint32_t every = 100;
};

class ReachBuilder {
 public:
  // `midx` (named `midx_name`) outlives the builder. Throws
  // std::invalid_argument for a null index, one that is not a multi-pack
  // index, a tip of another format, or limits of zero; ReachBuildError as
  // the class says.
  ReachBuilder(const git::PackIndex* midx, const git::PackName& midx_name, std::vector<git::ObjectId> tips, ReachBuildLimits limits = {});
  ~ReachBuilder();
  ReachBuilder(const ReachBuilder&) = delete;
  ReachBuilder& operator=(const ReachBuilder&) = delete;

  // The objects to read next, each a commit, tree or tag; empty once
  // finished, or while answers asked for are owed.
  std::vector<git::ObjectId> requests();
  // The answer for an object asked for: what the store holds, or nothing.
  // Throws ReachBuildError as the class says, and std::logic_error for an id
  // not asked for or answered twice.
  void supply(const git::ObjectId& id, std::optional<Looked> looked);

  bool finished() const noexcept;
  // The index, once finished. Throws std::logic_error before.
  const ReachIndex& index() const;

 private:
  struct State;
  std::unique_ptr<State> _state;
};

}  // namespace ilmarinen::repo
