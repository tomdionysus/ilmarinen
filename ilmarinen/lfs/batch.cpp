//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/lfs/batch.h"

#include <algorithm>
#include <optional>
#include <utility>

#include "dannan/json/json.h"

namespace ilmarinen::lfs {

namespace json = dannan::json;

namespace {

BatchProblem malformed(std::string message) { return {422, std::move(message)}; }

std::variant<json::object, BatchProblem> object_of(std::string_view body, const BatchLimits& limits) {
  if (body.size() > limits.max_body) return BatchProblem{413, "the body is past " + std::to_string(limits.max_body) + " bytes"};
  std::string why;
  auto value = json::parse(body, &why);
  if (!value) return malformed("the body is not JSON: " + why);
  if (!value->is_object()) return malformed("the body is not a JSON object");
  return std::move(value->as_object());
}

// An object's {"oid", "size"}, or why not; `where` names it.
std::variant<ObjectSpec, BatchProblem> spec_of(const json::value& value, const std::string& where) {
  if (!value.is_object()) return malformed(where + " is not an object");
  const auto& object = value.as_object();
  const auto* oid = object.if_contains("oid");
  if (!oid || !oid->is_string()) return malformed(where + ".oid is required, a string");
  const auto& text = oid->as_string();
  if (!valid_oid(std::string_view(text.data(), text.size()))) return malformed(where + ".oid is not 64 lower-case hex digits");
  const auto* size = object.if_contains("size");
  if (!size) return malformed(where + ".size is required");
  ObjectSpec out;
  out.oid.assign(text.data(), text.size());
  if (size->is_uint64()) {
    out.size = size->as_uint64();
  } else if (size->is_int64() && size->as_int64() >= 0) {
    out.size = static_cast<uint64_t>(size->as_int64());
  } else {
    return malformed(where + ".size is not a non-negative integer");
  }
  return out;
}

json::object action(const BatchContext& context, std::string href) {
  json::object out;
  out["href"] = std::move(href);
  if (!context.authorization.empty()) {
    json::object header;
    header["Authorization"] = context.authorization;
    out["header"] = std::move(header);
  }
  return out;
}

json::object error(int code, const char* message) {
  json::object out;
  out["code"] = code;
  out["message"] = message;
  return out;
}

std::string text_of(const json::value& value) {
  const auto bytes = json::to_bytes(value);
  return std::string(bytes.begin(), bytes.end());
}

}  // namespace

bool valid_oid(std::string_view text) noexcept {
  return text.size() == 64 && std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::variant<BatchRequest, BatchProblem> read_batch(std::string_view body, const BatchLimits& limits) {
  auto read = object_of(body, limits);
  if (auto* problem = std::get_if<BatchProblem>(&read)) return std::move(*problem);
  const auto& object = std::get<json::object>(read);
  BatchRequest out;

  const auto* operation = object.if_contains("operation");
  if (!operation || !operation->is_string()) return malformed("operation is required, a string");
  if (operation->as_string() == "download") {
    out.operation = Operation::download;
  } else if (operation->as_string() == "upload") {
    out.operation = Operation::upload;
  } else {
    return malformed("operation is download or upload");
  }

  if (const auto* transfers = object.if_contains("transfers")) {
    if (!transfers->is_array()) return malformed("transfers is not an array");
    const auto& list = transfers->as_array();
    if (std::none_of(list.begin(), list.end(), [](const json::value& v) { return v.is_string() && v.as_string() == "basic"; }))
      return malformed("transfers does not offer basic, the only adapter served");
  }

  if (const auto* algorithm = object.if_contains("hash_algo")) {
    if (!algorithm->is_string() || algorithm->as_string() != "sha256") return BatchProblem{409, "hash_algo is not sha256, the only algorithm served"};
  }

  const auto* objects = object.if_contains("objects");
  if (!objects || !objects->is_array()) return malformed("objects is required, an array");
  const auto& list = objects->as_array();
  if (list.size() > limits.max_objects) return malformed("objects holds more than " + std::to_string(limits.max_objects));
  out.objects.reserve(list.size());
  for (size_t i = 0; i < list.size(); ++i) {
    auto spec = spec_of(list[i], "objects[" + std::to_string(i) + "]");
    if (auto* problem = std::get_if<BatchProblem>(&spec)) return std::move(*problem);
    out.objects.push_back(std::move(std::get<ObjectSpec>(spec)));
  }
  return out;
}

std::variant<ObjectSpec, BatchProblem> read_verify(std::string_view body, const BatchLimits& limits) {
  auto read = object_of(body, limits);
  if (auto* problem = std::get_if<BatchProblem>(&read)) return std::move(*problem);
  return spec_of(json::value(std::move(std::get<json::object>(read))), "the body");
}

std::string encode_batch_response(const BatchContext& context, const std::vector<ObjectAnswer>& objects) {
  json::array list;
  list.reserve(objects.size());
  for (const auto& object : objects) {
    json::object entry;
    entry["oid"] = object.oid;
    entry["size"] = object.size;
    entry["authenticated"] = true;
    const std::string href = context.objects_url + "/" + object.oid;
    switch (object.answer) {
      case Answer::download: {
        json::object actions;
        actions["download"] = action(context, href);
        entry["actions"] = std::move(actions);
        break;
      }
      case Answer::upload: {
        json::object actions;
        actions["upload"] = action(context, href);
        actions["verify"] = action(context, context.objects_url + "/verify");
        entry["actions"] = std::move(actions);
        break;
      }
      case Answer::missing:
        entry["error"] = error(404, "Object does not exist");
        break;
      case Answer::too_large:
        entry["error"] = error(413, "Object is larger than this server stores");
        break;
      case Answer::held:
        break;
    }
    list.push_back(std::move(entry));
  }
  json::object out;
  out["transfer"] = "basic";
  out["objects"] = std::move(list);
  out["hash_algo"] = "sha256";
  return text_of(out);
}

std::string encode_batch_error(std::string_view message) {
  json::object out;
  out["message"] = message;
  return text_of(out);
}

}  // namespace ilmarinen::lfs
