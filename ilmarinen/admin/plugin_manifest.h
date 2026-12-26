//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The Tir Admin plugin a node serves (TODO/2026-12-24-plugin-api.md, "The
// trial's wiring"): the directory `vite build --mode plugin` leaves, one ES
// module named by its content and the manifest that names it. The manifest is
// read once, at the start, and is a file from outside the process: one that
// cannot be served as it says stops the start, so a console is never sent to a
// module that is not there. Both are served under `plugin_prefix`, the base the
// build is made for (admin/vite.config.ts).

#include <filesystem>
#include <string>
#include <string_view>

#include "dannan/json/json.h"
#include "dannan/storage/file_system.h"

namespace ilmarinen::admin {

inline constexpr std::string_view plugin_prefix = "/admin/";
inline constexpr std::string_view plugin_manifest_file = "tir-admin.json";
// The contract between the console and a plugin that this node's plugin follows.
inline constexpr int64_t plugin_contract = 1;

struct PluginManifest {
  std::string version;
  // The module's path on this listener, under plugin_prefix.
  std::string entry;

  // What `/.well-known/tir-admin.json` answers: these and the contract, and no
  // field besides that the file may hold, since a node offers only what it serves.
  dannan::json::object document() const;
};

// The manifest in `directory`, checked: contract 1, a version, and an entry
// that is a file under `directory`. Waits on the device.
// Throws std::runtime_error naming the file and what is wrong with it.
PluginManifest read_plugin_manifest(dannan::storage::FileSystem& files, const std::filesystem::path& directory);

}  // namespace ilmarinen::admin
