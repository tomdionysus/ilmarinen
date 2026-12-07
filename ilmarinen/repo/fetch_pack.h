//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The pack a fetch sends (design, section 4.5: "reusing stored deltas where
// the base goes too", streamed in stored order, never held whole), from the
// walk's list (repo/walk.h) and the repository's stored packs, as `git
// pack-objects` reuses what is packed.
//
// The pack's header goes to the sink at construction: the count is all it
// holds. The listed entries are then read as they are stored, oldest pack
// first and by offset within each, in spans of at most `span_bytes` that
// never cross a piece of the pack, entries less than `gap_bytes` apart read
// through, at most `spans_in_flight` spans asked for at once. Each entry is
// copied to the sink as its bytes arrive, however many spans it takes, so a
// fetch holds its spans in flight and no more (discipline 5).
//
// A stored whole object is copied verbatim; so is a stored delta whose base
// is already written (an ofs-delta when the client takes them, a ref-delta
// otherwise) or, for a thin pack, one whose base the client holds. A delta
// whose base is listed but comes later is read again after the stream, once
// its base is out, bases first; one whose base is not going, or whose chain
// in the pack would pass `max_delta_depth`, is rebuilt whole from its chain.
// A client is never sent a delta on a base it may not hold.
//
// It reads nothing itself, as the walk does not: its caller asks `requests()`
// for the byte ranges of stored packs it needs, reads them, and answers each
// with `supply()`, in any order. One thread at a time; waits on nothing.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <stdexcept>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/locator.h"
#include "ilmarinen/repo/object_reader.h"
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo {

// A fetch's pack that cannot be made: an object no pack holds, stored bytes
// that do not read as the index says, a chain past its bound.
class FetchPackError : public StoredPackError {
 public:
  using StoredPackError::StoredPackError;
};

struct FetchPackOptions {
  // The client's ofs-delta capability.
  bool ofs_delta = false;
  // For a client that asked for a thin pack: whether it holds an object
  // (Walk::client_has). A stored delta on a base it holds goes as a
  // ref-delta on that base, outside the pack.
  std::function<bool(const git::ObjectId&)> client_has{};
  // The most bytes one span reads, the spans asked for at once, and the
  // most bytes between two listed entries read through rather than skipped.
  uint64_t span_bytes = uint64_t{2} << 20;
  size_t spans_in_flight = 2;
  uint64_t gap_bytes = uint64_t{64} << 10;
  // Objects rebuilt from their chains at once.
  size_t rebuilds_in_flight = 8;
  // Every object's size and every delta's, and the longest chain rebuilt.
  uint64_t max_object_size = uint64_t{1} << 28;
  uint32_t max_delta_depth = 50;
};

class FetchPack {
 public:
  // `objects`: the walk's list. `locator`: where each is. `packs`: the own
  // index of every pack the locator may name, newest first as the snapshot
  // holds them (their entries' offsets give each entry's length). Both
  // outlive this. Throws std::invalid_argument for a pack's index missing, a
  // multi-pack index among them, or a span size or spans in flight of zero.
  FetchPack(git::ObjectFormat format, std::vector<Listed> objects, const Locator& locator, std::vector<git::IndexedPack> packs, git::PackSink sink,
            FetchPackOptions options = {});
  ~FetchPack();
  FetchPack(const FetchPack&) = delete;
  FetchPack& operator=(const FetchPack&) = delete;

  // The ranges to read next; empty once finished, or while ones asked for
  // are owed.
  std::vector<Range> requests();
  // The bytes of a range asked for, all of them. Throws FetchPackError as
  // the class says, and std::logic_error for a range not asked for.
  void supply(const Range& range, std::span<const uint8_t> bytes);

  bool finished() const noexcept;
  // The pack's checksum, once finished.
  const git::ObjectId& checksum() const;
  // How many stored deltas went as deltas, and how many objects were
  // rebuilt whole from a chain: the reuse a fetch got.
  size_t reused_deltas() const noexcept;
  size_t rebuilt() const noexcept;
  // Entries written so far, and in all: for progress.
  size_t written() const noexcept;
  size_t total() const noexcept;

 private:
  struct State;
  std::unique_ptr<State> _state;
};

}  // namespace ilmarinen::repo
