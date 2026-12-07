//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// What a repository advertises (design, section 4.3): the refs `ls-refs` and
// the v0 advertisement list, from its meta and its ref slots. Pure; waits on
// nothing; thread-safe.
//
// HEAD comes first, a symref to the meta's branch, with that branch's id, or
// unborn when the branch is not there. Then every ref in name order. A ref
// all of whose candidates are deletions is not there. A conflicted ref (its
// candidates hold more than one value) is never served as if it were whole:
// its name carries the candidate the cluster's order puts first, nothing when
// that is a deletion, and every candidate holding a value is listed again as
// `refs/ilmarinen/conflicts/<ref>/<n>`, n its place in that order from 1, so a
// client can fetch all of them. Candidates that agree are one value, no
// conflict. Peeled ids are the caller's: they need the tag objects read.

#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/protocol/response.h"
#include "ilmarinen/repo/records.h"

namespace ilmarinen::repo {

inline constexpr std::string_view conflicts_prefix = "refs/ilmarinen/conflicts/";

// `refs` by full name, in any order.
std::vector<protocol::LsRefsEntry> advertised_refs(const Meta& meta, const std::vector<std::pair<std::string, RefSlot>>& refs);

}  // namespace ilmarinen::repo
