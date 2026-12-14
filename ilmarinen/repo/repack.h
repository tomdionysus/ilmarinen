//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Which packs a repack rolls into one (TODO/2026-11-29-design.md, section
// 4.1: geometric repack under a lease), as `git repack --geometric=<factor>`
// chooses them (git's builtin/repack.c, split_pack_geometry): the packs in
// order of their object counts, smallest first, the smallest ones rolled up
// until every pack left holds at least `factor` times as many objects as the
// next smaller and the rolled-up pack together. A repository pushed to often
// so keeps a logarithmic number of packs, each push's small pack soon folded
// into a larger one, without ever rewriting the largest.
//
// The packs chosen are rolled into one by copying their entries, never
// recompressing (TODO/2026-12-13-repack.md, "The roll-up"), oldest source
// first and each in its own order, every object once (Tom, 2026-12-14): an
// object an older source holds is not copied again, so the rolled pack
// passes git's `verify-pack` and `index-pack --strict`. Each entry's zlib
// stream is copied verbatim; its header is written again, and an OFS_DELTA
// whose base moved, or was a copy not kept, names the kept copy at its new
// offset, which always lies before it (the kept copy is the first met).
// Every entry's place and length come from its source's index, so a source
// must list every entry it holds; the new index is the entries as written.
// Offsets are 64 bits throughout, so a rolled pack past 4 GiB needs nothing
// more; the header's count is git's 32 bits, so the caller rolls fewer
// sources past 2^32 - 1 objects.
//
// Pure: waits on nothing. geometric_roll_up and kept_by_source are
// thread-safe; a RollWriter has one caller at a time.

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "ilmarinen/git/pack.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/records.h"

namespace ilmarinen::repo {

inline constexpr uint32_t default_geometric_factor = 2;

struct PackWeight {
  PackId pack;
  uint64_t objects = 0;
};

// The packs to roll into one, smallest first; none when the packs already
// progress by `factor`. Ties in object count are ordered by pack id, so every
// node chooses alike. Throws std::invalid_argument for a factor below 2, a
// pack listed twice, or counts whose products overflow.
std::vector<PackId> geometric_roll_up(std::vector<PackWeight> packs, uint32_t factor = default_geometric_factor);

// A pack to roll up: its own index, and the count its own header gives,
// which must be the index's (a pack holding entries its index omits cannot
// be cut into entries from it).
struct RollSource {
  const git::PackIndex* index = nullptr;
  uint32_t header_count = 0;
};

// How many objects each of `sources`, oldest first, adds to their roll-up:
// those no older source holds. Throws std::invalid_argument for an index
// missing.
std::vector<uint64_t> kept_by_source(std::span<const RollSource> sources);

// Writes the roll-up of `sources`, oldest first, to `sink` as their bytes
// are given: the header at construction, each entry as its bytes complete
// it, the checksum at finish().
class RollWriter {
 public:
  // Throws std::invalid_argument for no sources, an index missing, a
  // multi-pack index or one of another format than `format`, a header count
  // other than its index's, an index whose first entry is not at the pack's
  // first byte past its header or with an entry outside the pack, and more
  // than 2^32 - 1 objects kept.
  RollWriter(git::ObjectFormat format, std::vector<RollSource> sources, git::PackSink sink);

  // The objects the rolled pack holds: its header's count.
  uint32_t count() const noexcept { return _count; }
  // The next bytes of the sources, in any pieces: each source's from offset
  // 12 up to its checksum, then the next's. Throws git::MalformedPack for an
  // entry header that is not one or overruns its entry, or an OFS_DELTA base
  // that is not an entry of its source, and std::invalid_argument for bytes
  // past the last source. What the sink throws passes through.
  void feed(std::span<const uint8_t> bytes);
  // Writes the checksum and returns it. Throws std::invalid_argument when
  // the sources' bytes have not all been given.
  git::ObjectId finish();
  // Bytes written so far, the header included, the checksum once finished.
  uint64_t written() const noexcept { return _writer.written() + (_finished ? git::raw_size(_format) : 0); }
  // The rolled pack's index entries, every one in pack 0, after finish().
  std::vector<git::IndexEntry> entries() const;

 private:
  struct Entry {
    uint64_t offset = 0;
    uint64_t length = 0;
    // Its place in its source's index.
    uint32_t position = 0;
    bool kept = false;
    // Its offset in the rolled pack, once written.
    std::optional<uint64_t> moved;
  };
  struct Source {
    const git::PackIndex* index = nullptr;
    // By offset.
    std::vector<Entry> entries;
    // Index position to entries' place.
    std::vector<uint32_t> by_position;
  };

  static std::vector<Source> prepared(git::ObjectFormat format, const std::vector<RollSource>& sources);
  static uint32_t counted(const std::vector<Source>& sources);
  void begin(Entry& entry, const git::EntryHeader& header);
  void next_entry();
  // Where the kept copy of `id` was written.
  uint64_t kept_offset(const git::ObjectId& id) const;

  git::ObjectFormat _format;
  std::vector<Source> _sources;
  uint32_t _count = 0;
  git::PackWriter _writer;
  size_t _source = 0;
  size_t _entry = 0;
  // Bytes of the current entry given so far.
  uint64_t _done = 0;
  bool _begun = false;
  std::vector<uint8_t> _held;
  bool _finished = false;
};

}  // namespace ilmarinen::repo
