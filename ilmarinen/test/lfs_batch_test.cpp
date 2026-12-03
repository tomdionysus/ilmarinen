//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The Git LFS batch API's request and response (lfs/batch.h; design, section
// 6.5; git-lfs's docs/api/batch.md): a request read as git-lfs 3 sends it,
// "download" or "upload", its objects by SHA-256 oid and size; the bounds
// refused with the specification's status (422 for a malformed request or
// past the objects per batch, 409 for a hash algorithm other than SHA-256);
// only the basic adapter; the response's actions under the repository's URL
// with the batch's own Authorization echoed, an object not held a per-object
// 404, one past the size bound a per-object 413.

#include <gtest/gtest.h>

#include <string>
#include <variant>

#include "dannan/json/json.h"
#include "ilmarinen/lfs/batch.h"

namespace ilmarinen::lfs {
namespace {

const std::string oid_a(64, 'a');
const std::string oid_b = std::string(63, '0') + "1";

BatchRequest taken(const std::string& body) {
  const auto read = read_batch(body, {});
  if (const auto* problem = std::get_if<BatchProblem>(&read)) ADD_FAILURE() << problem->status << " " << problem->message;
  return std::get_if<BatchRequest>(&read) ? std::get<BatchRequest>(read) : BatchRequest{};
}

int refused(const std::string& body, BatchLimits limits = {}) {
  const auto read = read_batch(body, limits);
  const auto* problem = std::get_if<BatchProblem>(&read);
  return problem ? problem->status : 0;
}

TEST(LfsBatchTest, ARequestAsGitLfsSendsItIsRead) {
  const auto request = taken(R"({"operation":"upload","objects":[{"oid":")" + oid_a + R"(","size":12},{"oid":")" + oid_b +
                             R"(","size":0}],"transfers":["lfs-standalone-file","basic","ssh"],"ref":{"name":"refs/heads/main"},"hash_algo":"sha256"})");
  EXPECT_EQ(request.operation, Operation::upload);
  ASSERT_EQ(request.objects.size(), 2u);
  EXPECT_EQ(request.objects[0].oid, oid_a);
  EXPECT_EQ(request.objects[0].size, 12u);
  EXPECT_EQ(request.objects[1].oid, oid_b);
  EXPECT_EQ(request.objects[1].size, 0u);
  // The least a client sends: no transfers (basic), no hash_algo (sha256).
  EXPECT_EQ(taken(R"({"operation":"download","objects":[]})").operation, Operation::download);
}

TEST(LfsBatchTest, WhatIsNotABatchIsRefusedAs422) {
  EXPECT_EQ(refused("not json"), 422);
  EXPECT_EQ(refused("[]"), 422);
  EXPECT_EQ(refused(R"({"objects":[]})"), 422);
  EXPECT_EQ(refused(R"({"operation":"delete","objects":[]})"), 422);
  EXPECT_EQ(refused(R"({"operation":"download"})"), 422);
  EXPECT_EQ(refused(R"({"operation":"download","objects":{}})"), 422);
  EXPECT_EQ(refused(R"({"operation":"download","objects":[{"oid":")" + oid_a + R"("}]})"), 422);
  EXPECT_EQ(refused(R"({"operation":"download","objects":[{"oid":")" + oid_a + R"(","size":-1}]})"), 422);
  EXPECT_EQ(refused(R"({"operation":"download","objects":[{"oid":")" + oid_a + R"(","size":1.5}]})"), 422);
  EXPECT_EQ(refused(R"({"operation":"download","objects":[{"oid":")" + std::string(64, 'A') + R"(","size":1}]})"), 422);
  EXPECT_EQ(refused(R"({"operation":"download","objects":[{"oid":")" + std::string(40, 'a') + R"(","size":1}]})"), 422);
  EXPECT_EQ(refused(R"({"operation":"download","objects":[{"oid":"../x","size":1}]})"), 422);
  EXPECT_EQ(refused(R"({"operation":"download","objects":[],"transfers":["tus"]})"), 422);
  EXPECT_EQ(refused(R"({"operation":"download","objects":[],"transfers":"basic"})"), 422);
}

