//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/protocol/receive_pack.h"

#include <algorithm>

#include "ilmarinen/git/ref_name.h"

namespace ilmarinen::protocol {

namespace {

std::string capability_list(const ReceivePackCapabilities& capabilities) {
  std::string out = "report-status report-status-v2 delete-refs quiet";
  if (capabilities.atomic) out += " atomic";
  out += " ofs-delta";
  if (capabilities.push_options) out += " push-options";
  out += " side-band-64k object-format=";
  out += git::format_name(capabilities.format);
  out += " agent=";
  out += capabilities.agent;
  return out;
}

// Whether the client may use `key`: what was advertised, and agent, which
// every client sends.
bool advertised(const ReceivePackCapabilities& capabilities, const Capability& wanted) {
  const auto& key = wanted.key;
  if (key == "agent") return true;
  if (key == "object-format") return wanted.value && *wanted.value == git::format_name(capabilities.format);
  if (wanted.value) return false;
  if (key == "report-status" || key == "report-status-v2" || key == "delete-refs" || key == "quiet" || key == "ofs-delta" || key == "side-band-64k")
    return true;
  if (key == "atomic") return capabilities.atomic;
  if (key == "push-options") return capabilities.push_options;
  return false;
}

}  // namespace

std::string encode_receive_pack_advertisement(const std::vector<AdvertisedRef>& refs, const ReceivePackCapabilities& capabilities) {
  const auto caps = capability_list(capabilities);
  std::string out;
  if (refs.empty()) {
    out += encode_data(git::ObjectId::null(capabilities.format).hex() + " capabilities^{}" + std::string(1, '\0') + caps + "\n");
  } else {
    for (size_t index = 0; index < refs.size(); ++index) {
      std::string line = refs[index].id.hex() + " " + refs[index].name;
      if (index == 0) {
        line += '\0';
        line += caps;
      }
      line += '\n';
      out += encode_data(line);
    }
  }
  out += encode_flush();
  return out;
}

bool PushRequest::uses(std::string_view capability) const {
  return std::any_of(capabilities.begin(), capabilities.end(), [capability](const Capability& used) { return used.key == capability; });
}

bool PushRequest::expects_pack() const {
  return std::any_of(commands.begin(), commands.end(), [](const RefCommand& command) { return !command.is_delete(); });
}

void PushReader::command_line(std::string_view line) {
  if (line.starts_with("shallow ") && _request.commands.empty()) {
    if (_request.shallows.size() >= _limits.max_shallows) throw ProtocolError("push: too many shallow lines");
    const auto id = git::ObjectId::from_hex(_advertised.format, line.substr(8));
    if (!id) throw ProtocolError("push: a shallow line that is not an object id");
    _request.shallows.push_back(*id);
    return;
  }
  if (_request.commands.size() >= _limits.max_commands) throw ProtocolError("push: too many commands");
  std::string_view command = line;
  const auto nul = line.find('\0');
  if (nul != std::string_view::npos) {
    if (!_request.commands.empty()) throw ProtocolError("push: capabilities after the first command");
    command = line.substr(0, nul);
    auto rest = line.substr(nul + 1);
    while (!rest.empty()) {
      const auto space = rest.find(' ');
      const auto word = rest.substr(0, space);
      if (!word.empty()) {
        Capability capability;
        const auto equals = word.find('=');
        capability.key = std::string(word.substr(0, equals));
        if (equals != std::string_view::npos) capability.value = std::string(word.substr(equals + 1));
        if (!advertised(_advertised, capability)) throw ProtocolError("push: the capability " + capability.key + " was not advertised");
        _request.capabilities.push_back(std::move(capability));
      }
      if (space == std::string_view::npos) break;
      rest = rest.substr(space + 1);
    }
  }
  const size_t id_length = git::hex_size(_advertised.format);
  if (command.size() < 2 * id_length + 3 || command[id_length] != ' ' || command[2 * id_length + 1] != ' ') {
    throw ProtocolError("push: a command that is not \"<old> <new> <ref>\"");
  }
  const auto old_id = git::ObjectId::from_hex(_advertised.format, command.substr(0, id_length));
  const auto new_id = git::ObjectId::from_hex(_advertised.format, command.substr(id_length + 1, id_length));
  if (!old_id || !new_id) throw ProtocolError("push: a command whose ids are not object ids");
  const auto ref = std::string(command.substr(2 * id_length + 2));
  if (!ref.starts_with("refs/") || !git::valid_ref_name(ref)) throw ProtocolError("push: " + ref + " is not a ref name a push may write");
  if (old_id->is_null() && new_id->is_null()) throw ProtocolError("push: a command with neither an old nor a new id");
  for (const auto& earlier : _request.commands) {
    if (earlier.ref == ref) throw ProtocolError("push: " + ref + " named twice");
  }
  _request.commands.push_back({*old_id, *new_id, ref});
}

std::optional<PushRequest> PushReader::add(const Packet& packet) {
  if (_stage == Stage::done) throw ProtocolError("push: a packet after the request ended");
  if (packet.kind == PacketKind::delim || packet.kind == PacketKind::response_end) throw ProtocolError("push: a packet receive-pack does not take");
  if (packet.kind == PacketKind::flush) {
    if (_stage == Stage::commands && _request.uses("push-options") && !_request.commands.empty()) {
      _stage = Stage::options;
      return std::nullopt;
    }
    _stage = Stage::done;
    return std::move(_request);
  }
  // A line's own trailing LF is not part of it; the NUL inside the first is.
  std::string_view line(reinterpret_cast<const char*>(packet.payload.data()), packet.payload.size());
  if (line.ends_with('\n')) line.remove_suffix(1);
  if (_stage == Stage::options) {
    if (_request.push_options.size() >= _limits.max_options) throw ProtocolError("push: too many push options");
    if (line.size() > _limits.max_option_bytes) throw ProtocolError("push: a push option too long");
    _request.push_options.emplace_back(line);
    return std::nullopt;
  }
  if (line.starts_with("push-cert")) throw ProtocolError("push: push certificates are not accepted");
  command_line(line);
  return std::nullopt;
}

std::string encode_report_status(const std::optional<std::string>& unpack_error, const std::vector<RefResult>& results, bool v2) {
  std::string out = encode_data(unpack_error ? "unpack " + *unpack_error + "\n" : std::string("unpack ok\n"));
  for (const auto& result : results) {
    out += encode_data(result.error ? "ng " + result.ref + " " + *result.error + "\n" : "ok " + result.ref + "\n");
    if (!v2 || result.error) continue;
    if (result.rewritten_ref) out += encode_data("option refname " + *result.rewritten_ref + "\n");
    if (result.old_id) out += encode_data("option old-oid " + result.old_id->hex() + "\n");
    if (result.new_id) out += encode_data("option new-oid " + result.new_id->hex() + "\n");
    if (result.forced) out += encode_data("option forced-update\n");
  }
  out += encode_flush();
  return out;
}

}  // namespace ilmarinen::protocol
