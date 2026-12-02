//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// upload-pack's `fetch` command over one repository (gitprotocol-v2,
// "fetch"; design, section 4.5): the parsed request answered from the
// repository's stored packs.
//
// want-ref and deepen-not name refs, which the caller resolves (its refs are
// the shard space's, read at one view). The haves the repository holds are
// acknowledged. A client still negotiating (no "done") gets
// "acknowledgments" and, when the server can give up as git's
// ok_to_give_up does, "ready" and the pack in the same response; otherwise
// only the acknowledgments and a flush, and it goes on. Giving up is
// git's can_all_from_reach_with_flag: every have the repository holds and
// each have commit's parents are the client's; every wanted commit (a tag
// peeled; a tree or blob says nothing) must reach one of them through
// commits no older than the oldest have. Never under wait-for-done, never
// with nothing in common. With "done", the pack at once.
//
// The pack is the walk's list (repo/walk.h) built by FetchPack, the walk's
// lookups answered by an ObjectReader, everything read through byte ranges of
// stored packs: the caller answers `requests()` with `supply()`, as for each
// of those. The response goes to the sink as it is made: the sections,
// "packfile", the pack on side-band 1 in packets of at most 65515 bytes, and
// a flush.
//
// A request that cannot be answered throws: protocol::ProtocolError for a
// ref it names that is not there, WalkError, StoredPackError. Once
// `pack_started()`, the caller ends the stream with an error on side-band 3;
// before it, with an ERR packet. One thread at a time; waits on nothing.
//
// "include-tag" is git's pack-objects --include-tag (add_ref_tag,
// add_tag_chain): each tag ref's annotated tag whose chain of tags peels to
// an object the pack sends goes with it, with every tag of that chain. A tag
// that will not parse, or a chain past the reader's depth bound, is left out.

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/protocol/v2.h"
#include "ilmarinen/repo/fetch_pack.h"
#include "ilmarinen/repo/locator.h"
#include "ilmarinen/repo/object_reader.h"
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo {

// A ref's id by its full name, or nothing.
using RefResolver = std::function<std::optional<git::ObjectId>(const std::string& name)>;
// Where the response's bytes go, in order.
using ResponseSink = std::function<void(std::string_view bytes)>;

struct FetchCommandLimits {
  WalkLimits walk;
  ReaderLimits reader;
  FetchPackOptions pack;
};

class FetchCommand {
 public:
  // `tags`: the ids of the refs under refs/tags/, read at the same view as
  // `refs`. `locator` and `packs` (every pack's own index) outlive this.
  // Throws as the class says for a ref the request names that `refs` does
  // not hold.
  FetchCommand(git::ObjectFormat format, protocol::FetchArguments arguments, const RefResolver& refs, const std::vector<git::ObjectId>& tags,
               const Locator& locator, std::vector<git::IndexedPack> packs, ResponseSink sink, FetchCommandLimits limits = {});
  ~FetchCommand();
  FetchCommand(const FetchCommand&) = delete;
  FetchCommand& operator=(const FetchCommand&) = delete;

  std::vector<Range> requests();
  void supply(const Range& range, std::span<const uint8_t> bytes);

  // Whether the whole response has gone to the sink.
  bool finished() const noexcept;
  // Whether the "packfile" section has begun.
  bool pack_started() const noexcept;

 private:
  struct State;
  std::unique_ptr<State> _state;
};

}  // namespace ilmarinen::repo
