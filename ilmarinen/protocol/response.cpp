//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/protocol/response.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <string_view>
#include <vector>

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

namespace {

// Whether a name begins with one of `prefixes`: one search a name, however
// many there are. Kept sorted and with none that begins with another, so only
// the greatest not past a name can begin it.
class Prefixes {
 public:
  explicit Prefixes(const std::vector<std::string>& prefixes) {
    std::vector<std::string_view> sorted(prefixes.begin(), prefixes.end());
    std::sort(sorted.begin(), sorted.end());
    for (const auto prefix : sorted)
      if (_kept.empty() || !prefix.starts_with(_kept.back())) _kept.push_back(prefix);
  }

  bool begin(std::string_view name) const {
    const auto past = std::upper_bound(_kept.begin(), _kept.end(), name);
    return past != _kept.begin() && name.starts_with(*std::prev(past));
  }

 private:
  std::vector<std::string_view> _kept;
};

}  // namespace

std::string encode_ls_refs(const std::vector<LsRefsEntry>& entries, const LsRefsArguments& arguments) {
  std::string out;
  const Prefixes prefixes(arguments.prefixes);
  for (const auto& entry : entries) {
    if (!arguments.prefixes.empty() && !prefixes.begin(entry.name)) continue;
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

std::string encode_v0_advertisement(const std::vector<LsRefsEntry>& entries, const V0Capabilities& capabilities, bool version_1) {
  std::string caps = "thin-pack side-band-64k ofs-delta shallow deepen-since deepen-not deepen-relative no-progress include-tag multi_ack_detailed";
  if (capabilities.stateless) caps += " no-done";
  for (const auto& entry : entries)
    if (entry.name == "HEAD" && entry.id && entry.symref_target) caps += " symref=HEAD:" + *entry.symref_target;
  caps += " object-format=" + std::string(git::format_name(capabilities.format)) + " filter agent=" + capabilities.agent;
  std::string out;
  if (version_1) out += encode_data("version 1\n");
  bool first = true;
  for (const auto& entry : entries) {
    if (!entry.id) continue;
    std::string line = entry.id->hex() + " " + entry.name;
    if (first) line += std::string(1, '\0') + caps;
    first = false;
    out += encode_data(line + "\n");
    if (entry.peeled) out += encode_data(entry.peeled->hex() + " " + entry.name + "^{}\n");
  }
  if (first) out += encode_data(git::ObjectId::null(capabilities.format).hex() + " capabilities^{}" + std::string(1, '\0') + caps + "\n");
  out += encode_flush();
  return out;
}

namespace {

std::string acknowledgment_lines(const Acknowledgments& acknowledgments) {
  std::string out = encode_data("acknowledgments\n");
  if (acknowledgments.common.empty()) {
    out += encode_data("NAK\n");
  } else {
    for (const auto& id : acknowledgments.common) out += encode_data("ACK " + id.hex() + "\n");
  }
  if (acknowledgments.ready) out += encode_data("ready\n");
  return out;
}

}  // namespace

std::string encode_fetch_negotiation(const Acknowledgments& acknowledgments) {
  if (acknowledgments.ready) throw std::invalid_argument("fetch: a ready negotiation sends a pack");
  return acknowledgment_lines(acknowledgments) + encode_flush();
}

std::string encode_fetch_pack_head(const std::optional<Acknowledgments>& acknowledgments, const std::optional<ShallowInfo>& shallow,
                                   const std::vector<WantedRef>& wanted_refs) {
  std::string out;
  if (acknowledgments) {
    if (!acknowledgments->ready) throw std::invalid_argument("fetch: a pack after acknowledgments that are not ready");
    out += acknowledgment_lines(*acknowledgments) + encode_delim();
  }
  if (shallow) {
    out += encode_data("shallow-info\n");
    for (const auto& id : shallow->shallow) out += encode_data("shallow " + id.hex() + "\n");
    for (const auto& id : shallow->unshallow) out += encode_data("unshallow " + id.hex() + "\n");
    out += encode_delim();
  }
  if (!wanted_refs.empty()) {
    out += encode_data("wanted-refs\n");
    for (const auto& ref : wanted_refs) out += encode_data(ref.id.hex() + " " + ref.name + "\n");
    out += encode_delim();
  }
  out += encode_data("packfile\n");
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
