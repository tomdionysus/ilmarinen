//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The register calls the directory makes, as a port: the directory's space is
// Dagda's, outside this process, so the directory is handed what reaches it.
// DagdaDirectoryRegisters is the store's, made in the composition root; the
// tests put a recorder in front of it.
//
// Contract. Every call is Dagda's of the same name (dagda/context.h,
// Context::Registers) and keeps its promises: it takes a positive deadline,
// which runs from the call, and completes exactly once on `executor`, never
// inline. Thread-safe.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "dagda/context.h"
#include "dannan/sched/work.h"

namespace ilmarinen::directory {

class DirectoryRegisters {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  using Opened = std::function<void(dagda::SpaceOpened)>;
  using Committed = std::function<void(dagda::RegisterEvidence)>;
  using Read = std::function<void(dagda::RegisterRead)>;
  using Listed = std::function<void(dagda::RegisterList)>;

  virtual ~DirectoryRegisters() = default;

  // Opens or joins the space `name`, stamped by the node's clock.
  virtual void open(std::string name, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Opened done) = 0;
  virtual void commit(const dagda::heads::SpaceId& space, std::vector<dagda::heads::RegisterOp> ops, std::chrono::milliseconds deadline,
                      boost::asio::any_io_executor executor, Committed done) = 0;
  // At the space's current view, and at a head a read named.
  virtual void get(const dagda::heads::SpaceId& space, std::string key, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                   Read done) = 0;
  virtual void get_at(const dagda::heads::SpaceId& space, dagda::heads::HeadIdentity at, std::string key, std::chrono::milliseconds deadline,
                      boost::asio::any_io_executor executor, Read done) = 0;
  // The registers under `prefix` after `from`, at most `most`.
  virtual void list(const dagda::heads::SpaceId& space, std::string prefix, std::optional<std::string> from, size_t most, std::chrono::milliseconds deadline,
                    boost::asio::any_io_executor executor, Listed done) = 0;
};

// The store's own. The context outlives it.
class DagdaDirectoryRegisters final : public DirectoryRegisters {
 public:
  explicit DagdaDirectoryRegisters(dagda::Context& context) : _context(context) {}

  void open(std::string name, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Opened done) override;
  void commit(const dagda::heads::SpaceId& space, std::vector<dagda::heads::RegisterOp> ops, std::chrono::milliseconds deadline,
              boost::asio::any_io_executor executor, Committed done) override;
  void get(const dagda::heads::SpaceId& space, std::string key, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Read done) override;
  void get_at(const dagda::heads::SpaceId& space, dagda::heads::HeadIdentity at, std::string key, std::chrono::milliseconds deadline,
              boost::asio::any_io_executor executor, Read done) override;
  void list(const dagda::heads::SpaceId& space, std::string prefix, std::optional<std::string> from, size_t most, std::chrono::milliseconds deadline,
            boost::asio::any_io_executor executor, Listed done) override;

 private:
  dagda::Context& _context;
};

}  // namespace ilmarinen::directory
