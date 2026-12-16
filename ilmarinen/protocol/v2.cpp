//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/protocol/v2.h"

#include <limits>
#include <utility>

#include "ilmarinen/git/ref_name.h"

namespace ilmarinen::protocol {

namespace {

constexpr std::string_view ref_prefix = "ref-prefix ";

// An argument's value after "<key> ", or nothing when the argument is not that key.
std::optional<std::string_view> value_of(std::string_view argument, std::string_view key) {
  if (argument.size() <= key.size() || !argument.starts_with(key) || argument[key.size()] != ' ') return std::nullopt;
  return argument.substr(key.size() + 1);
}

// A decimal number of at most `max`, with no sign and no leading zero but "0".
std::optional<uint64_t> number(std::string_view text, uint64_t max) {
  if (text.empty() || (text.size() > 1 && text[0] == '0')) return std::nullopt;
  uint64_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return std::nullopt;
    const auto digit = static_cast<uint64_t>(c - '0');
    if (value > (max - digit) / 10) return std::nullopt;
    value = value * 10 + digit;
  }
  return value;
}

git::ObjectId id_argument(git::ObjectFormat format, std::string_view text, const char* what) {
  const auto id = git::ObjectId::from_hex(format, text);
  if (!id) throw ProtocolError(std::string("fetch: ") + what + " is not an object id of " + std::string(git::format_name(format)));
  return *id;
}

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

std::string percent_decode(std::string_view text) {
  std::string out;
  for (size_t at = 0; at < text.size(); ++at) {
    if (text[at] != '%') {
      out += text[at];
      continue;
    }
    if (at + 2 >= text.size()) throw ProtocolError("filter: a percent escape cut off");
    const int high = hex_digit(text[at + 1]);
    const int low = hex_digit(text[at + 2]);
    if (high < 0 || low < 0) throw ProtocolError("filter: a percent escape that is not hex");
    out += static_cast<char>(high * 16 + low);
    at += 2;
  }
  return out;
}

Filter one_filter(std::string_view spec) {
  Filter filter;
  if (spec == "blob:none") return filter;
  if (spec.starts_with("blob:limit=")) {
    auto text = spec.substr(11);
    uint64_t scale = 1;
    if (!text.empty()) {
      switch (text.back()) {
        case 'k':
        case 'K':
          scale = uint64_t{1} << 10;
          break;
        case 'm':
        case 'M':
          scale = uint64_t{1} << 20;
          break;
        case 'g':
        case 'G':
          scale = uint64_t{1} << 30;
          break;
        default:
          break;
      }
      if (scale != 1) text.remove_suffix(1);
    }
    const auto value = number(text, std::numeric_limits<uint64_t>::max() / scale);
    if (!value) throw ProtocolError("filter: blob:limit needs a size, with k, m or g");
    filter.kind = Filter::Kind::blob_limit;
    filter.value = *value * scale;
    return filter;
  }
  if (spec.starts_with("tree:")) {
    const auto value = number(spec.substr(5), std::numeric_limits<uint32_t>::max());
    if (!value) throw ProtocolError("filter: tree: needs a depth");
    filter.kind = Filter::Kind::tree_depth;
    filter.value = *value;
    return filter;
  }
  if (spec.starts_with("object:type=")) {
    const auto type = git::parse_type_name(spec.substr(12));
    if (!type) throw ProtocolError("filter: object:type= needs commit, tree, blob or tag");
    filter.kind = Filter::Kind::object_type;
    filter.type = *type;
    return filter;
  }
  if (spec.starts_with("sparse:")) throw ProtocolError("filter: sparse filters are not served");
  throw ProtocolError("filter: an unknown filter");
}

}  // namespace

std::optional<std::string> CommandRequest::capability(std::string_view key) const {
  for (const auto& capability : capabilities) {
    if (capability.key == key) return capability.value;
  }
  return std::nullopt;
}

std::optional<std::variant<CommandRequest, EndOfSession>> RequestReader::add(const Packet& packet) {
  switch (packet.kind) {
    case PacketKind::flush: {
      if (!_started) return EndOfSession{};
      auto request = std::move(_request);
      _request = {};
      _started = false;
      _in_arguments = false;
      _lines = 0;
      _bytes = 0;
      _prefixes = 0;
      _prefix_bytes = 0;
      _every_ref = false;
      return request;
    }
    case PacketKind::delim:
      if (!_started) throw ProtocolError("a delimiter before the command");
      if (_in_arguments) throw ProtocolError("a second delimiter in one request");
      _in_arguments = true;
      return std::nullopt;
    case PacketKind::response_end:
      throw ProtocolError("a response-end packet from the client");
    case PacketKind::data:
      break;
  }
  if (_in_arguments && _request.command == "ls-refs" && packet.text().starts_with(ref_prefix)) {
    add_prefix(std::string(packet.text()));
    return std::nullopt;
  }
  ++_lines;
  _bytes += packet.payload.size();
  if (_lines > _limits.max_lines) throw ProtocolError("a request of too many lines");
  if (_bytes > _limits.max_bytes) throw ProtocolError("a request of too many bytes");
  const auto line = std::string(packet.text());
  if (!_started) {
    if (!line.starts_with("command=") || line.size() == 8) throw ProtocolError("a request that does not begin with its command");
    _request.command = line.substr(8);
    _started = true;
    return std::nullopt;
  }
  if (_in_arguments) {
    _request.arguments.push_back(line);
    return std::nullopt;
  }
  const auto equals = line.find('=');
  if (equals == std::string::npos) {
    _request.capabilities.push_back({line, std::nullopt});
  } else {
    _request.capabilities.push_back({line.substr(0, equals), line.substr(equals + 1)});
  }
  return std::nullopt;
}

