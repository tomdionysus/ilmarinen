//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/protocol/upload_pack.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace ilmarinen::protocol {

namespace {

// The capabilities that are fetch arguments in v2, by the same name.
constexpr std::string_view argument_capabilities[] = {"thin-pack", "ofs-delta", "include-tag", "no-progress", "deepen-relative"};
// Advertised and taken, with nothing to do: the server's own, and what git sends of them.
constexpr std::string_view plain_capabilities[] = {"shallow", "deepen-since", "deepen-not", "filter"};
// Lines of the needs besides want, by their v2 argument's name.
constexpr std::string_view need_keys[] = {"shallow ", "deepen ", "deepen-since ", "deepen-not ", "filter "};

}  // namespace

std::optional<UploadRequest> UploadRequestReader::add(const Packet& packet) {
  switch (packet.kind) {
    case PacketKind::flush:
      if (_stage == Stage::done) return std::nullopt;
      if (_stage == Stage::needs && _wants > 0 && !_advertised.stateless) return finish();
      if (_stage == Stage::needs && _wants > 0) {
        // The needs refused at once as a whole, as receive_needs refuses them.
        parse_fetch(_advertised.format, _arguments, _limits);
        _stage = Stage::haves;
        return std::nullopt;
      }
      return finish();
    case PacketKind::delim:
      throw ProtocolError("upload-pack: a delimiter in a v0 request");
    case PacketKind::response_end:
      throw ProtocolError("upload-pack: a response-end packet from the client");
    case PacketKind::data:
      break;
  }
  const std::string_view text = packet.text();
  switch (_stage) {
    case Stage::needs:
      need_line(text);
      return std::nullopt;
    case Stage::haves:
      if (text == "done") {
        line(text);
        return finish();
      }
      if (!text.starts_with("have ")) throw ProtocolError("upload-pack: expected a have or done");
      if (++_haves > _limits.max_haves) throw ProtocolError("upload-pack: too many haves");
      line(text);
      return std::nullopt;
    case Stage::done:
      break;
  }
  throw ProtocolError("upload-pack: data after the request");
}

void UploadRequestReader::need_line(std::string_view text) {
  if (text.starts_with("want ")) {
    if (++_wants > _limits.max_wants) throw ProtocolError("upload-pack: too many wants");
    const size_t id_end = 5 + git::hex_size(_advertised.format);
    if (text.size() > id_end) {
      if (text[id_end] != ' ') throw ProtocolError("upload-pack: a want is not an object id of " + std::string(git::format_name(_advertised.format)));
      if (_wants > 1) throw ProtocolError("upload-pack: capabilities after a want but the first");
      capabilities(text.substr(id_end + 1));
      text = text.substr(0, id_end);
    }
    line(text);
    return;
  }
  for (const auto key : need_keys) {
    if (!text.starts_with(key)) continue;
    if (++_others > _limits.max_shallows + _limits.max_deepen_not + 4) throw ProtocolError("upload-pack: too many lines");
    line(text);
    return;
  }
  throw ProtocolError("upload-pack: expected a want, shallow, deepen or filter");
}

void UploadRequestReader::capabilities(std::string_view list) {
  while (!list.empty()) {
    const auto space = list.find(' ');
    const auto word = list.substr(0, space);
    list = space == std::string_view::npos ? std::string_view{} : list.substr(space + 1);
    if (word.empty()) continue;
    const auto equals = word.find('=');
    const auto key = word.substr(0, equals);
    const auto value = equals == std::string_view::npos ? std::optional<std::string_view>{} : word.substr(equals + 1);
    if (value) {
      if (key == "agent") continue;
      if (key == "object-format" && *value == git::format_name(_advertised.format)) continue;
      throw ProtocolError("upload-pack: a capability not advertised: " + std::string(key));
    }
    if (word == "multi_ack_detailed") {
      _request.multi_ack_detailed = true;
    } else if (word == "side-band-64k") {
      _request.side_band_64k = true;
    } else if (word == "no-done" && _advertised.stateless) {
      _request.no_done = true;
    } else if (std::find(std::begin(argument_capabilities), std::end(argument_capabilities), word) != std::end(argument_capabilities)) {
      line(word);
    } else if (std::find(std::begin(plain_capabilities), std::end(plain_capabilities), word) == std::end(plain_capabilities)) {
      throw ProtocolError("upload-pack: a capability not advertised: " + std::string(word));
    }
  }
}

// Each line refused as it comes, as upload-pack refuses it.
void UploadRequestReader::line(std::string_view argument) {
  _arguments.emplace_back(argument);
  parse_fetch(_advertised.format, {_arguments.back()}, _limits);
}

UploadRequest UploadRequestReader::finish() {
  _stage = Stage::done;
  _request.stateful = !_advertised.stateless;
  _request.arguments = parse_fetch(_advertised.format, _arguments, _limits);
  _arguments.clear();
  return std::move(_request);
}

std::optional<HavesRound> HavesReader::add(const Packet& packet) {
  if (_spent) throw ProtocolError("upload-pack: a packet after the haves were refused");
  if (_ended) refuse("upload-pack: a packet after done");
  switch (packet.kind) {
    case PacketKind::flush:
      return std::exchange(_round, {});
    case PacketKind::delim:
      refuse("upload-pack: a delimiter among the haves");
    case PacketKind::response_end:
      refuse("upload-pack: a response-end packet from the client");
    case PacketKind::data:
      break;
  }
  const std::string_view text = packet.text();
  if (text == "done") {
    _ended = true;
    auto out = std::exchange(_round, {});
    out.done = true;
    return out;
  }
  if (!text.starts_with("have ")) refuse("upload-pack: expected a have or done");
  const auto id = git::ObjectId::from_hex(_format, text.substr(5));
  if (!id) refuse("upload-pack: a have is not an object id of " + std::string(git::format_name(_format)));
  if (++_haves > _limits.max_haves) refuse("upload-pack: too many haves");
  _round.haves.push_back(*id);
  return std::nullopt;
}

void HavesReader::refuse(const std::string& why) {
  _spent = true;
  throw ProtocolError(why);
}

}  // namespace ilmarinen::protocol
