//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The pack a fetch sends (design, section 4.5: "reusing stored deltas where
// the base goes too", streamed, never held whole), from the walk's list
// (repo/walk.h) and the repository's stored packs, as `git pack-objects`
// reuses what is packed.
//
// Every object's entry is found by the Locator and its header read first, in
// bounded batches. A stored whole object is copied verbatim; so is a stored
// delta whose base goes in this pack, written after its base, as an ofs-delta
// when the client takes them and a ref-delta otherwise. Any other delta is
// rebuilt from its chain, one chain at a time, and written whole: a client is
// never sent a delta on a base it may not hold. A thin pack is the one
// exception git allows: a delta on a base the client holds goes as it is.
//
// It reads nothing itself, as the walk does not: its caller asks `requests()`
// for the byte ranges of stored packs it needs, reads them (a pack index's
// PackBytes maps an offset to its piece), and answers each with `supply()`.
// The pack goes to the sink as it is made. One thread at a time; waits on
// nothing.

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
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo {

// A fetch's pack that cannot be made: an object no pack holds, stored bytes
// that do not read as the index says, a chain past its bound.
class FetchPackError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// Bytes of a stored pack.
struct Range {
  git::PackName pack;
  uint64_t offset;
  uint64_t length;
  friend bool operator==(const Range&, const Range&) = default;
};

struct FetchPackOptions {
  // The client's ofs-delta capability.
  bool ofs_delta = false;
  // For a client that asked for a thin pack: whether it holds an object
  // (Walk::client_has). A stored delta on a base it holds goes as a
  // ref-delta on that base, outside the pack.
  std::function<bool(const git::ObjectId&)> client_has{};
  // Headers asked for at once.
  size_t batch = 256;
  // Every object's size and every delta's, and the longest chain rebuilt.
  uint64_t max_object_size = uint64_t{1} << 28;
  uint32_t max_delta_depth = 50;
};

class FetchPack {
 public:
  // `objects`: the walk's list. `locator`: where each is. `packs`: the own
  // index of every pack the locator may name (its entries' offsets give each
  // entry's length). Both outlive this. Throws std::invalid_argument for a
  // pack's index missing or a multi-pack index among them.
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

 private:
  struct State;
  std::unique_ptr<State> _state;
};

}  // namespace ilmarinen::repo
