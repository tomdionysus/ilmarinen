//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/directory/registers.h"

#include <utility>

namespace ilmarinen::directory {

using Deadline = std::chrono::milliseconds;
using Executor = boost::asio::any_io_executor;

void DagdaDirectoryRegisters::open(std::string name, Deadline deadline, Executor executor, Opened done) {
  _context.registers().open(std::move(name), dagda::Context::Registers::defaults(), deadline, std::move(executor), std::move(done));
}

void DagdaDirectoryRegisters::commit(const dagda::heads::SpaceId& space, std::vector<dagda::heads::RegisterOp> ops, Deadline deadline, Executor executor,
                                     Committed done) {
  _context.registers().commit(space, std::move(ops), deadline, std::move(executor), std::move(done));
}

void DagdaDirectoryRegisters::get(const dagda::heads::SpaceId& space, std::string key, Deadline deadline, Executor executor, Read done) {
  _context.registers().get(space, std::move(key), deadline, std::move(executor), std::move(done));
}

void DagdaDirectoryRegisters::get_at(const dagda::heads::SpaceId& space, dagda::heads::HeadIdentity at, std::string key, Deadline deadline, Executor executor,
                                     Read done) {
  _context.registers().get_at(space, at, std::move(key), deadline, std::move(executor), std::move(done));
}

void DagdaDirectoryRegisters::list(const dagda::heads::SpaceId& space, std::string prefix, std::optional<std::string> from, size_t most, Deadline deadline,
                                   Executor executor, Listed done) {
  _context.registers().list(space, std::move(prefix), {std::move(from)}, most, deadline, std::move(executor), std::move(done));
}

}  // namespace ilmarinen::directory
