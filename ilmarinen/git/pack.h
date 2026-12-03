//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Reading a git pack, as `git index-pack` does, and writing one, as
// `git pack-objects` does (gitformat-pack, "pack-*.pack
// files have the following format"): "PACK", version 2 or 3, the object
// count, then each object as a type-and-size header and a zlib stream, an
// ofs-delta's base as a negative offset and a ref-delta's as an id before
// the stream, and last the format's hash of everything before it.
//
// A pack comes from a client or another node, so it is untrusted input: the
// object count, the pack's bytes and each object's inflated size are bounded
// by the caller's settings (TODO/2026-11-29-design.md, section 6.2), and so
// is the depth of a delta chain when deltas are resolved.
//
// Reading is in two passes, as git's is. PackScanner takes the bytes as they
// arrive, in any pieces, and never holds a whole object: it finds each
// entry, checks its stream inflates to exactly its declared size, hashes the
// whole objects as they inflate, and checks the trailing checksum
// (discipline 5). resolve_deltas() then gives every delta its id and type,
// reading entries again through the caller's reader (from memory here, from
// Dagda in the store), a thin pack's outside bases through the caller's
// lookup, and holding at most one chain of contents at a time.
//
// Everything is pure and waits on nothing. Malformed input throws
// MalformedPack, or CollisionAttack (a MalformedObject) for a SHA-1 input
// carrying one.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

#include "dannan/encoding/zlib.h"
#include "ilmarinen/git/object.h"
#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack_index.h"

namespace ilmarinen::git {

class MalformedPack : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// An entry's type as the pack numbers it: the four object types, and the two
// deltas.
enum class PackEntryKind : uint8_t { commit = 1, tree = 2, blob = 3, tag = 4, ofs_delta = 6, ref_delta = 7 };

struct PackEntry {
  // Where the entry's header starts in the pack.
  uint64_t offset = 0;
  PackEntryKind kind = PackEntryKind::blob;
  // The inflated size: the object's, or for a delta the delta's.
  uint64_t size = 0;
  // Header, base and compressed stream: the entry's bytes in the pack.
  uint64_t length = 0;
  // An ofs-delta's base: the offset of an earlier entry.
  std::optional<uint64_t> base_offset;
  // A ref-delta's base.
  std::optional<ObjectId> base_id;
  // A whole object's id; a delta's is resolve_deltas()'s.
  std::optional<ObjectId> id;

  bool is_delta() const noexcept { return kind == PackEntryKind::ofs_delta || kind == PackEntryKind::ref_delta; }
};

// The most bytes an entry's header and base take: ten of type and size, then
// an ofs-delta's ten of offset or a ref-delta's id.
inline constexpr size_t max_entry_header = 10 + 32;

// One entry's header and base, read at random from a stored pack (a fetch
// copying a stored entry): what PackScanner reads of it in passing.
struct EntryHeader {
  PackEntryKind kind;
  // The inflated size: the object's, or for a delta the delta's.
  uint64_t size;
  // An ofs-delta's base, as the offset of its entry in the pack.
  std::optional<uint64_t> base_offset;
  std::optional<ObjectId> base_id;
  // Bytes the header and base take: the zlib stream starts here.
  size_t length;
};

// The header of the entry at `offset` in a pack, from the bytes that start
// there; nothing when they end before the header does (read again with more,
// up to max_entry_header). The bytes are stored ones, from other nodes, so
// they are untrusted: throws MalformedPack for a type not one of the six, a
// size or base offset past 64 bits, and an ofs-delta base at or after the
// entry or before the pack's first entry.
std::optional<EntryHeader> parse_entry_header(ObjectFormat format, uint64_t offset, std::span<const uint8_t> bytes);

struct PackLimits {
  uint32_t max_objects = 1u << 20;
  uint64_t max_pack_bytes = uint64_t{1} << 32;
  // Every object's inflated size and every delta's, and every delta's result.
  uint64_t max_object_size = uint64_t{1} << 28;
  // The longest chain of deltas from a whole object.
  uint32_t max_delta_depth = 50;
};

class PackScanner {
 public:
  PackScanner(ObjectFormat format, PackLimits limits);

  // Takes the pack's next bytes, appending each entry it completes in them
  // to `entries`. Throws MalformedPack for anything gitformat-pack does not
  // allow, a pack past its limits, a checksum that is not the pack's, and
  // bytes after the checksum.
  void feed(std::span<const uint8_t> bytes, std::vector<PackEntry>& entries);
  // Whether the checksum has been read and matched.
  bool finished() const noexcept { return _state == State::done; }
  // Throws MalformedPack unless finished: the pack ended early.
  void finish() const;

  ObjectFormat format() const noexcept { return _format; }
  // The count the pack's header gives; 0 before it is read.
  uint32_t object_count() const noexcept { return _count; }
  // The pack's checksum, once finished.
  const std::optional<ObjectId>& checksum() const noexcept { return _checksum; }

 private:
  enum class State : uint8_t { header, entry_header, base, stream, trailer, done };

  void start_stream();
  size_t inflate(std::span<const uint8_t> bytes, std::vector<PackEntry>& entries);

