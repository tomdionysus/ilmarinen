//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The reachability index's build over stored packs (design, section 4.5): a
// ReachBuilder whose objects are read through an ObjectReader, as the fetch
// command reads its walk's, so serve() runs it as it runs any command over
// stored packs. It asks for byte ranges of the packs with `requests()`, is
// answered with `supply()`, and is finished when the builder is.
//
// The reader's bounds hold: at most `in_flight` objects and
// `pieces_in_flight` pieces at once, its cache within `cache_bytes`; the
// builder asks for at most `batch` objects at once (discipline 5).
//
// One thread at a time; waits on nothing.

#include <memory>
#include <span>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/locator.h"
#include "ilmarinen/repo/object_reader.h"
#include "ilmarinen/repo/reach_builder.h"
#include "ilmarinen/repo/reach_index.h"

namespace ilmarinen::repo {

struct ReachCommandLimits {
  ReaderLimits reader;
  ReachBuildLimits build;
};

class ReachCommand {
 public:
  // `locator`, the indexes of `packs` and `midx` outlive the command; `midx`
  // covers `packs`. Throws as ReachBuilder's and PackLayouts' constructors do.
  ReachCommand(git::ObjectFormat format, const Locator& locator, std::vector<git::IndexedPack> packs, const git::PackIndex* midx,
               const git::PackName& midx_name, std::vector<git::ObjectId> tips, ReachCommandLimits limits = {});
  ~ReachCommand();
  ReachCommand(const ReachCommand&) = delete;
  ReachCommand& operator=(const ReachCommand&) = delete;

  // The ranges to read next; empty once finished. Throws ReachBuildError as
  // the builder does.
  std::vector<Range> requests();
  // A range asked for, all of it. Throws StoredPackError as the reader does,
  // ReachBuildError as the builder does.
  void supply(const Range& range, std::span<const uint8_t> bytes);
  bool finished() const noexcept;
  // The index, once finished. Throws std::logic_error before.
  const ReachIndex& index() const;

 private:
  struct State;
  std::unique_ptr<State> _state;
};

}  // namespace ilmarinen::repo
