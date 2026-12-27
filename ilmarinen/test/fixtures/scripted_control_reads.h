//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The index-read port with answers a test gives for the objects it names;
// every other object is read through the real one.

#include <map>
#include <memory>
#include <optional>
#include <utility>

#include "dannan/contract/thread_safety.h"
#include "ilmarinen/repo/control_reads.h"

namespace ilmarinen::repo::testing {

class ScriptedControlReads final : public ControlReads {
 public:
  explicit ScriptedControlReads(std::shared_ptr<ControlReads> real) : _real(std::move(real)) {}

  void answer(const dagda::store::ObjectId& id, ObjectAnswer given) {
    dannan::contract::Lock lock(_mutex);
    _given[id] = given;
  }
  // `id` is read through the real one again.
  void forget(const dagda::store::ObjectId& id) {
    dannan::contract::Lock lock(_mutex);
    _given.erase(id);
  }

  ControlRead read(const dagda::store::ObjectId& id) override {
    {
      dannan::contract::Lock lock(_mutex);
      if (const auto at = _given.find(id); at != _given.end()) return {at->second, {}};
    }
    return _real->read(id);
  }

 private:
  const std::shared_ptr<ControlReads> _real;
  dannan::contract::Mutex _mutex;
  std::map<dagda::store::ObjectId, ObjectAnswer> _given DANNAN_GUARDED_BY(_mutex);
};

}  // namespace ilmarinen::repo::testing
