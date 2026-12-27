//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The objects a fetch sends, from the repository's reachability index
// (design, section 4.5: "a fetch whose wants all have bitmaps sends the
// union of the wants' bitmaps less the union of the haves'"), in place of
// the walk (repo/walk.h) when the index can answer. What a push has left
// outside the index is read down to the first objects inside, whose bitmaps
// give the rest, as git's pack-bitmap.c does (TODO/2026-12-27-clone-walk.md):
// a fetch costs what is outside, never the history.
//
// The haves are settled first, then the wants, each the same way. An object
// inside with a bitmap gives its bitmap. A commit inside without one is
// walked back over the commit-graph to the bitmapped commits it reaches, and
// the trees of the commits passed are read. An object outside, or a commit
// inside that names a parent outside, is read for what it names. Commits and
// tags are read before any tree, so that a tree some bitmap gives, or that
// the client holds, is never read; no object is read twice for one side.
//
// A have that is missing is passed over, as the walk passes over it, and one
// that cannot be read or does not parse gives only itself, which errs on the
// side of sending. A want, or an object read below one, that is missing, not
// of the type its referrer says, or malformed throws WalkError naming it. A
// filter of blob:none (alone, or combined only with itself) leaves out every
// blob not wanted; a wanted object is sent whatever the filter, as the walk
// sends it.
//
// The index cannot answer, and the fetch walks, when the fetch is shallow (it
// deepens, or the client has shallow commits), or under any other filter.
//
// Sans-IO as the walk is: what it reads is asked for by `requests()` and
// answered by `supply()`; everything else the index answers. Bounded as the
// walk is: more than `limits.max_objects` objects to send, or read, throws
// WalkError. One thread at a time; waits on nothing.

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/protocol/v2.h"
#include "ilmarinen/repo/bitmap.h"
#include "ilmarinen/repo/reach_view.h"
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo {

struct ReachSelection {
  // Each object to send once: those outside the index as they were met, commits
  // first, then the others by position, the order the packs store them.
  std::vector<Listed> listed;
  // Whether the client holds an object, as the walk's client_has answers
  // it: a thin pack may send a delta on such a base.
  bool client_has(const git::ObjectId& id) const;

  std::shared_ptr<const ReachView> view;
  // The positions the client holds, and what it holds outside the index.
  Bitmap had;
  std::set<git::ObjectId> had_outside;
};

class ReachSelect {
 public:
  // Throws std::invalid_argument for a null view.
  ReachSelect(std::shared_ptr<const ReachView> view, const std::vector<git::ObjectId>& wants, const std::vector<git::ObjectId>& haves,
              const std::vector<protocol::Filter>& filter, const Deepen& deepen, WalkLimits limits = {});

  // Whether the index answers this fetch; when not, nothing is asked for.
  bool answers() const noexcept { return _answers; }
  // The objects to read now, each asked for once. It is finished when this
  // gives nothing and nothing asked for is unanswered.
  std::vector<git::ObjectId> requests();
  // `looked` is nothing for an object the store cannot give; a blob's content
  // is not used. Throws WalkError past the bound and for a want that cannot
  // be sent, and std::logic_error for an id not asked for.
  void supply(const git::ObjectId& id, std::optional<Looked> looked);
  bool finished() const noexcept { return _answers && _done; }
  // The selection, once. Throws WalkError past the bound, and
  // std::logic_error before it is finished.
  ReachSelection take();

 private:
  struct Read {
    git::ObjectId id;
    // What its referrer says it is; nothing for a want, a have or a tag's object.
    std::optional<git::ObjectType> expected;
    // Where it is in the index; nothing outside it.
    std::optional<uint32_t> position;
    // Read before the trees and blobs.
    bool first;
  };

  Bitmap& reached() noexcept { return _wanting ? _wanted : _had; }
  bool settled(uint32_t position) const { return _had.test(position) || (_wanting && _wanted.test(position)); }
  void visit(const git::ObjectId& id, std::optional<git::ObjectType> expected);
  void visit_inside(uint32_t position);
  void visit_named(const git::ObjectId& id, const Looked& looked);
  void read_later(uint32_t position, bool first);
  std::vector<git::ObjectId> ask(std::vector<Read>& queue);
  void start_wants();

  std::shared_ptr<const ReachView> _view;
  WalkLimits _limits;
  bool _answers = false;
  bool _done = false;
  bool _no_blobs = false;
  // Whether the wants are being settled; the haves are, before them.
  bool _wanting = false;
  std::vector<git::ObjectId> _wants;
  Bitmap _wanted{0};
  Bitmap _had{0};
  std::set<git::ObjectId> _had_outside;
  std::vector<Listed> _outside;
  // Met on this side: positions queued to read, and ids outside.
  Bitmap _queued{0};
  std::set<git::ObjectId> _met;
  std::vector<Read> _first;
  std::vector<Read> _later;
  std::map<git::ObjectId, Read> _asked;
  size_t _first_asked = 0;
  size_t _reads = 0;
};

}  // namespace ilmarinen::repo