void RequestReader::add_prefix(std::string line) {
  if (_every_ref) return;
  _prefix_bytes += line.size();
  if (++_prefixes < _limits.max_prefixes && _prefix_bytes <= _limits.max_bytes) {
    _request.arguments.push_back(std::move(line));
    return;
  }
  _every_ref = true;
  std::erase_if(_request.arguments, [](const std::string& argument) { return argument.starts_with(ref_prefix); });
}

LsRefsArguments parse_ls_refs(const std::vector<std::string>& arguments) {
  LsRefsArguments out;
  for (const auto& argument : arguments) {
    if (argument == "symrefs") {
      out.symrefs = true;
    } else if (argument == "peel") {
      out.peel = true;
    } else if (argument == "unborn") {
      out.unborn = true;
    } else if (const auto prefix = value_of(argument, "ref-prefix")) {
      out.prefixes.emplace_back(*prefix);
    } else {
      throw ProtocolError("ls-refs: unexpected argument");
    }
  }
  return out;
}

std::vector<Filter> parse_filter(std::string_view spec) {
  if (!spec.starts_with("combine:")) return {one_filter(spec)};
  std::vector<Filter> out;
  auto rest = spec.substr(8);
  if (rest.empty()) throw ProtocolError("filter: combine: with no filters");
  while (true) {
    const auto plus = rest.find('+');
    const auto part = rest.substr(0, plus);
    if (part.empty()) throw ProtocolError("filter: combine: with an empty filter");
    const auto decoded = percent_decode(part);
    if (decoded.starts_with("combine:")) throw ProtocolError("filter: combine: inside combine: is not served");
    out.push_back(one_filter(decoded));
    if (plus == std::string_view::npos) break;
    rest = rest.substr(plus + 1);
  }
  return out;
}

FetchArguments parse_fetch(git::ObjectFormat format, const std::vector<std::string>& arguments, FetchLimits limits) {
  FetchArguments out;
  bool filtered = false;
  for (const auto& argument : arguments) {
    if (argument == "done") {
      out.done = true;
    } else if (argument == "thin-pack") {
      out.thin_pack = true;
    } else if (argument == "no-progress") {
      out.no_progress = true;
    } else if (argument == "include-tag") {
      out.include_tag = true;
    } else if (argument == "ofs-delta") {
      out.ofs_delta = true;
    } else if (argument == "sideband-all") {
      out.sideband_all = true;
    } else if (argument == "wait-for-done") {
      out.wait_for_done = true;
    } else if (argument == "deepen-relative") {
      out.deepen_relative = true;
    } else if (const auto want = value_of(argument, "want")) {
      if (out.wants.size() >= limits.max_wants) throw ProtocolError("fetch: too many wants");
      out.wants.push_back(id_argument(format, *want, "a want"));
    } else if (const auto want_ref = value_of(argument, "want-ref")) {
      if (out.want_refs.size() >= limits.max_wants) throw ProtocolError("fetch: too many want-refs");
      if (!git::valid_ref_name(*want_ref)) throw ProtocolError("fetch: want-ref is not a ref name");
      out.want_refs.emplace_back(*want_ref);
    } else if (const auto have = value_of(argument, "have")) {
      if (out.haves.size() >= limits.max_haves) throw ProtocolError("fetch: too many haves");
      out.haves.push_back(id_argument(format, *have, "a have"));
    } else if (const auto shallow = value_of(argument, "shallow")) {
      if (out.shallows.size() >= limits.max_shallows) throw ProtocolError("fetch: too many shallows");
      out.shallows.push_back(id_argument(format, *shallow, "a shallow"));
    } else if (const auto deepen = value_of(argument, "deepen")) {
      const auto depth = number(*deepen, limits.max_deepen);
      if (!depth || *depth == 0) throw ProtocolError("fetch: deepen needs a depth from 1");
      out.deepen = static_cast<uint32_t>(*depth);
    } else if (const auto since = value_of(argument, "deepen-since")) {
      const auto seconds = number(*since, static_cast<uint64_t>(std::numeric_limits<int64_t>::max()));
      if (!seconds) throw ProtocolError("fetch: deepen-since needs a time in seconds");
      out.deepen_since = static_cast<int64_t>(*seconds);
    } else if (const auto not_ref = value_of(argument, "deepen-not")) {
      if (out.deepen_not.size() >= limits.max_deepen_not) throw ProtocolError("fetch: too many deepen-not");
      out.deepen_not.emplace_back(*not_ref);
    } else if (const auto spec = value_of(argument, "filter")) {
      if (filtered) throw ProtocolError("fetch: more than one filter");
      out.filter = parse_filter(*spec);
      filtered = true;
    } else {
      throw ProtocolError("fetch: unexpected argument");
    }
  }
  if (out.deepen && (out.deepen_since || !out.deepen_not.empty()))
    throw ProtocolError("fetch: deepen and deepen-since (or deepen-not) cannot be used together");
  return out;
}

}  // namespace ilmarinen::protocol
