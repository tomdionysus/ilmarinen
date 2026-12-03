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
// the walk (repo/walk.h) when the index can answer.
//
// A have the index holds with a bitmap gives its bitmap. A have commit
// without one is walked back over the commit-graph to the bitmapped commits
// it reaches: their bitmaps, and the commits passed, are the client's. The
// trees of the commits passed are then read, as git's pack-bitmap.c
// traverses the haves its bitmaps do not cover, entering only what no
// bitmap or earlier tree has already given the client; so the client is
// known to hold what its haves reach, and nothing it holds is sent. A have
// tree without a bitmap is read the same way. A have the index does not
// hold is passed over, as the walk passes over one the repository lacks; a
// tree the store cannot give, or a tag have without a bitmap, gives only
// itself, which errs on the side of sending. A filter of blob:none (alone,
// or combined only with itself) leaves out every blob not wanted; a wanted
// object is sent whatever the filter, as the walk sends it.
//
// The index cannot answer, and the fetch walks, when a want is not in it
// or has no bitmap, when the fetch is shallow (it deepens, or the client
// has shallow commits), or under any other filter.
//
// Sans-IO as the walk is: the trees it reads are asked for by `requests()`
// and answered by `supply()`; everything else the index answers. Bounded as
// the walk is: more than `limits.max_objects` objects to send, or trees
// read, throws WalkError. One thread at a time; waits on nothing.

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/protocol/v2.h"
#include "ilmarinen/repo/bitmap.h"
#include "ilmarinen/repo/reach_view.h"
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo {

struct ReachSelection {
  // Each object to send once, by position: the order the packs store them.
  std::vector<Listed> listed;
  // Whether the client holds an object, as the walk's client_has answers
  // it: a thin pack may send a delta on such a base.
  bool client_has(const git::ObjectId& id) const;

  std::shared_ptr<const ReachView> view;
  // The positions the client holds.
  Bitmap had;
};

class ReachSelect {
 public:
  // Throws std::invalid_argument for a null view.
  ReachSelect(std::shared_ptr<const ReachView> view, const std::vector<git::ObjectId>& wants, const std::vector<git::ObjectId>& haves,
              const std::vector<protocol::Filter>& filter, const Deepen& deepen, WalkLimits limits = {});

  // Whether the index answers this fetch; when not, nothing is asked for.
  bool answers() const noexcept { return _answers; }
  // The trees to read now, each asked for once.
  std::vector<git::ObjectId> requests();
  // `looked` is nothing for a tree the store cannot give. Throws WalkError
  // past the bound, and std::logic_error for an id not asked for.
  void supply(const git::ObjectId& id, std::optional<Looked> looked);
  bool finished() const noexcept { return _answers && _to_read.empty() && _asked == 0; }
  // The selection, once. Throws WalkError past the bound, and
  // std::logic_error before it is finished.
  ReachSelection take();

 private:
  void add_have(uint32_t position);
  void read_later(uint32_t position);

  std::shared_ptr<const ReachView> _view;
  WalkLimits _limits;
  bool _answers = false;
  bool _no_blobs = false;
  Bitmap _wanted{0};
  Bitmap _had{0};
  // Trees ever queued to read; those to ask for next; how many asked are unanswered.
  Bitmap _queued{0};
  std::vector<uint32_t> _to_read;
  size_t _asked = 0;
  size_t _reads = 0;
  std::vector<uint32_t> _want_positions;
  std::vector<bool> _walked;
};

}  // namespace ilmarinen::repo
