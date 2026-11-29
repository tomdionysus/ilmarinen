//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/protocol/response.h"

#include <algorithm>

namespace ilmarinen::protocol {

std::string encode_v2_advertisement(const V2Capabilities& capabilities) {
  std::string out = encode_data("version 2\n");
  out += encode_data("agent=" + capabilities.agent + "\n");
  out += encode_data("ls-refs=unborn\n");
  out += encode_data("fetch=shallow wait-for-done filter\n");
  out += encode_data("server-option\n");
  out += encode_data("object-format=" + std::string(git::format_name(capabilities.format)) + "\n");
  out += encode_flush();
  return out;
}

std::string encode_ls_refs(const std::vector<LsRefsEntry>& entries, const LsRefsArguments& arguments) {
  std::string out;
  for (const auto& entry : entries) {
    if (!arguments.prefixes.empty() &&
        std::none_of(arguments.prefixes.begin(), arguments.prefixes.end(), [&entry](const std::string& prefix) { return entry.name.starts_with(prefix); })) {
      continue;
    }
    std::string line;
    if (entry.id) {
      line = entry.id->hex() + " " + entry.name;
    } else {
      if (!arguments.unborn) continue;
      line = "unborn " + entry.name;
    }
    if (arguments.symrefs && entry.symref_target) line += " symref-target:" + *entry.symref_target;
    if (arguments.peel && entry.peeled && entry.id) line += " peeled:" + entry.peeled->hex();
    line += '\n';
    out += encode_data(line);
  }
  out += encode_flush();
  return out;
}

std::string encode_sideband(Band band, std::span<const uint8_t> bytes) {
  std::string out;
  while (!bytes.empty()) {
    const size_t take = std::min(bytes.size(), max_sideband_payload);
    std::string payload(1, static_cast<char>(band));
    payload.append(reinterpret_cast<const char*>(bytes.data()), take);
    out += encode_data(payload);
    bytes = bytes.subspan(take);
  }
  return out;
}

}  // namespace ilmarinen::protocol
