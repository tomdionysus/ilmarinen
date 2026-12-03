//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The Git LFS batch API's bodies (design, section 6.5; git-lfs's
// docs/api/batch.md): the request a client sends to
// `<repo>/info/lfs/objects/batch`, the body of a verify call, and the
// response, which names the basic transfer adapter and, for each object, its
// action or its error.
//
// A request body is untrusted input: at most `max_body` bytes, read by
// Dannan's parser (Boost.JSON: UTF-8 checked, depth bounded), then checked
// member by member. "operation" is download or upload; every object has an
// oid of 64 lower-case hex digits (SHA-256, the only algorithm served) and a
// non-negative integer size; at most `max_objects` of them. "transfers",
// when given, must offer "basic"; "hash_algo", when given, must be
// "sha256". Members the specification lets a client add ("ref" and any
// other) are read past. A refusal carries the specification's status (413
// past the body bound, 409 for another hash algorithm, 422 otherwise) and
// names what was wrong, never echoing a value.
//
// The response's hrefs are `objects_url` and an oid, or `/verify`, on this
// host; the batch's own Authorization, when it had one, is echoed in each
// action's header, so the transfer is authorized as the batch was.
//
// Pure: waits on nothing; thread-safe.

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ilmarinen::lfs {

struct BatchLimits {
  uint64_t max_body = 64 * 1024;
  size_t max_objects = 100;  // git-lfs's own batch size
};

enum class Operation : uint8_t { download, upload };

struct ObjectSpec {
  std::string oid;  // 64 lower-case hex digits
  uint64_t size = 0;
  bool operator==(const ObjectSpec&) const = default;
};

struct BatchRequest {
  Operation operation = Operation::download;
  std::vector<ObjectSpec> objects;
};

struct BatchProblem {
  int status = 422;
  std::string message;
};

bool valid_oid(std::string_view text) noexcept;

std::variant<BatchRequest, BatchProblem> read_batch(std::string_view body, const BatchLimits& limits);

// A verify call's body: one object, {"oid", "size"}.
std::variant<ObjectSpec, BatchProblem> read_verify(std::string_view body, const BatchLimits& limits = {});

// What the server does with one object of a batch.
enum class Answer : uint8_t {
  download,   // held: its download action
  missing,    // a download not held: error 404
  upload,     // not held: its upload and verify actions
  held,       // an upload already held: no action
  too_large,  // past the object bound: error 413
};

struct ObjectAnswer {
  std::string oid;
  uint64_t size = 0;
  Answer answer = Answer::missing;
};

struct BatchContext {
  std::string objects_url;    // ".../<owner>/<repo>.git/info/lfs/objects", no trailing slash
  std::string authorization;  // the batch's Authorization, or empty
};

// The response body, application/vnd.git-lfs+json.
std::string encode_batch_response(const BatchContext& context, const std::vector<ObjectAnswer>& objects);

// A whole request's error body: {"message": ...}.
std::string encode_batch_error(std::string_view message);

}  // namespace ilmarinen::lfs
