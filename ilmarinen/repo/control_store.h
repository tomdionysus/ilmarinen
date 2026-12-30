//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The CONTROL objects of Dagda's store, as the pack store uses them: put on
// this node, offered to every other, read here or brought here from a peer.
// A port, so that a test can stand between a call and its answer (a put that
// lands as the push's deadline passes) without reaching into Dagda.
//
// Contract. Each call blocks its caller's thread, bounded by the store
// itself, and throws only where the store does. Thread-safe.

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "dagda/context.h"

namespace ilmarinen::repo {

class ControlStore {
 public:
  virtual ~ControlStore() = default;
  // Kept on this node; false when its control store did not take it.
  virtual bool put(const dagda::store::ObjectId& id, std::span<const uint8_t> data) = 0;
  // Offered to every node that lacks them; what it does not reach is owed
  // (Dagda's Control::offer).
  virtual dagda::store::ControlOffer offer(const std::vector<dagda::store::ObjectId>& ids) = 0;
  // Held here, or nothing.
  virtual std::optional<dagda::store::Bytes> get(const dagda::store::ObjectId& id) = 0;
  // Brought here from a peer; true when it is held here after.
  virtual bool ensure_local(const dagda::store::ObjectId& id) = 0;
};

// Over Dagda's Control. `context` outlives it.
class DagdaControlStore final : public ControlStore {
 public:
  explicit DagdaControlStore(dagda::Context& context) : _context(context) {}
  bool put(const dagda::store::ObjectId& id, std::span<const uint8_t> data) override { return _context.control().put(id, data); }
  dagda::store::ControlOffer offer(const std::vector<dagda::store::ObjectId>& ids) override { return _context.control().offer(ids); }
  std::optional<dagda::store::Bytes> get(const dagda::store::ObjectId& id) override { return _context.control().get(id); }
  bool ensure_local(const dagda::store::ObjectId& id) override { return _context.control().ensure_local(id); }

 private:
  dagda::Context& _context;
};

}  // namespace ilmarinen::repo
