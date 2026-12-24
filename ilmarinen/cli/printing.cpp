//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/printing.h"

#include <algorithm>
#include <cstddef>

namespace ilmarinen::cli {

std::string json_text(const dannan::json::value& value) {
  const auto bytes = dannan::json::to_bytes(value);
  return std::string(bytes.begin(), bytes.end());
}

std::string indented(std::string_view json) {
  std::string out;
  size_t depth = 0;
  const auto is_space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
  const auto line = [&] {
    out += '\n';
    out.append(depth * 2, ' ');
  };
  for (size_t at = 0; at < json.size(); ++at) {
    const char c = json[at];
    if (c == '"') {
      size_t end = at + 1;
      while (end < json.size() && json[end] != '"') end += json[end] == '\\' ? 2 : 1;
      end = std::min(end + 1, json.size());
      out += json.substr(at, end - at);
      at = end - 1;
    } else if (c == '{' || c == '[') {
      out += c;
      size_t next = at + 1;
      while (next < json.size() && is_space(json[next])) ++next;
      if (next < json.size() && (json[next] == '}' || json[next] == ']')) {
        out += json[next];
        at = next;
      } else {
        ++depth;
        line();
      }
    } else if (c == '}' || c == ']') {
      if (depth > 0) --depth;
      line();
      out += c;
    } else if (c == ',') {
      out += c;
      line();
    } else if (c == ':') {
      out += ": ";
    } else if (!is_space(c)) {
      out += c;
    }
  }
  if (!out.empty()) out += '\n';
  return out;
}

bool has_escapes(std::string_view text) { return text.find('\x1b') != std::string_view::npos; }

namespace {

std::string shown(std::string_view text) {
  std::string out;
  for (const char c : text) out += c == '\x1b' ? std::string_view("^[") : std::string_view(&c, 1);
  return out;
}

}  // namespace

dannan::json::value escapes_shown(const dannan::json::value& value) {
  if (value.is_string()) return dannan::json::value(shown(value.get_string()));
  if (value.is_array()) {
    dannan::json::array out;
    for (const auto& each : value.get_array()) out.push_back(escapes_shown(each));
    return out;
  }
  if (value.is_object()) {
    dannan::json::object out;
    for (const auto& member : value.get_object()) out[shown(member.key())] = escapes_shown(member.value());
    return out;
  }
  return value;
}

bool is_binary(std::string_view bytes) {
  return std::any_of(bytes.begin(), bytes.end(), [](unsigned char c) { return (c < 0x20 && !(c >= '\b' && c <= '\r') && c != '\x1b') || c == 0x7f; });
}

}  // namespace ilmarinen::cli
