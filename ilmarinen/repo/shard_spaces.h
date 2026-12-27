//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The head space calls the repositories make on their shards, as a port: the
// shard spaces are Dagda's, outside this process, so Repositories is handed
// what reaches them. DagdaShardSpaces is the store's, made in the composition
// root; the tests put a recorder in front of it.
//
// Contract. Every call is Dagda's (dagda/context.h, Context::Heads) and keeps
// its promises: it takes a positive deadline, which runs from the call, and
// completes exactly once on `executor`, never inline. A `tree` is the one the
// space was opened with and outlives the call. Thread-safe.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <optional>
#include <string>

#include "dagda/context.h"
#include "dannan/sched/work.h"
#include "ilmarinen/repo/shard.h"

namespace ilmarinen::repo {

class ShardSpaces {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  using Opened = std::function<void(dagda::SpaceOpened)>;
  using CaughtUp = std::function<void(dagda::CaughtUp)>;
  using Converged = std::function<void(dagda::HeadReadEvidence)>;
  using Committed = std::function<void(dagda::MutationEvidence)>;
  using Looked = std::function<void(dagda::HeadLookup<Entry>)>;
  using Listed = std::function<void(dagda::HeadListing<Entry>)>;

  virtual ~ShardSpaces() = default;

  // Opens or joins the space `spec` describes.
  virtual void open(dagda::heads::SpaceSpec spec, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Opened done) = 0;
  // Whether this node is caught up with its peers in the space, asked fresh.
  virtual void caught_up(const dagda::heads::SpaceId& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, CaughtUp done) = 0;
  // A converged read: the heads of the peers it can reach are taken.
  virtual void converge(const dagda::heads::SpaceId& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Converged done) = 0;
  // One commit of the change `mutation` declares.
  virtual void commit(const dagda::heads::SpaceId& space, dagda::heads::MutationFactory mutation, std::chrono::milliseconds deadline,
                      boost::asio::any_io_executor executor, Committed done) = 0;
  // One key, and the keys under `prefix` after `from`, at most `most`: at the
  // space's current view, or at the head `at` names.
  virtual void lookup(const dagda::heads::Tree<Entry>& tree, const dagda::heads::SpaceId& space, std::optional<dagda::heads::HeadIdentity> at, std::string key,
                      std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Looked done) = 0;
  virtual void list(const dagda::heads::Tree<Entry>& tree, const dagda::heads::SpaceId& space, std::optional<dagda::heads::HeadIdentity> at, std::string prefix,
                    std::optional<std::string> from, size_t most, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Listed done) = 0;
};

// The store's own. The context outlives it.
class DagdaShardSpaces final : public ShardSpaces {
 public:
  explicit DagdaShardSpaces(dagda::Context& context) : _context(context) {}

  void open(dagda::heads::SpaceSpec spec, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Opened done) override;
  void caught_up(const dagda::heads::SpaceId& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, CaughtUp done) override;
  void converge(const dagda::heads::SpaceId& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Converged done) override;
  void commit(const dagda::heads::SpaceId& space, dagda::heads::MutationFactory mutation, std::chrono::milliseconds deadline,
              boost::asio::any_io_executor executor, Committed done) override;
  void lookup(const dagda::heads::Tree<Entry>& tree, const dagda::heads::SpaceId& space, std::optional<dagda::heads::HeadIdentity> at, std::string key,
              std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Looked done) override;
  void list(const dagda::heads::Tree<Entry>& tree, const dagda::heads::SpaceId& space, std::optional<dagda::heads::HeadIdentity> at, std::string prefix,
            std::optional<std::string> from, size_t most, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Listed done) override;

 private:
  dagda::Context& _context;
};

}  // namespace ilmarinen::repo
