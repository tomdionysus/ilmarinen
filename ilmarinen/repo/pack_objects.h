//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The object calls a pack store makes of the store, as a port: a pack's piece
// written and read, and an index put and offered. A write says what it
// reached; whether that is enough is the caller's to decide.
//
// Contract. write_piece() and read_piece() answer once, on the executor
// passed, never inline, by the deadline or a little after; either may throw
// before it starts, and then does not answer. A read ends early, `unfinished`,
// once `cancelled` is set; none, it cannot be cancelled. put_index() blocks its caller's
// thread, bounded by the store itself, and throws only where the store does.
// Thread-safe.

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "dagda/context.h"
#include "ilmarinen/repo/control_reads.h"

namespace ilmarinen::repo {

// Where a piece is to be held before its write answers.
enum class HeldOn : uint8_t {
  // One node's disk, this one's where it can; the other copies are owed.
  one_node,
  // As many as the store seeks for it.
  spread,
};

struct PieceWritten {
  // False: it could not be done, or was cut short, and `why` says so where the
  // counts do not.
  bool written = false;
  dagda::store::ObjectId id{};
  // The copies sought, and those durably held when it answered.
  size_t sought = 0;
  size_t reached = 0;
  std::string why;
};

struct PieceRead {
  ObjectAnswer answer = ObjectAnswer::unfinished;
  // Set when `found`; otherwise `why` says what ended the read.
  std::vector<uint8_t> bytes;
  std::string why;
};

struct IndexPut {
  // This node's store took it; `held_by` nodes hold it, this one counted.
  bool put = false;
  size_t held_by = 0;
};

class PackObjects {
 public:
  virtual ~PackObjects() = default;
  virtual void write_piece(std::vector<uint8_t> bytes, HeldOn held, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                           std::function<void(PieceWritten)> done) = 0;
  virtual void read_piece(const dagda::store::ObjectId& id, std::chrono::milliseconds deadline, std::shared_ptr<std::atomic_bool> cancelled,
                          boost::asio::any_io_executor executor, std::function<void(PieceRead)> done) = 0;
  virtual IndexPut put_index(const dagda::store::ObjectId& id, const std::vector<uint8_t>& bytes) = 0;
};

// Over Dagda's DATA objects and its control store. Its not_found is of the
// nodes it reached, so a read never answers `not_found` or `gone`. `context`
// outlives it and every call.
class DagdaPackObjects final : public PackObjects {
 public:
  explicit DagdaPackObjects(dagda::Context& context) : _context(context) {}
  void write_piece(std::vector<uint8_t> bytes, HeldOn held, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                   std::function<void(PieceWritten)> done) override;
  void read_piece(const dagda::store::ObjectId& id, std::chrono::milliseconds deadline, std::shared_ptr<std::atomic_bool> cancelled,
                  boost::asio::any_io_executor executor, std::function<void(PieceRead)> done) override;
  IndexPut put_index(const dagda::store::ObjectId& id, const std::vector<uint8_t>& bytes) override;

 private:
  dagda::Context& _context;
};

}  // namespace ilmarinen::repo
