//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The entries of a repository shard space (design, sections 4.2 and 4.3):
// what each key of a shard's tree holds, the key it is held under, and the
// merge of two heads' entries. Pure: no Dagda space, no clock; waits on
// nothing; thread-safe.
//
// A repository is several keys under its id, so a push rewrites only the
// refs it moves: `<repo>/meta` (the object format and HEAD), `<repo>/ref/
// <name>` per ref, `<repo>/pack/<index id>` per pack, `<repo>/midx` (the
// multi-pack index's object id, written by each repack, section 4.1), apart
// from the meta so a repack and a change of HEAD never conflict,
// `<repo>/reach` (the reachability index's object id, section 4.5, written
// by the build after a push), and `<repo>/lfs/<sha256>` per Git LFS object
// (section 4.7): where its bytes are.
//
// Every key holds a slot: a multi-value register. Each write is a candidate
// tagged with the dot of the commit that made it, and the slot carries every
// dot it has seen of that key (`seen`, per author the highest sequence). A
// write supersedes every candidate its parent held. The merge of two slots
// reads nothing but the two: a candidate stays when the other side holds it
// too or has not seen its dot, so a move on one side supersedes the other's
// older value and two moves made apart both stay: a conflicted ref when
// their values differ, one value read when they agree. No common ancestor is read, so every node that
// folds a pair mints one commit (Dagda's Merge contract, H8), however much
// history it has truncated. A deletion is a candidate too, so a ref deleted
// on one side and moved on the other is conflicted with the deletion an
// explicit member; a slot holding only a deletion is dropped once it is
// older than the deletion window, by the next commit that touches its leaf.
//
// Candidates are ordered as the cluster advertises them: the highest stamp
// (the writer's wall clock at its commit) first, then the higher author id,
// then the higher sequence.
//
// Every entry is versioned from 1. Version 2 is an LFS entry holding a
// manifest, each value after its form; every other entry is version 1, so an
// entry made before the manifest keeps its bytes, and any other version is
// refused. Every field is bounded and checked, as a peer wrote it, and an
// entry decodes only from its one canonical encoding.

#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "dagda/store/object_id.h"
#include "dannan/identity/node_id.h"
#include "ilmarinen/directory/cluster_settings.h"
#include "ilmarinen/directory/records.h"
#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack_index.h"

