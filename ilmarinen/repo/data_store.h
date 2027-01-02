//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The DATA objects of Dagda's store, as the pack store uses them: a pack's
// pieces written under their SHA-256 and read back, on this node or from a
// peer. A port, so that a test can hold a read's answer and end it as it
// chooses without reaching into Dagda.
//
// Contract. Each call returns at once and completes on `executor` with what
// it came to, never inline (the executor rule); every call has the deadline
// it is given, which replaces the options' own. A deadline that is not
// positive is refused with std::invalid_argument, as Dagda's Objects refuse
// it, never read as Dagda's "none of its own"; bytes larger than an extent
// throw std::runtime_error. Waits as Dagda's Objects declare: both devices,
// the network and locks. Thread-safe.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <stdexcept>

#include "dagda/context.h"

namespace ilmarinen::repo {

class DataStore {
 public:
  using WriteDone = std::function<void(dagda::store::WriteEvidence)>;
  using ReadDone = std::function<void(dagda::store::ReadResult)>;

  virtual ~DataStore() = default;
  // Written under the SHA-256 of `data`, to options.ack_level.
  virtual void write(dagda::store::Bytes data, dagda::store::WriteOptions options, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                     WriteDone done) = 0;
  // The object `id` names: here, the cache, then the peers that hold it.
  virtual void read(const dagda::store::ObjectId& id, dagda::store::ReadOptions options, std::chrono::milliseconds deadline,
                    boost::asio::any_io_executor executor, ReadDone done) = 0;
};

// Over Dagda's Objects. `context` outlives it, and it outlives every call's
// completion.
class DagdaDataStore final : public DataStore {
 public:
  explicit DagdaDataStore(dagda::Context& context) : _context(context) {}
  void write(dagda::store::Bytes data, dagda::store::WriteOptions options, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
             WriteDone done) override {
    if (deadline <= std::chrono::milliseconds::zero()) throw std::invalid_argument("data store: a write's deadline that is not positive");
    _context.objects().write(std::move(data), options, deadline, std::move(executor), std::move(done));
  }
  void read(const dagda::store::ObjectId& id, dagda::store::ReadOptions options, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
            ReadDone done) override {
    if (deadline <= std::chrono::milliseconds::zero()) throw std::invalid_argument("data store: a read's deadline that is not positive");
    _context.objects().read(id, options, deadline, std::move(executor), std::move(done));
  }

 private:
  dagda::Context& _context;
};

}  // namespace ilmarinen::repo
