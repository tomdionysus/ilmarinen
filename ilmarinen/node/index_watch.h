//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The warning that a repository's indexes are far behind its packs. A fetch
// looks in each pack the indexes leave out, so builds that go on failing make
// every fetch of it slower; the node says so before anybody has to ask why.
// Each run of maintenance and each fetch gives a look at one repository, from
// the snapshot it has loaded in any case.
//
//   behind:  past `behind_factor` times the packs the indexes may leave out
//            (repo::IndexRule::max_unnamed_packs, taken as at least 1): one
//            line, and the node degraded, never not ready
//   left:    at a later look with no more left out than the rule allows
//
// Between the two a repository stays as it was. A restart forgets them all;
// the looks after it find them again. At most `behind_most` are remembered:
// past that one line stands for all the rest, and the count is "at least"
// until none of those remembered is behind.
//
// Contract. Thread-safe: `set` and `write` are called under its lock, so in the
// order of the looks; they return at once and never look. Waits on nothing
// else.

#include <cstddef>
#include <functional>
#include <map>
#include <string>

#include "dannan/contract/thread_safety.h"
#include "dannan/status/readiness.h"
#include "ilmarinen/repo/snapshot.h"

namespace ilmarinen::node {

inline constexpr size_t behind_factor = 4;
inline constexpr size_t behind_most = 1024;

class IndexWatch {
 public:
  using Set = std::function<void(const std::string& check, dannan::status::Health health, const std::string& reason)>;
  // One warning.
  using Write = std::function<void(const std::string& text)>;

  IndexWatch(size_t max_unnamed_packs, Set set, Write write);

  // `repo` has these packs now; none for one that is not there.
  void look(const repo::RepoId& repo, repo::PacksIndexed counts);

 private:
  void tell() DANNAN_REQUIRES(_mutex);

  const size_t _rule;
  const size_t _behind_past;
  const Set _set;
  const Write _write;
  // Held across the log's write, so that the lines are in the looks' order.
  dannan::contract::IoMutex _mutex;
  std::map<repo::RepoId, repo::PacksIndexed> _behind DANNAN_GUARDED_BY(_mutex);
  // One more was behind than is remembered.
  bool _more DANNAN_GUARDED_BY(_mutex) = false;
};

}  // namespace ilmarinen::node
