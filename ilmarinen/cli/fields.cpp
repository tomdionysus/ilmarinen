//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/fields.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>

#include "ilmarinen/cli/printing.h"

namespace ilmarinen::cli {
namespace {

using dannan::json::array;
using dannan::json::object;
using dannan::json::value;

std::string quoted(std::string_view text) { return "\"" + std::string(text) + "\""; }

const char* kind_name(const value& held) {
  switch (held.kind()) {
    case dannan::json::kind::null:
      return "null";
    case dannan::json::kind::bool_:
      return "bool";
    case dannan::json::kind::string:
      return "string";
    case dannan::json::kind::array:
      return "array";
    case dannan::json::kind::object:
      return "map";
    default:
      return "number";
  }
}

struct Field {
  // Each step of the key; an empty one marks an array.
  std::vector<std::string> steps;
  std::string key;
  std::optional<std::string> text;
};

Field split(const std::string& given) {
  Field out{{}, given, std::nullopt};
  size_t from = 0;
  for (size_t at = 0; at < given.size(); ++at) {
    if (given[at] == '[') {
      if (from == 0) out.steps.push_back(given.substr(0, at));
      from = at + 1;
    } else if (given[at] == ']') {
      out.steps.push_back(given.substr(from, at - from));
    } else if (given[at] == '=') {
      if (from == 0) out.steps.push_back(given.substr(0, at));
      out.key = given.substr(0, at);
      out.text = given.substr(at + 1);
      break;
    }
  }
  if (out.steps.empty()) throw std::runtime_error("invalid key: " + quoted(given));
  if (!out.text && !out.steps.back().empty()) throw std::runtime_error("field " + quoted(given) + " requires a value separated by an '=' sign");
  return out;
}

value typed_value(const std::string& text, const FieldSources& sources) {
  if (text.starts_with('@')) return value(sources.file(text.substr(1)));
  const char* const end = text.data() + text.size();
  const char* const begin = text.data() + (text.size() > 1 && text[0] == '+' && text[1] != '-' ? 1 : 0);
  int64_t number = 0;
  if (const auto read = std::from_chars(begin, end, number); read.ec == std::errc() && read.ptr == end) return value(number);
  if (text == "true") return value(true);
  if (text == "false") return value(false);
  if (text == "null") return value(nullptr);
  return value(sources.fill(text));
}

object& map_under(object& map, const std::string& key) {
  value* const held = map.if_contains(key);
  if (!held) return map.emplace(key, object()).first->value().as_object();
  if (!held->is_object()) throw std::runtime_error("expected map type under " + quoted(key) + ", got " + kind_name(*held));
  return held->as_object();
}

array& array_under(object& map, const std::string& key) {
  value* const held = map.if_contains(key);
  if (!held) return map.emplace(key, array()).first->value().as_array();
  if (!held->is_array()) throw std::runtime_error("expected array type under " + quoted(key) + ", got " + kind_name(*held));
  return held->as_array();
}

// The array's last map, or a new one when that has the key already: so
// "a[][x]=1 a[][y]=2 a[][x]=3" is two maps.
object& map_in_array(array& items, const std::string& next) {
  if (!items.empty() && items.back().is_object()) {
    const value* const held = items.back().as_object().if_contains(next);
    if (!held || held->is_array()) return items.back().as_object();
  }
  items.push_back(object());
  return items.back().as_object();
}

void add(object& all, const Field& field, std::optional<value> given) {
  object* map = &all;
  bool in_array = false;
  std::string key;
  for (const auto& step : field.steps) {
    if (step.empty()) {
      in_array = true;
      continue;
    }
    if (!key.empty()) {
      map = in_array ? &map_in_array(array_under(*map, key), step) : &map_under(*map, key);
      in_array = false;
    }
    key = step;
  }
  if (in_array) {
    if (given)
      array_under(*map, key).push_back(std::move(*given));
    else
      map->insert_or_assign(key, array());
    return;
  }
  if (map->contains(key)) throw std::runtime_error("unexpected override existing field under " + quoted(key));
  map->emplace(key, given ? std::move(*given) : value(nullptr));
}

std::string escaped(std::string_view text) {
  static constexpr char digits[] = "0123456789ABCDEF";
  std::string out;
  for (const char c : text) {
    const auto byte = static_cast<uint8_t>(c);
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
      out += c;
    } else if (c == ' ') {
      out += '+';
    } else {
      out += '%';
      out += digits[byte >> 4];
      out += digits[byte & 15];
    }
  }
  return out;
}

using Query = std::vector<std::pair<std::string, std::string>>;

void flatten(Query& out, const std::string& key, const value& held) {
  if (const auto* const map = held.if_object()) {
    for (const auto& each : *map) flatten(out, key.empty() ? std::string(each.key()) : key + "[" + std::string(each.key()) + "]", each.value());
  } else if (const auto* const items = held.if_array()) {
    for (const auto& each : *items) flatten(out, key + "[]", each);
  } else if (const auto* const text = held.if_string()) {
    out.emplace_back(key, std::string(*text));
  } else {
    out.emplace_back(key, held.is_null() ? std::string() : json_text(held));
  }
}

}  // namespace

object read_fields(const std::vector<std::string>& raw, const std::vector<std::string>& typed, const FieldSources& sources) {
  object out;
  for (const auto& each : raw) {
    const Field field = split(each);
    add(out, field, field.text ? std::optional<value>(value(*field.text)) : std::nullopt);
  }
  for (const auto& each : typed) {
    const Field field = split(each);
    std::optional<value> given;
    if (field.text) {
      try {
        given = typed_value(*field.text, sources);
      } catch (const std::exception& error) {
        throw std::runtime_error("error parsing " + quoted(field.key) + " value: " + error.what());
      }
    }
    add(out, field, std::move(given));
  }
  return out;
}

std::string fill_placeholders(const std::string& text, const std::function<std::string(const std::string& name)>& value) {
  const auto is_word = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; };
  std::string out;
  for (size_t at = 0; at < text.size();) {
    size_t after = at;
    for (const std::string_view name : {"owner", "repo", "branch"}) {
      const size_t end = at + 1 + name.size();
      if (text.compare(at + 1, name.size(), name) != 0) continue;
      if (text[at] == '{' && end < text.size() && text[end] == '}') after = end + 1;
      if (text[at] == ':' && (end == text.size() || !is_word(text[end]))) after = end;
      if (after != at) out += value(std::string(name));
      break;
    }
    if (after == at) out += text[after++];
    at = after;
  }
  return out;
}

std::string with_query(const std::string& path, const object& fields) {
  Query query;
  flatten(query, "", value(fields));
  std::stable_sort(query.begin(), query.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  std::string out = path;
  char before = path.find('?') == std::string::npos ? '?' : '&';
  for (const auto& [key, text] : query) {
    out += before + escaped(key) + "=" + escaped(text);
    before = '&';
  }
  return out;
}

}  // namespace ilmarinen::cli
