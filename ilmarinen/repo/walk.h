//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The objects a fetch sends (design, section 4.5: "walking from the wanted
// ids, excluding what the client has"), found as git's `rev-list --objects
// <wants> --not <haves>` finds them for upload-pack (git's revision.c,
// limit_list; list-objects.c, mark_edges_uninteresting and the traversal).
//
// Commits are walked newest first by committer date. A have and every
// commit below it are uninteresting; the walk ends once every commit left
// to walk is uninteresting, a few commits past it as git does. The trees of
// the uninteresting parents of the commits sent (the edges) are uninteresting
// too, with all they hold, so an unchanged file is not sent again. Then the
// trees of the commits sent are walked, level by level, and every object not
// uninteresting and not yet listed is listed once, as the filter allows.
// Sending something the client already has is harmless; leaving out
// something it lacks is not, so every inexactness of the walk errs on the
// side of sending.
//
// The filter is partial clone's (git-rev-list(1), "--filter"): an object is
// listed only if every filter of a combine allows it. A wanted object is
// listed whatever the filter, as git lists provided objects. A gitlink
// (a submodule's commit) is not followed.
//
// A shallow fetch (Deepen) settles its new history first, as upload-pack
// does before its walk: the commits at the depth, or at the border of what
// deepen-since and deepen-not keep, become shallow, and the client's shallow
// commits passed on the way are unshallowed, their parents sent. Every
// shallow commit's parents are cut from the walk.
//
// Given the repository's reachability index (repo/reach_view.h), the walk
// reads no commit the index's commit-graph holds: its tree, parents and
// commit time come from the graph (design, section 4.5). A commit the index
// lacks, one with a parent outside it, or one whose time the graph clamped
// is read as without one, so the walk lists the same either way. Commits it
// does read are read a generation at a time: while one commit's parents are
// owed, the parents of every commit queued are asked with them, up to
// `WalkLimits::batch`, so a round trip covers the whole frontier.
//
// The walk reads nothing itself: it is sans-IO, so it waits on nothing and
// is tested without a store. Its caller asks `requests()` which objects to
// look up, looks them up however it reads (the multi-pack index, then the
// packs' bytes in Dagda), and answers each with `supply()`; the walk is
// finished when it asks for nothing more. One thread at a time.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/object_id.h"
#include "ilmarinen/protocol/v2.h"

namespace ilmarinen::repo {

class ReachView;

// A fetch the walk cannot answer: a wanted object, or one a wanted object
// reaches, that the repository lacks or that is not what its referrer says,
// or a walk past its bound. The message names the id, never the content.
class WalkError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// One object as the store has it. `content` is a commit's, tree's or tag's
// content; a blob's is never asked for, so it may be left empty.
struct Looked {
  git::ObjectType type;
  uint64_t size = 0;
  std::vector<uint8_t> content;
};

// One object to send.
struct Listed {
  git::ObjectId id;
  git::ObjectType type;
  friend bool operator==(const Listed&, const Listed&) = default;
};

// A shallow fetch (gitprotocol-v2, "fetch"; git's upload-pack.c, deepen and
// deepen_by_rev_list; shallow.c). At most one of `depth` and since/not, as
// the parser holds.
struct Deepen {
  // The client's shallow commits ("shallow"): their parents are cut from
  // the walk unless the fetch deepens past them.
  std::vector<git::ObjectId> shallows;
  // "deepen": the wanted commits are depth 1; commits at `depth` are the
  // new shallow ones. protocol::infinite_depth unshallows every client
  // shallow commit and cuts nothing.
  std::optional<uint32_t> depth;
  // "deepen-relative": `depth` counted from the client's shallow commits.
  bool relative = false;
  // "deepen-since": commits older than this (committer seconds) are cut.
  std::optional<int64_t> since;
  // "deepen-not", its refs resolved by the caller: what they reach is cut.
  std::vector<git::ObjectId> not_tips;

