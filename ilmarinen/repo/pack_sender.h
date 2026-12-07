//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The pack upload-pack sends once a fetch is settled, in either protocol: the
// objects the walk (repo/walk.h) or the reachability index
// (repo/reach_select.h) lists, include-tag's tags added, built by FetchPack
// (repo/fetch_pack.h), framed for the stream.
//
// "include-tag" is git's pack-objects --include-tag (add_ref_tag,
// add_tag_chain): each tag ref's annotated tag whose chain of tags peels to
// an object the pack sends goes with it, with every tag of that chain. A tag
// that will not parse, or a chain past `max_chain`, is left out. The tags are
// read through the command's ObjectReader.
//
// Framed on side-band 1 in packets of at most 65515 bytes, then a flush, as
// both protocols send it with side-band-64k; or raw, as v0 sends it without,
// with nothing after. Progress, when given, goes on band 2 between the
// pack's packets: the count as entries are written, the "Total" line before
// the flush. Sans-IO as what it uses: the caller answers
// `requests()` with `supply()`. One thread at a time; waits on nothing.

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/fetch_pack.h"
#include "ilmarinen/repo/locator.h"
#include "ilmarinen/repo/object_reader.h"
#include "ilmarinen/repo/progress.h"
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo {

struct PackSenderOptions {
  FetchPackOptions pack;
  // Send deltas on what the client holds, as `client_has` answers.
  bool thin = false;
  std::function<bool(const git::ObjectId&)> client_has;
  // Add the tags of `tag_refs` as include-tag does.
  bool include_tag = false;
  std::vector<git::ObjectId> tag_refs;
  uint32_t max_chain = 50;
  // Side-band 1 and a closing flush; raw otherwise.
  bool sideband = true;
  // The fetch's progress (repo/progress.h), which outlives this: "Counting
  // objects" as the pack is written, then "Total". None without.
  Progress* progress = nullptr;
};

class PackSender {
 public:
  // `listed` is what to send, each object once. `reader`, `locator` and
  // `packs` (every pack's own index) outlive this. The stream's bytes go to
  // `sink`, in order. Throws std::invalid_argument for a thin pack without
  // `client_has`.
  PackSender(git::ObjectFormat format, std::vector<Listed> listed, ObjectReader& reader, const Locator& locator, std::vector<git::IndexedPack> packs,
             std::function<void(std::string_view)> sink, PackSenderOptions options);
  ~PackSender();
  PackSender(const PackSender&) = delete;
  PackSender& operator=(const PackSender&) = delete;

  std::vector<Range> requests();
  // Throws StoredPackError as the reader and FetchPack do.
  void supply(const Range& range, std::span<const uint8_t> bytes);
  // Whether the whole pack, and its flush, have gone to the sink.
  bool finished() const noexcept;

 private:
  struct State;
  std::unique_ptr<State> _state;
};

}  // namespace ilmarinen::repo