TEST(LfsBatchTest, TheBoundsAreRefusedWithTheirStatus) {
  BatchLimits limits;
  limits.max_body = 64;
  EXPECT_EQ(refused(R"({"operation":"download","objects":[],"ref":{"name":"refs/heads/a-long-branch-name"}})", limits), 413);
  limits = {};
  limits.max_objects = 1;
  EXPECT_EQ(refused(R"({"operation":"download","objects":[{"oid":")" + oid_a + R"(","size":1},{"oid":")" + oid_b + R"(","size":1}]})", limits), 422);
  EXPECT_EQ(refused(R"({"operation":"download","objects":[],"hash_algo":"sha512"})"), 409);
}

TEST(LfsBatchTest, TheResponseNamesTheBasicAdapterAndEachObjectsActionOrError) {
  BatchContext context;
  context.objects_url = "https://git.example.org/ada/engine.git/info/lfs/objects";
  context.authorization = "Basic eDp5";
  const std::string body = encode_batch_response(
      context,
      {{oid_a, 12, Answer::download}, {oid_b, 3, Answer::missing}, {oid_b, 4, Answer::upload}, {oid_a, 12, Answer::held}, {oid_b, 9, Answer::too_large}});
  const auto value = dannan::json::parse(body);
  ASSERT_TRUE(value && value->is_object());
  const auto& out = value->as_object();
  EXPECT_EQ(out.at("transfer").as_string(), "basic");
  EXPECT_EQ(out.at("hash_algo").as_string(), "sha256");
  const auto& objects = out.at("objects").as_array();
  ASSERT_EQ(objects.size(), 5u);

  const auto& download = objects[0].as_object();
  EXPECT_EQ(download.at("oid").as_string(), oid_a);
  EXPECT_EQ(download.at("size").to_number<uint64_t>(), 12u);
  const auto& get = download.at("actions").as_object().at("download").as_object();
  EXPECT_EQ(get.at("href").as_string(), context.objects_url + "/" + oid_a);
  EXPECT_EQ(get.at("header").as_object().at("Authorization").as_string(), "Basic eDp5");

  EXPECT_EQ(objects[1].as_object().at("error").as_object().at("code").to_number<int>(), 404);
  EXPECT_FALSE(objects[1].as_object().contains("actions"));

  const auto& actions = objects[2].as_object().at("actions").as_object();
  EXPECT_EQ(actions.at("upload").as_object().at("href").as_string(), context.objects_url + "/" + oid_b);
  EXPECT_EQ(actions.at("verify").as_object().at("href").as_string(), context.objects_url + "/verify");
  EXPECT_EQ(actions.at("verify").as_object().at("header").as_object().at("Authorization").as_string(), "Basic eDp5");

  // Held already: named, with no action, so the client sends nothing.
  EXPECT_FALSE(objects[3].as_object().contains("actions"));
  EXPECT_FALSE(objects[3].as_object().contains("error"));

  EXPECT_EQ(objects[4].as_object().at("error").as_object().at("code").to_number<int>(), 413);

  // With no Authorization, no header.
  context.authorization.clear();
  const auto anonymous = dannan::json::parse(encode_batch_response(context, {{oid_a, 12, Answer::download}}));
  EXPECT_FALSE(anonymous->as_object().at("objects").as_array()[0].as_object().at("actions").as_object().at("download").as_object().contains("header"));
}

TEST(LfsBatchTest, AVerifyBodyNamesOneObject) {
  const auto read = read_verify(R"({"oid":")" + oid_a + R"(","size":12})");
  ASSERT_TRUE(std::holds_alternative<ObjectSpec>(read));
  EXPECT_EQ(std::get<ObjectSpec>(read).oid, oid_a);
  EXPECT_EQ(std::get<ObjectSpec>(read).size, 12u);
  EXPECT_TRUE(std::holds_alternative<BatchProblem>(read_verify(R"({"oid":"x","size":12})")));
  EXPECT_TRUE(std::holds_alternative<BatchProblem>(read_verify(R"({"oid":")" + oid_a + R"("})")));
}

TEST(LfsBatchTest, AnOidIsSixtyFourLowerCaseHexDigits) {
  EXPECT_TRUE(valid_oid(oid_a));
  EXPECT_FALSE(valid_oid(std::string(64, 'g')));
  EXPECT_FALSE(valid_oid(std::string(65, 'a')));
  EXPECT_FALSE(valid_oid(""));
}

}  // namespace
}  // namespace ilmarinen::lfs