  bool deepens() const noexcept { return depth || since || !not_tips.empty(); }
};

// The haves of a walk to come later (Walk's second constructor). Made only
// explicitly, so that `{}` for the haves stays an empty list.
struct HavesLater {
  explicit constexpr HavesLater(int) {}
};
inline constexpr HavesLater haves_later{0};

struct WalkLimits {
  // Objects the walk may know of, listed or not: its memory's bound.
  size_t max_objects = size_t{1} << 24;
  // Commits asked ahead in one round trip, beyond the one being walked.
  size_t batch = 256;
};

class Walk {
 public:
  // `graph`, the repository's reachability index or null, answers the
  // commits it holds. Throws WalkError for an id of another format than
  // `format`.
  Walk(git::ObjectFormat format, std::vector<git::ObjectId> wants, std::vector<git::ObjectId> haves, std::vector<protocol::Filter> filter = {},
       WalkLimits limits = {}, Deepen deepen = {}, std::shared_ptr<const ReachView> graph = nullptr);
  // A walk whose haves are given later, by `give_haves()`: protocol v0
  // answers a shallow fetch before it negotiates (git's upload-pack.c,
  // receive_needs then get_common_commits), so the walk settles its shallow
  // answer first and asks for nothing more until it has them.
  Walk(git::ObjectFormat format, std::vector<git::ObjectId> wants, HavesLater, std::vector<protocol::Filter> filter = {}, WalkLimits limits = {},
       Deepen deepen = {}, std::shared_ptr<const ReachView> graph = nullptr);
  ~Walk();
  Walk(const Walk&) = delete;
  Walk& operator=(const Walk&) = delete;

  // The objects to look up next, each asked for once in the walk; empty
  // once the walk is finished, or while answers it asked for are owed.
  std::vector<git::ObjectId> requests();
  // The answer for an object asked for: what the store holds, or nothing
  // when it holds no such object. Throws WalkError as the class says, and
  // std::logic_error for an id not asked for or answered twice.
  void supply(const git::ObjectId& id, std::optional<Looked> looked);

  // Whether the shallow answer is final: `shallow()` and `unshallow()` are
  // complete, and a walk whose haves come later waits for them.
  bool settled() const noexcept;
  // The haves of a walk built with `haves_later`, once it is settled. Throws
  // WalkError for an id of another format, std::logic_error before it is
  // settled, for a walk given its haves already, or a second time.
  void give_haves(std::vector<git::ObjectId> haves);

  // Whether nothing more is asked for nor owed.
  bool finished() const noexcept;
  // The objects to send: commits newest first, then tags, trees and blobs
  // level by level. Complete once finished.
  const std::vector<Listed>& listed() const noexcept;
  // The objects found to send so far, for progress: the commits walked,
  // then the commits, tags, trees and blobs listed as each level is read.
  // It may fall once, when commits walked turn out to be the client's;
  // once finished it is listed().size().
  uint64_t found() const noexcept;
  // The haves the repository holds, in the order given: what a negotiation
  // acknowledges.
  const std::vector<git::ObjectId>& common() const noexcept;
  // A shallow fetch's answer (its "shallow-info" section), once finished:
  // the commits the client is now shallow at that it was not, and the
  // client's shallow commits it is no longer shallow at.
  const std::vector<git::ObjectId>& shallow() const noexcept;
  const std::vector<git::ObjectId>& unshallow() const noexcept;
  // Whether the walk found the client to hold an object: a have, what it
  // reached below one, what an edge's tree holds. A thin pack may send a
  // delta on such a base. Meaningful once finished.
  bool client_has(const git::ObjectId& id) const noexcept;

 private:
  void start(git::ObjectFormat format, std::vector<git::ObjectId> wants, std::vector<git::ObjectId> haves, std::vector<protocol::Filter> filter,
             WalkLimits limits, Deepen deepen, std::shared_ptr<const ReachView> graph);

  struct State;
  std::unique_ptr<State> _state;
};

}  // namespace ilmarinen::repo
