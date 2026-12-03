//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A Git LFS batch request or verify body as a client sent it (lfs/batch.h).
// Nothing may escape: a body is taken or refused. A request taken is within
// its bounds, every oid valid, and the response made from it reads back as
// JSON with one entry per object.

#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "dannan/json/json.h"
#include "ilmarinen/lfs/batch.h"

namespace {

using namespace ilmarinen;

void check(std::span<const uint8_t> data) {
  const std::string_view body(reinterpret_cast<const char*>(data.data()), data.size());
  const lfs::BatchLimits limits;
  const auto read = lfs::read_batch(body, limits);
  if (const auto* request = std::get_if<lfs::BatchRequest>(&read)) {
    if (request->objects.size() > limits.max_objects) throw std::logic_error("a batch taken past its objects bound");
    std::vector<lfs::ObjectAnswer> answers;
    for (const auto& object : request->objects) {
      if (!lfs::valid_oid(object.oid)) throw std::logic_error("an oid taken that is not one");
      answers.push_back({object.oid, object.size, request->operation == lfs::Operation::upload ? lfs::Answer::upload : lfs::Answer::download});
    }
    const auto response = dannan::json::parse(lfs::encode_batch_response({"https://h/o/r.git/info/lfs/objects", "Basic x"}, answers));
    if (!response || response->as_object().at("objects").as_array().size() != answers.size()) throw std::logic_error("a response that does not read back");
  }
  const auto verify = lfs::read_verify(body);
  if (const auto* spec = std::get_if<lfs::ObjectSpec>(&verify))
    if (!lfs::valid_oid(spec->oid)) throw std::logic_error("a verify oid taken that is not one");
}

const dannan::fuzz::Registration registration("lfs_batch", check, [] {
  const auto bytes = [](std::string_view text) { return std::vector<uint8_t>(text.begin(), text.end()); };
  const std::string oid(64, 'a');
  return std::vector<std::vector<uint8_t>>{
      bytes(R"({"operation":"upload","objects":[{"oid":")" + oid +
            R"(","size":12}],"transfers":["basic","ssh"],"ref":{"name":"refs/heads/main"},"hash_algo":"sha256"})"),
      bytes(R"({"operation":"download","objects":[{"oid":")" + oid + R"(","size":0}]})"),
      bytes(R"({"oid":")" + oid + R"(","size":9007199254740993})"),
      bytes(R"({"operation":"download","objects":[],"hash_algo":"sha1"})"),
  };
});

}  // namespace
