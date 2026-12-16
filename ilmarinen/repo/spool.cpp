//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/spool.h"

#include <exception>
#include <set>

namespace ilmarinen::repo {

namespace {

// The names a push (repo/push.cpp) and an LFS upload (repo/lfs_store.cpp)
// draw for their spool files.
bool a_request_spool(const std::string& name) { return name.starts_with("push-") || name.starts_with("lfs-"); }

}  // namespace

SpoolSwept sweep_request_spools(Spool& files, const std::filesystem::path& directory) {
  SpoolSwept out;
  try {
    std::set<std::string> leftover;
    for (const auto& name : files.names(directory))
      if (a_request_spool(name)) leftover.insert(name);
    for (const auto& name : leftover) files.remove(directory / name);
    // What the disk still holds is what it would not remove.
    for (const auto& name : files.names(directory))
      if (leftover.count(name)) ++out.left;
    out.removed = leftover.size() - out.left;
    out.finished = true;
  } catch (const std::exception& error) {
    out.why = std::string("the spool directory could not be swept: ") + error.what();
  }
  return out;
}

}  // namespace ilmarinen::repo
