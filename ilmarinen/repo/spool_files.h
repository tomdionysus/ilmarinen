//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The spool's real adapter: files on the node's disk, written
// through the standard streams, read by offset, and listed and removed through
// std::filesystem. Only the composition root names it; it holds
// no state, so it is thread-safe.

#include "ilmarinen/repo/spool.h"

namespace ilmarinen::repo {

class FileSpool final : public Spool {
 public:
  std::unique_ptr<SpoolFile> create(const std::filesystem::path& path) override;
  std::unique_ptr<SpoolInput> open(const std::filesystem::path& path) override;
  void remove(const std::filesystem::path& path) noexcept override;
  std::vector<std::string> names(const std::filesystem::path& directory) override;
  uint64_t space(const std::filesystem::path& directory) override;
};

}  // namespace ilmarinen::repo
