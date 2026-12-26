//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/admin/plugin_manifest.h"

#include <stdexcept>
#include <utility>

namespace ilmarinen::admin {

namespace json = dannan::json;

namespace {

// Whether `path` names a file under a directory and nothing else: no empty,
// "." or ".." segment, and no byte a URL would read as more than a path.
bool plain_path(std::string_view path) {
  for (const char c : path)
    if (static_cast<unsigned char>(c) <= ' ' || static_cast<unsigned char>(c) >= 0x7f || c == '%' || c == '?' || c == '#' || c == '\\') return false;
  while (true) {
    const auto slash = path.find('/');
    const auto segment = path.substr(0, slash);
    if (segment.empty() || segment == "." || segment == "..") return false;
    if (slash == std::string_view::npos) return true;
    path.remove_prefix(slash + 1);
  }
}

std::string text_of(const json::object& from, std::string_view name) {
  const auto* const found = from.if_contains(name);
  return found && found->is_string() ? std::string(found->get_string()) : std::string();
}

}  // namespace

json::object PluginManifest::document() const { return {{"contract", plugin_contract}, {"version", version}, {"entry", entry}}; }

PluginManifest read_plugin_manifest(dannan::storage::FileSystem& files, const std::filesystem::path& directory) {
  const auto path = directory / plugin_manifest_file;
  const auto refuse = [&](const std::string& what) { return std::runtime_error(path.string() + ": " + what); };
  const auto bytes = read_whole(files, path);
  if (!bytes) throw std::runtime_error(describe(bytes.error()));
  std::string why;
  const auto read = json::parse(bytes.value(), &why);
  if (!read) throw refuse("not JSON: " + why);
  if (!read->is_object()) throw refuse("not a JSON object");
  const auto& object = read->get_object();
  const auto* const contract = object.if_contains("contract");
  if (!contract || !contract->is_int64() || contract->get_int64() != plugin_contract)
    throw refuse("not a manifest of contract " + std::to_string(plugin_contract) + ", the one this node serves");
  PluginManifest out;
  out.version = text_of(object, "version");
  if (out.version.empty()) throw refuse("it gives no version");
  out.entry = text_of(object, "entry");
  if (!out.entry.starts_with(plugin_prefix) || !plain_path(std::string_view(out.entry).substr(plugin_prefix.size())))
    throw refuse("its entry is not the path of a file under " + std::string(plugin_prefix));
  const auto module = directory / out.entry.substr(plugin_prefix.size());
  const auto there = files.stat(module);
  if (!there) throw refuse("its entry is not there: " + describe(there.error()));
  if (there.value().type != dannan::storage::EntryType::file) throw refuse("its entry is not a file: " + module.string());
  return out;
}

}  // namespace ilmarinen::admin
