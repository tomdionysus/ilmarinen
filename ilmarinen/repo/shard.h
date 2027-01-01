//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The owner of a repository shard space (design, section 4.2): Ilmarinen's
// codec, merge and mutation over a Dagda head space whose tree holds the
// entries of records.h. A repository lives in shard `shard_of(id, K)` of K
// spaces named `ilmarinen.repos.<n>`, each tree-shaped, a commit accepted by
// the node that makes it (design 4.4), K fixed at `ilmarinend init`.
//
// The merge folds two heads key by key over the tree's diff, each key by
// records.h's merge: a pure function of the two heads, reading no base and
// nothing of this node's, so every reconciler of a pair mints one commit
// (H8). The mutation applies a list of operations, each checked against the
// parent this node commits on: a repository's creation, a ref's update with
// git's compare-and-swap, a pack's addition or removal, a repack's
// multi-pack index, a Git LFS object's addition, HEAD's move, a repository's
// deletion and the purge of what it held. A push's compare and
// swap refuses a stale push on this node's side of a split; one made on the
// other side folds into a conflicted ref (section 4.3).
//
// Immutable once made, so thread-safe. The codec and merge wait on the node
// store they are given; nothing else waits.

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "dagda/heads/space.h"
#include "dagda/heads/tree.h"
#include "ilmarinen/repo/records.h"

namespace ilmarinen::repo {

// The shard count a cluster is made with unless `ilmarinend init` says.
inline constexpr uint32_t default_shards = 16;
// The bound on one entry's encoding in its leaf.
inline constexpr size_t entry_bytes_max = 512 * 1024;
// The bound on the operations of one commit: a push's commands at
// receive-pack's bound (protocol::PushLimits::max_commands) and its pack.
inline constexpr size_t operations_max = 4096 + 1;

// The shard a repository lives in, of `count`: the first eight bytes of the
// SHA-256 of its id, big-endian, modulo `count`. Throws std::invalid_argument
// for a count of zero.
uint32_t shard_of(const RepoId& repo, uint32_t count);
// `ilmarinen.repos.<n>`.
std::string shard_name(uint32_t shard);

// Makes a repository: its meta, written only where none is.
struct CreateRepo {
  RepoId repo;
  Meta meta;
};

// Moves a ref from `old` to `now`, as one line of git's push: git's null id
// as `old` creates the ref, as `now` deletes it. `force` skips the compare,
// which the caller decides the principal may.
struct UpdateRef {
  RepoId repo;
  std::string name;
  git::ObjectId old = git::ObjectId::null(git::ObjectFormat::sha1);
  git::ObjectId now = git::ObjectId::null(git::ObjectFormat::sha1);
  bool force = false;
};

// Names a pack in a repository, claiming its index (CONTROL) and its
// extents (DATA) under the commit's dot.
struct AddPack {
  RepoId repo;
  PackId pack;
  std::vector<dagda::store::ObjectId> extents;
};

// Withdraws a pack from a repository, as a repack does once its objects are
// in other packs.
struct RemovePack {
  RepoId repo;
  PackId pack;
};

// Names a repository's multi-pack index, as a repack does with the packs it
// adds and removes, claiming the index (CONTROL) under the commit's dot.
struct SetMultiPackIndex {
  RepoId repo;
  PackId index;
};

// Names a repository's reachability index (design 4.5), as the build after
// a push does in one commit with the multi-pack index it was built over,
// claiming the index (CONTROL) under the commit's dot.
struct SetReachIndex {
  RepoId repo;
  PackId index;
};

// Names a Git LFS object in a repository (design 4.7), claiming its pieces
// (DATA) under the commit's dot: the value's, and for a manifest its data
// pieces, which `data` names (the value names only its name list's). A
// second store of one object supersedes the first's candidate, as any write
// does; either serves.
struct AddLfsObject {
  RepoId repo;
  LfsOid oid{};
  LfsValue bytes;
  std::vector<git::PackName> data{};
};

// Points HEAD at `head`, a full ref name: a ref that exists, or any while the
// repository has none.
struct SetHead {
  RepoId repo;
  std::string head;
};

// Deletes a repository: its meta says so, and every other operation finds no
// repository. What it held stays until PurgeKeys.
struct DeleteRepo {
  RepoId repo;
};

// Deletes the entries of a deleted repository under `keys`, its meta not
// among them: 1 to operations_max, the next purge's listing naming more. A
// key that holds nothing is left as it is. A deletion is a candidate, as a
// ref's is, so a commit made beside it does not bring the entry back, and is
// dropped past the deletion window.
struct PurgeKeys {
  RepoId repo;
  std::vector<std::string> keys;
};

using Operation = std::variant<CreateRepo, UpdateRef, AddPack, RemovePack, SetMultiPackIndex, SetReachIndex, AddLfsObject, SetHead, DeleteRepo, PurgeKeys>;

// What became of one operation on the parent it was checked against.
enum class Outcome : uint8_t {
  done = 1,     // written
  stale = 2,    // a ref's old value is none of its candidates
  missing = 3,  // the repository has no meta, or is deleted
  exists = 4,   // the repository already has a meta, or is not deleted
  format = 5,   // an id of another object format than the repository's
  no_ref = 6,   // HEAD's target does not exist, in a repository that has refs
};

// Each operation's outcome, in the order given, as the attempt that
// committed found them.
struct Outcomes {
  std::vector<Outcome> outcomes;
  // Whether that attempt refused the commit (Refused): what tells a refusal
  // from a commit that failed after it, which the mutation's caller sees
  // only as the exception's text.
  bool refused = false;
};

// A mutation refused whole: atomic and an operation not done, or nothing to
// write. Nothing was committed; the outcomes say why.
class Refused : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// The head as the codec decodes it.
struct ShardHead {
  uint32_t floor = 1;  // zero only on genesis
  dagda::heads::HeadClock clock;
  std::vector<dagda::heads::Hash256> merge_parents;
  std::optional<dagda::store::ObjectId> root;
  bool operator==(const ShardHead&) const = default;
};

class ShardTree;

class ShardOwner {
 public:
  ShardOwner();
  ~ShardOwner();
  ShardOwner(const ShardOwner&) = delete;
  ShardOwner& operator=(const ShardOwner&) = delete;

  // The spec of shard `shard`: this owner's codec, merge, tree and founding,
  // every node holding it, a commit accepted by the node that makes it.
  dagda::heads::SpaceSpec spec(uint32_t shard) const;

  const dagda::heads::Tree<Entry>& tree() const noexcept;
  const std::shared_ptr<const dagda::heads::Codec>& codec() const noexcept { return _codec; }
  const std::shared_ptr<const dagda::heads::Merge>& merge() const noexcept { return _merge; }
  static const ShardHead& head_of(const dagda::heads::State& state);

  // The operations as one commit. Each is checked against the attempt's
  // parent in turn, the ones before it applied; with `atomic`, any outcome
  // but done refuses the whole commit (Refused). One with nothing to write
  // refuses it too. `outcomes`, when given, is filled on every attempt.
  // Throws std::invalid_argument at once for no operations, more than
  // operations_max, or an operation past the bounds.
  dagda::heads::MutationFactory mutation(std::vector<Operation> operations, bool atomic, std::shared_ptr<Outcomes> outcomes = nullptr) const;

 private:
  std::shared_ptr<const ShardTree> _tree;
  std::shared_ptr<const dagda::heads::Codec> _codec;
  std::shared_ptr<const dagda::heads::Merge> _merge;
};

}  // namespace ilmarinen::repo