  ObjectFormat _format;
  PackLimits _limits;
  State _state = State::header;
  uint64_t _offset = 0;
  uint32_t _count = 0;
  uint32_t _seen = 0;
  std::vector<uint8_t> _held;
  PackEntry _entry;
  int _shift = 0;
  std::vector<uint64_t> _offsets;
  dannan::encoding::Inflater _inflater;
  std::optional<ObjectHasher> _object;
  Hasher _pack;
  std::optional<ObjectId> _expected;
  std::optional<ObjectId> _checksum;
  std::vector<uint8_t> _buffer;
};

// The inflated bytes of `entry`: the object, or for a delta the delta.
// Throws MalformedPack when they are not there or not its size.
using EntryReader = std::function<std::vector<uint8_t>(const PackEntry& entry)>;

struct OutsideObject {
  ObjectType type;
  std::vector<uint8_t> content;
};
// A thin pack's base, by id, from the repository's other packs; nothing when
// the repository does not hold it.
using BaseLookup = std::function<std::optional<OutsideObject>(const ObjectId& id)>;

struct ResolvedObject {
  uint64_t offset;
  ObjectType type;
  // The object's size, not the entry's.
  uint64_t size;
  ObjectId id;
  // How many deltas from a whole object: 0 for one.
  uint32_t depth;
};

struct ResolvedPack {
  // In the pack's order.
  std::vector<ResolvedObject> objects;
  // The outside bases a thin pack named, sorted: what completes it.
  std::vector<ObjectId> outside_bases;
};

// The contents resolve_deltas shows its caller as it resolves, so that a
// push's checks read the pack once: each object of the pack that `wants`
// asks for, by type and id, is given to `visit` once, in no set order. A
// delta's content is in hand as its chain resolves; a whole object's is read
// for it only when wanted or a base.
struct ObjectVisitor {
  std::function<bool(ObjectType type, const ObjectId& id)> wants;
  std::function<void(const ResolvedObject& object, std::span<const uint8_t> content)> visit;
};

// Every object of a scanned pack with its id and type. Throws MalformedPack
// for an ofs-delta base that is not an entry, a base the pack does not hold
// and `lookup` does not give, a chain past the depth limit, a delta that
// does not apply, and an id twice in the pack. What `visitor.visit` throws
// passes through.
ResolvedPack resolve_deltas(ObjectFormat format, std::span<const PackEntry> entries, const EntryReader& reader, const BaseLookup& lookup,
                            const PackLimits& limits, const ObjectVisitor& visitor = {});

// The reader over a whole pack in memory, as a test or a small pack holds it.
EntryReader memory_reader(std::span<const uint8_t> pack, ObjectFormat format, uint64_t max_object_size);

// Ilmarinen's index of a resolved pack stored at `bytes`: every object in
// pack 0 at its offset.
std::vector<uint8_t> index_of(ObjectFormat format, const ResolvedPack& pack, const PackBytes& bytes);

// Where a written pack's bytes go, in order, as they are made.
using PackSink = std::function<void(std::span<const uint8_t> bytes)>;

// Writing a pack, as `git pack-objects` does: the header at construction,
// each entry as it is added, the checksum at finish(), every byte handed to
// the sink as it is made and none held after. A stored entry's stream is
// copied verbatim, not inflated and deflated again (law 2: a fetch streams
// what is stored). A deltified entry's base must be written before it,
// as an ofs-delta's always is, or named by id (a ref-delta), which a client
// resolves within the pack or, for a thin pack, from what it holds.
//
// Misuse is the caller's error and throws std::logic_error: more entries
// than the count, finish() short of it, an ofs-delta base that is not an
// earlier entry, an id of another format, anything after finish().
class PackWriter {
 public:
  PackWriter(ObjectFormat format, uint32_t count, PackSink sink, int level = 6);

  // Each returns the entry's offset, for an ofs-delta on it later.
  uint64_t add_object(ObjectType type, std::span<const uint8_t> content);
  uint64_t add_ofs_delta(uint64_t base_offset, std::span<const uint8_t> delta);
  uint64_t add_ref_delta(const ObjectId& base, std::span<const uint8_t> delta);
  // A stored entry's zlib stream, verbatim: `size` is the inflated size it
  // was stored with, `base_offset` the base's offset in this pack for an
  // ofs-delta, `base_id` the base for a ref-delta.
  uint64_t copy_entry(PackEntryKind kind, uint64_t size, std::optional<uint64_t> base_offset, std::optional<ObjectId> base_id, std::span<const uint8_t> stream);
  // copy_entry in parts, for a stream larger than is held at once: the
  // entry's header, then its stream's bytes in order by copy_more() until the
  // next entry or finish(). Nothing checks the parts add up to the stream.
  uint64_t begin_copy(PackEntryKind kind, uint64_t size, std::optional<uint64_t> base_offset, std::optional<ObjectId> base_id);
  void copy_more(std::span<const uint8_t> stream);
  // The bytes written so far, the header included.
  uint64_t written() const noexcept { return _offset; }
  // Writes the checksum and returns it: the pack's name.
  ObjectId finish();

 private:
  uint64_t begin_entry(PackEntryKind kind, uint64_t size, std::optional<uint64_t> base_offset, const std::optional<ObjectId>& base_id);
  void emit(std::span<const uint8_t> bytes);
  void deflate(std::span<const uint8_t> content);

  ObjectFormat _format;
  uint32_t _count;
  PackSink _sink;
  int _level;
  Hasher _hasher;
  uint64_t _offset = 0;
  std::vector<uint64_t> _offsets;
  bool _finished = false;
};

}  // namespace ilmarinen::git
