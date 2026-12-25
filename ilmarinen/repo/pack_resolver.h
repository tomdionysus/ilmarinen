//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The second pass over a received pack (git/pack.h has the first), as
// `git index-pack` makes it: every delta is given its id and type, its entry
// read again through the caller's reader and applied to its base. The entries
// and the objects they resolve to are tables on the spool
// (repo/pack_tables.h). Memory holds one chain of contents, and one bit for
// each delta that names its base by id.
//
// The pack is untrusted. Each entry is resolved at most once whatever it says,
// so a pack costs what its entries cost and no more. Whatever cannot be
// resolved throws git::MalformedPack.

#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack.h"
#include "ilmarinen/repo/pack_tables.h"

namespace ilmarinen::repo {

// Every object of the pack, from `entries`, sealed, into `objects`, which it
// seals. Returns the outside bases a thin pack used, sorted: what completes
// it, so none that the pack itself holds. Throws git::MalformedPack for an
// ofs-delta base that is not an entry, a base neither the pack nor `lookup`
// has, a chain past the depth limit, a delta that does not apply, and an
// object twice in the pack. What `visitor.visit`, the reader or the spool
// throws passes through. It may wait on the disk, and runs on the blocking
// executor.
std::vector<git::ObjectId> resolve_pack(const PackEntries& entries, PackObjects& objects, const git::EntryReader& reader, const git::BaseLookup& lookup,
                                        const git::PackLimits& limits, const git::ObjectVisitor& visitor = {});

// The contents of a pack already resolved, shown again to `visitor`: for a
// check that knows what it wants only once every object has its id.
void visit_pack(const PackEntries& entries, const git::EntryReader& reader, const git::BaseLookup& lookup, const git::PackLimits& limits,
                const git::ObjectVisitor& visitor);

}  // namespace ilmarinen::repo
