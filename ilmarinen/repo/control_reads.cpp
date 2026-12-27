//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/control_reads.h"

namespace ilmarinen::repo {

const char* answer_text(ObjectAnswer answer) noexcept {
  switch (answer) {
    case ObjectAnswer::found:
      return "found";
    case ObjectAnswer::unreachable:
      return "not found on any node this one can reach";
    case ObjectAnswer::not_found:
      return "held by no node";
    case ObjectAnswer::gone:
      return "lost: every copy of it is gone";
    case ObjectAnswer::unfinished:
      return "not read";
  }
  return "unknown";
}

ControlRead DagdaControlReads::read(const dagda::store::ObjectId& id) {
  auto& control = _context.control();
  auto bytes = control.get(id);
  if (!bytes && control.ensure_local(id)) bytes = control.get(id);
  if (!bytes) return {ObjectAnswer::unreachable, std::nullopt};
  return {ObjectAnswer::found, std::vector<uint8_t>(bytes->begin(), bytes->end())};
}

}  // namespace ilmarinen::repo
