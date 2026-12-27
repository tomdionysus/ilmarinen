//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// What the store says of an object asked for, and the reading of a CONTROL
// object as a port, so that "out of reach" is never taken for "lost": the
// first is waited out, the second is made again or named as missing.
//
// Contract. read() blocks its caller's thread, bounded by the store itself,
// and throws only where the store does. Thread-safe.

#include <cstdint>
#include <optional>
#include <vector>

#include "dagda/context.h"

namespace ilmarinen::repo {

enum class ObjectAnswer : uint8_t {
  // Read, whatever its bytes then prove to be.
  found,
  // Not on this node or any it reached; a node out of reach may hold it.
  unreachable,
  // Every node that could hold it was asked, and none does.
  not_found,
  // Named, and known to be lost for good.
  gone,
  // No answer: past its deadline, cancelled, or the read failed.
  unfinished,
};

// Whether the object is known to be lost, rather than only not read.
constexpr bool is_lost(ObjectAnswer answer) noexcept { return answer == ObjectAnswer::not_found || answer == ObjectAnswer::gone; }

// What Dagda's ensure_local says: here, or supplied by no node it reached.
constexpr ObjectAnswer answer_of_local(bool here) noexcept { return here ? ObjectAnswer::found : ObjectAnswer::unreachable; }

// The words for an answer other than `found`.
const char* answer_text(ObjectAnswer answer) noexcept;

struct ControlRead {
  ObjectAnswer answer = ObjectAnswer::unfinished;
  // Set when `found`.
  std::optional<std::vector<uint8_t>> bytes;
};

class ControlReads {
 public:
  virtual ~ControlReads() = default;
  // From this node's control store, else brought to it from a peer.
  virtual ControlRead read(const dagda::store::ObjectId& id) = 0;
};

// Over Dagda. Its call says only that no node it reached supplied the object,
// so this never answers `not_found` or `gone`. `context` outlives it.
class DagdaControlReads final : public ControlReads {
 public:
  explicit DagdaControlReads(dagda::Context& context) : _context(context) {}
  ControlRead read(const dagda::store::ObjectId& id) override;

 private:
  dagda::Context& _context;
};

}  // namespace ilmarinen::repo