namespace ilmarinen::repo {

using Bytes = std::vector<uint8_t>;
using NodeId = dannan::identity::NodeId;
using RepoId = directory::RepoId;
// A pack, named by its index's Dagda object id (design, section 4.1).
using PackId = dagda::store::ObjectId;

// An entry whose bytes are not an entry, or not of the kind its key names.
class MalformedEntry : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// The bounds an entry is held to, on write and on read.
inline constexpr size_t ref_name_max = 1024;
inline constexpr size_t authors_max = 4096;
inline constexpr size_t candidates_max = 4096;
// The most pieces one LFS object's bytes are cut into: 128 GiB at the
// default 16 MiB piece, and 256 KiB of names, within an entry's bound.
inline constexpr size_t lfs_pieces_max = 8192;
// How long a slot holding only a deletion is kept: Dagda's tombstone window.
inline constexpr int64_t deletion_window_ns = int64_t{30} * 24 * 3600 * 1000000000;

// The commit that wrote a candidate, Dagda's dot: its author id and that
// author's sequence, never zero. An author id is not a node's: a node takes
// a fresh one whenever a head lacks a commit it had accepted, so every commit
// under one author stands on a parent holding all that author's earlier ones
// (Dagda, 2026-11-30). That is what makes `seen` sound.
struct Dot {
  NodeId author{};
  uint64_t sequence = 0;
  auto operator<=>(const Dot&) const = default;
};

// Per author id, the highest sequence of that author's writes to one key
// that this slot has seen. Dagda never accepts a commit whose author's
// earlier commits are missing, so every dot at or below it has been seen.
using Seen = std::map<NodeId, uint64_t>;

// Whether `seen` holds `dot`.
bool covers(const Seen& seen, const Dot& dot) noexcept;

template <class T>
struct Candidate {
  T value{};
  Dot dot;
  int64_t stamp_ns = 0;  // the writer's wall clock at its commit
  bool operator==(const Candidate&) const = default;
};

// A multi-value register: at least one candidate, in the cluster's order,
// one per dot, each dot among `seen`. Two candidates may hold one value.
template <class T>
struct Slot {
  std::vector<Candidate<T>> candidates;
  Seen seen;
  bool operator==(const Slot&) const = default;
};

// What `<repo>/meta` holds: the object format, fixed when the repository is
// made, and HEAD's target, a full ref name.
struct Meta {
  git::ObjectFormat format = git::ObjectFormat::sha1;
  std::string head;
  bool operator==(const Meta&) const = default;
};

// HEAD's target in the meta of a deleted repository: a name no repository's
// HEAD is given.
inline constexpr std::string_view deleted_head = "refs/ilmarinen/deleted";

// A ref's value; none is a deletion.
using RefValue = std::optional<git::ObjectId>;
// A pack's presence; false is a removal.
using PackValue = bool;

using MetaSlot = Slot<Meta>;
using RefSlot = Slot<RefValue>;
using PackSlot = Slot<PackValue>;
// The multi-pack index. Two repacks made apart leave two candidates; any one
// serves a lookup, since the present packs it does not name are searched
// after it, and the next repack supersedes them all.
// The zero id, which no object has, is a deletion.
using MidxSlot = Slot<PackId>;
// A Git LFS object's id: the SHA-256 of its content.
using LfsOid = std::array<uint8_t, 32>;
// Where an LFS object's bytes are: its length, the piece size it was cut at
// and its pieces, none for an object of length zero. Up to lfs_pieces_max
// data pieces it is inline, `pieces` naming them. Past that it is a
// manifest: `pieces` are those of its name list, whose bytes are the data
// pieces' 32-byte names in order, cut at `piece_bytes` as any object's are,
// and the data pieces are read through it (lfs_store.h). Two nodes storing
// one object apart leave two candidates; any one serves, the bytes being the
// same by their hash.
struct LfsValue {
  uint64_t length = 0;
  uint64_t piece_bytes = 0;
  std::vector<git::PackName> pieces;
  bool manifest = false;
  friend bool operator==(const LfsValue&, const LfsValue&) = default;
};
// The longest LFS object an entry names: lfs.max_object_bytes's upper bound.
inline constexpr uint64_t lfs_length_max = directory::lfs_object_bytes_most;
// An LFS object's deletion: one byte in one piece, the zero object id. Length
// zero is the empty object's own value.
LfsValue deleted_lfs();
using LfsSlot = Slot<LfsValue>;
// The reachability index (design 4.5): its control object, built with one
// multi-pack index, which it names. Two builds made apart leave two
// candidates; one naming a multi-pack index the record does not name, or
// a pack no longer present, is not used. The zero id is a deletion.
struct ReachValue {
  PackId index;
  bool operator==(const ReachValue&) const = default;
};
using ReachSlot = Slot<ReachValue>;

// What one key of a shard holds.
struct Entry {
  std::variant<MetaSlot, RefSlot, PackSlot, MidxSlot, LfsSlot, ReachSlot> slot;
  bool operator==(const Entry&) const = default;
};

// ---- Keys -------------------------------------------------------------------

// `<repo hex>/`: every key of one repository.
std::string repo_prefix(const RepoId& repo);
std::string meta_key(const RepoId& repo);
// `<repo hex>/ref/`.
std::string ref_prefix(const RepoId& repo);
// `<repo hex>/ref/<name>`. Throws std::invalid_argument for a name that is
// not a valid ref name of at most ref_name_max bytes.
std::string ref_key(const RepoId& repo, std::string_view name);
// `<repo hex>/pack/`.
std::string pack_prefix(const RepoId& repo);
std::string pack_key(const RepoId& repo, const PackId& pack);
// The pack a pack key names; none for any other key.
std::optional<PackId> pack_of_key(std::string_view key);
std::string midx_key(const RepoId& repo);
std::string reach_key(const RepoId& repo);
// `<repo hex>/lfs/`.
std::string lfs_prefix(const RepoId& repo);
// `<repo hex>/lfs/<oid hex>`.
std::string lfs_key(const RepoId& repo, const LfsOid& oid);
// A ref name of at most ref_name_max bytes, valid by git's rules.
bool valid_ref(std::string_view name) noexcept;

// ---- Writes and the merge -----------------------------------------------------

// The slot after a write of `value` at `dot` on `parent` (none: the key was
// never written): one candidate, superseding all the parent held. Throws
// std::invalid_argument for a zero sequence or a dot the parent has seen.
template <class T>
Slot<T> write(const std::optional<Slot<T>>& parent, T value, Dot dot, int64_t stamp_ns);

// The merge of two slots of one key: a pure function of the two.
template <class T>
Slot<T> merge(const Slot<T>& a, const Slot<T>& b);

// The merge of two entries of one key. Throws MalformedEntry for two of
// different kinds.
Entry merge(const Entry& a, const Entry& b);

// ---- Reads ------------------------------------------------------------------

// The slot's values in the cluster's order, each once: what is advertised.
template <class T>
std::vector<T> values(const Slot<T>& slot);

// A ref whose candidates hold more than one value: moved apart, to
// different values, on two sides of a split.
bool conflicted(const RefSlot& ref) noexcept;
// A ref whose every candidate is a deletion: it does not exist.
bool deleted(const RefSlot& ref) noexcept;
// A repository whose meta has a deletion among its candidates: a HEAD moved
// on the other side of a split does not undo it.
bool deleted(const MetaSlot& meta) noexcept;
// Whether the entry holds something: a meta not deleted, or a slot with a
// candidate that is no deletion.
bool live(const Entry& entry) noexcept;
// Whether a push whose old value is `old` (git's null id for "create") may
// move `ref` (none: never written): `old` is one of its candidates, a
// deletion standing for the null id.
bool expects(const std::optional<RefSlot>& ref, const git::ObjectId& old) noexcept;
// A pack is present while any candidate says so: a pack wrongly kept costs
// space until the next repack, a pack wrongly dropped loses objects.
bool present(const PackSlot& pack) noexcept;
// An entry no longer live (a deleted ref, a removed pack, whatever a deleted
// repository held) whose newest candidate is older than the deletion window at `now_ns`.
bool lapsed(const Entry& entry, int64_t now_ns) noexcept;
// Whether `bytes` names the pieces its length takes: none for length zero
// (and a piece size of zero), otherwise a piece size and, inline, length /
// piece size pieces rounded up, at most lfs_pieces_max. A manifest names
// more data pieces than that, a length of at most lfs_length_max, and its
// name list's pieces: 32 bytes a data piece, cut at the piece size, at most
// lfs_pieces_max of them.
bool whole(const LfsValue& bytes) noexcept;
// How many data pieces `bytes` names, inline or through its name list.
uint64_t data_pieces(const LfsValue& bytes) noexcept;

// ---- Encoding ---------------------------------------------------------------

// Throws std::invalid_argument for an entry past the bounds or not in its
// canonical form (candidates out of order, a repeated dot, a dot not seen).
Bytes encode(const Entry& entry);
// Throws MalformedEntry for anything encode would not have written.
Entry decode_entry(std::span<const uint8_t> bytes);

}  // namespace ilmarinen::repo
