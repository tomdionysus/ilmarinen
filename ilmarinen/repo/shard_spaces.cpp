//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/shard_spaces.h"

#include <utility>

namespace ilmarinen::repo {

using Deadline = std::chrono::milliseconds;
using Executor = boost::asio::any_io_executor;
using dagda::heads::HeadIdentity;
using dagda::heads::SpaceId;

void DagdaShardSpaces::open(dagda::heads::SpaceSpec spec, Deadline deadline, Executor executor, Opened done) {
  _context.heads().open(std::move(spec), deadline, std::move(executor), std::move(done));
}

void DagdaShardSpaces::caught_up(const SpaceId& space, Deadline deadline, Executor executor, CaughtUp done) {
  _context.heads().caught_up(space, dagda::heads::Freshness::fresh, deadline, std::move(executor), std::move(done));
}

void DagdaShardSpaces::converge(const SpaceId& space, Deadline deadline, Executor executor, Converged done) {
  _context.heads().read(space, dagda::HeadRead::converged, deadline, std::move(executor), std::move(done));
}

void DagdaShardSpaces::commit(const SpaceId& space, dagda::heads::MutationFactory mutation, Deadline deadline, Executor executor, Committed done) {
  _context.heads().mutate_delta(space, std::move(mutation), deadline, std::move(executor), std::move(done));
}

void DagdaShardSpaces::lookup(const dagda::heads::Tree<Entry>& tree, const SpaceId& space, std::optional<HeadIdentity> at, std::string key, Deadline deadline,
                              Executor executor, Looked done) {
  _context.heads().lookup(tree, space, at, std::move(key), deadline, std::move(executor), std::move(done));
}

void DagdaShardSpaces::list(const dagda::heads::Tree<Entry>& tree, const SpaceId& space, std::optional<HeadIdentity> at, std::string prefix,
                            std::optional<std::string> from, size_t most, Deadline deadline, Executor executor, Listed done) {
  _context.heads().list(tree, space, at, std::move(prefix), {std::move(from)}, most, deadline, std::move(executor), std::move(done));
}

}  // namespace ilmarinen::repo
