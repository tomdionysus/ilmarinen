//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// receive-pack's commands over one repository (gitprotocol-pack, "Pushing
// Data To a Server"; git's builtin/receive-pack.c, execute_commands and
// update; design, sections 4.3, 4.4 and 6.2): the request PushReader read,
// the pack ReceivedPack checked and the store driver wrote, made into one
// commit of the repository's shard and the report the client reads.
//
// A pack refused leaves every command "unpacker error" and nothing to
// commit. Otherwise each command is checked as receive-pack's update checks
// it:
// - a ref under refs/ilmarinen/ is the server's (the conflicted refs'
//   candidates are advertised there) and is refused;
// - a new tip neither the pack nor the repository holds is "missing
//   necessary objects" (the pack's own links were its connectivity check);
// - deleting the ref HEAD names is "deletion of the current branch
//   prohibited", as git refuses it by default;
// - unless the principal may force, an update of a branch (refs/heads/)
//   whose old commit is not an ancestor of its new one is "non-fast-forward",
//   and one whose old or new is not a commit is "bad ref". The ancestry is
//   git's in_merge_bases: paint_down_to_common from both, by committer date,
//   until nothing left to walk is reachable from one side only, so the walk
//   is the size of the divergence, not of the history; bounded by
//   max_visits commits read.
//
// While the repository has lost packs (repo/snapshot.h) an object not held may
// be in one of them, so a command refused for want of one says so and names
// them: a commit the ancestry lacks is then "the fast-forward check needs a
// commit not held", never "non-fast-forward" or "bad ref", which would blame
// the client's history for the server's loss.
//
// The commands left, with `AddPack` first when the pack holds anything, are
// one commit, all or nothing when the client asked for atomic (then a
// command refused before it leaves the others "atomic push failure"). The
// ref's compare-and-swap is the commit's (`UpdateRef`): a stale old value is
// "failed to update ref". A commit that could not happen is "cluster could
// not confirm the update" for every command in it (design 4.4).
//
// Sans-IO: the commits the ancestry needs are asked for by `requests()` and
// answered by `supply()`, as the walk's are; whether the pack or the
// repository holds an object is the caller's Presence. One thread at a
// time; waits on nothing.

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/protocol/receive_pack.h"
#include "ilmarinen/repo/received_pack.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/repo/shard.h"
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo {

struct PushCommandLimits {
  // Commits the ancestry checks may read, all commands together.
  size_t max_visits = size_t{1} << 20;
};

// The reasons a command fails, as git's receive-pack words them.
namespace push_reason {
inline constexpr const char* unpacker_error = "unpacker error";
inline constexpr const char* missing_objects = "missing necessary objects";
inline constexpr const char* reserved = "refs/ilmarinen/ is reserved";
inline constexpr const char* delete_current = "deletion of the current branch prohibited";
inline constexpr const char* non_fast_forward = "non-fast-forward";
inline constexpr const char* bad_ref = "bad ref";
// A ref name past ref_name_max: git sets no length; the bound is a gap (0.2.0).
inline constexpr const char* ref_too_long = "ref name past this server's bound";
// Said only while packs are lost.
inline constexpr const char* history_not_held = "the fast-forward check needs a commit not held";
inline constexpr const char* past_bound = "fast-forward check past its bound";
inline constexpr const char* atomic_failure = "atomic push failure";
inline constexpr const char* atomic_failed = "atomic transaction failed";
inline constexpr const char* failed_update = "failed to update ref";
inline constexpr const char* unconfirmed = "cluster could not confirm the update";
}  // namespace push_reason

class PushCommand {
 public:
  // `head`: HEAD's target, a full ref name. `unpack_error`: the pack's
  // refusal (UnpackError's message), none when it was taken or none was
  // sent. `pack`: the pack written, none when there was none or it held no
  // object. `may_force`: the principal may force-push here. `present` says
  // what the repository and the pack hold, and outlives this. `lost`: the
  // repository's lost packs in words (Snapshot::lost_text), empty when none is.
  PushCommand(git::ObjectFormat format, RepoId repo, std::string head, protocol::PushRequest request, std::optional<std::string> unpack_error,
              std::optional<AddPack> pack, bool may_force, const Presence& present, PushCommandLimits limits = {}, std::string lost = {});
  ~PushCommand();
  PushCommand(const PushCommand&) = delete;
  PushCommand& operator=(const PushCommand&) = delete;

  // The commits to read next, each asked for once.
  std::vector<git::ObjectId> requests();
  // What the repository or the pack holds for one asked for; nothing when
  // neither does. Throws std::logic_error for one not asked for.
  void supply(const git::ObjectId& id, std::optional<Looked> looked);
  // Whether every check is done: then operations() and report() may be read.
  bool idle() const noexcept;

  // The commit to make: none when every command was refused. Throws
  // std::logic_error before idle().
  std::vector<Operation> operations() const;
  bool atomic() const noexcept;

  // The answer the client reads: report-status (v2 when asked), on
  // side-band 1 and then a flush when asked; empty when the client asked for
  // no report. `committed`: what came of operations(), none when there were
  // none. Throws std::logic_error before idle().
  std::string report(const std::optional<Committed>& committed) const;

 private:
  struct State;
  std::unique_ptr<State> _state;
};

}  // namespace ilmarinen::repo
