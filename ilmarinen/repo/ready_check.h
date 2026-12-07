//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Whether upload-pack may stop negotiating and send the pack: git's
// ok_to_give_up (upload-pack.c), on which both protocols' "ready" rests.
//
// The client's haves that the repository holds are recorded as git's got_oid
// records them: each is the client's, and so are a have commit's parents; the
// oldest have commit's date bounds the search. git's have_obj gains each have
// not already known to be the client's, so a commit an earlier have named as
// a parent is not new to it, while a have that is no commit always is.
//
// Ready is can_all_from_reach_with_flag: some have is recorded, and every
// wanted commit (a tag peeled; a tree or blob says nothing) is the client's or
// reaches one of the client's commits through commits no older than the oldest
// have. A search past `max_visits` commits is not ready.
//
// Haves are recorded in the order the client sent them, and a check may run
// again after more: the answer only grows (more is the client's, the bound
// only gets older), so a want once found reaching the client's stays found and
// a check once ready stays ready. Protocol v0 asks after each have it does not
// hold; v2 once.
//
// Sans-IO as the walk is: the commits and tags it needs are asked for by
// `requests()` and answered by `supply()`. One thread at a time; waits on
// nothing.

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/repo/locator.h"
#include "ilmarinen/repo/walk.h"

namespace ilmarinen::repo {

class ReadyCheck {
 public:
  // `locator` outlives this; it says what the repository holds and as what.
  ReadyCheck(git::ObjectFormat format, const Locator& locator, std::vector<git::ObjectId> wants, size_t max_visits);
  ~ReadyCheck();
  ReadyCheck(const ReadyCheck&) = delete;
  ReadyCheck& operator=(const ReadyCheck&) = delete;

  // Asks for the commits among `haves`, each one the repository holds, which
  // got() needs read.
  void read(const std::vector<git::ObjectId>& haves);
  // The objects to look up next, each asked for once.
  std::vector<git::ObjectId> requests();
  // The answer for an object asked for. Throws std::logic_error for one not
  // asked for or answered twice.
  void supply(const git::ObjectId& id, std::optional<Looked> looked);
  // Whether nothing asked for is owed.
  bool idle() const noexcept;

  // git's got_oid for a have the repository holds: whether it is new to
  // have_obj. Throws std::logic_error for a commit not yet read.
  bool got(const git::ObjectId& id);
  // Whether have_obj holds anything.
  bool any() const noexcept;

  // Begins ok_to_give_up over what got() has recorded so far.
  void check();
  // The check's answer, once it has read what it needs; nothing while reads
  // are owed, or before a check begins.
  std::optional<bool> answer() const noexcept;

 private:
  struct State;
  std::unique_ptr<State> _state;
};

}  // namespace ilmarinen::repo
