//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The REST API's bodies (design, section 7; api/model.h): a request body is one JSON object whose
// members are each known, typed and within the directory's bounds, and anything else is refused,
// 400 for what is not one object and 422 for a member, naming the member and never its value;
// times are RFC 3339 in UTC to the second, one spelling; records are shown with their ids in
// lower-case hex, a token never with its secret, a repository with its clone URL when the cluster
// has a public URL; an SSH key is a .pub file's line of an accepted type, shown by its fingerprint.

#include <gtest/gtest.h>

#include <string>
#include <variant>

#include "dannan/encoding/base.h"
#include "ilmarinen/api/model.h"
#include "ilmarinen/ssh/public_key.h"

namespace ilmarinen::api {
namespace {

template <class T>
Problem problem_of(const Read<T>& read) {
  const auto* problem = std::get_if<Problem>(&read);
  EXPECT_TRUE(problem) << "the body was taken";
  return problem ? *problem : Problem{};
}

json::value parsed(const json::value& value) {
  const auto bytes = json::to_bytes(value);
  return *json::parse(std::span<const uint8_t>(bytes));
}

TEST(ApiModel, ANewUserIsReadWithItsDefaults) {
  const auto read = read_new_user(R"({"name":"Ada-L"})");
  ASSERT_TRUE(std::holds_alternative<NewUser>(read));
  EXPECT_EQ(std::get<NewUser>(read), (NewUser{"Ada-L", "", "", false}));
  const auto full = read_new_user(R"({"name":"ada","full_name":"Ada Lovelace","email":"ada@example.org","admin":true})");
  ASSERT_TRUE(std::holds_alternative<NewUser>(full));
  EXPECT_EQ(std::get<NewUser>(full), (NewUser{"ada", "Ada Lovelace", "ada@example.org", true}));
}

TEST(ApiModel, WhatIsNotOneJsonObjectIsMalformed) {
  for (const char* body : {"", "not json", "[]", "\"ada\"", "{\"name\":\"ada\"} {}", "{\"name\":\"ada\""})
    EXPECT_EQ(problem_of(read_new_user(body)).code, code_malformed) << body;
  EXPECT_EQ(problem_of(read_new_user(std::string(body_max + 1, ' '))).code, code_malformed);
}

TEST(ApiModel, AMemberWrongMissingOrUnknownIsInvalidNamingItAndNotItsValue) {
  const auto missing = problem_of(read_new_user("{}"));
  EXPECT_EQ(missing, (Problem{"invalid", "name is required"}));
  EXPECT_EQ(problem_of(read_new_user(R"({"name":7})")).message, "name must be a string");
  EXPECT_EQ(problem_of(read_new_user(R"({"name":"-ada"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_user(R"({"name":"ada","admin":"yes"})")).message, "admin must be true or false");
  EXPECT_EQ(problem_of(read_new_user(R"({"name":"ada","full_name":"a\u0001b"})")).message, "full_name must be free of control characters");
  EXPECT_EQ(problem_of(read_new_user(R"({"name":"ada","email":"nobody"})")).message, "email must be an address");
  const auto unknown = problem_of(read_new_user(R"({"name":"ada","password":"hunter2"})"));
  EXPECT_EQ(unknown.message, "unknown member password");
  EXPECT_EQ(unknown.message.find("hunter2"), std::string::npos);
  EXPECT_EQ(problem_of(read_new_user(R"({"name":"ada","full_name":")" + std::string(256, 'x') + "\"}")).message, "full_name must be at most 255 bytes");
}

TEST(ApiModel, ANewTokenNamesKnownScopesOnceAndMayExpire) {
  const auto read = read_new_token(R"({"name":"laptop","scopes":["repo:write","repo:read"],"expires_at":"2027-01-31T23:59:59Z"})");
  ASSERT_TRUE(std::holds_alternative<NewToken>(read));
  const auto& token = std::get<NewToken>(read);
  EXPECT_EQ(token.scopes, (std::vector<std::string>{"repo:write", "repo:read"}));
  EXPECT_EQ(token.expires_ns, parse_rfc3339("2027-01-31T23:59:59Z"));
  const auto never = read_new_token(R"({"name":"ci","scopes":["admin"],"expires_at":null})");
  ASSERT_TRUE(std::holds_alternative<NewToken>(never));
  EXPECT_FALSE(std::get<NewToken>(never).expires_ns);

  EXPECT_EQ(problem_of(read_new_token(R"({"name":"x","scopes":[]})")).message, "scopes must hold at least one scope");
  EXPECT_EQ(problem_of(read_new_token(R"({"name":"x","scopes":["repo:read","repo:read"]})")).message, "scopes must name each scope once");
  EXPECT_EQ(problem_of(read_new_token(R"({"name":"x","scopes":["repo"]})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_token(R"({"name":"x","scopes":"repo:read"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_token(R"({"name":"x","scopes":["repo:read"],"expires_at":"2027-01-31"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_token(R"({"scopes":["repo:read"]})")).message, "name is required");
}

// A .pub file's line as pasted, its one line end taken; ssh-ed25519 and ecdsa-sha2-nistp256 only
// (design, section 6.3), refused without the key echoed.
TEST(ApiModel, ANewKeyIsAPubLineOfAnAcceptedType) {
  const std::string ed25519 = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOxSs7oCgEPFvrG5835qPgJ6m7q0Lt1ENQKnLcWYUt1f";
  for (const std::string& line : {ed25519, ed25519 + " test@ed25519", ed25519 + " test@ed25519\n", ed25519 + "\r\n"}) {
    const auto body = json::to_bytes(json::object{{"title", "laptop"}, {"key", line}});
    const auto read = read_new_key(std::string_view(reinterpret_cast<const char*>(body.data()), body.size()));
    ASSERT_TRUE(std::holds_alternative<NewKey>(read)) << line;
    const auto& key = std::get<NewKey>(read);
    EXPECT_EQ(key.title, "laptop");
    EXPECT_EQ(key.key.type, ssh::KeyType::ed25519);
    EXPECT_EQ(ssh::key_line(key.key.type, key.key.blob), ed25519);
  }
  EXPECT_EQ(problem_of(read_new_key(R"({"key":")" + ed25519 + R"("})")).message, "title is required");
  EXPECT_EQ(problem_of(read_new_key(R"({"title":"t"})")).message, "key is required");
  EXPECT_EQ(problem_of(read_new_key(R"({"title":"t","key":7})")).message, "key must be a string");
  EXPECT_EQ(problem_of(read_new_key(R"({"title":"","key":")" + ed25519 + R"("})")).code, code_invalid);
  for (const std::string& key : {std::string("ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAAAAQE= x"), "restrict " + ed25519, ed25519 + "\\n\\n", std::string("x")}) {
    const auto refused = problem_of(read_new_key(R"({"title":"t","key":")" + key + R"("})"));
    EXPECT_EQ(refused, (Problem{"invalid", "key must be an ssh-ed25519 or ecdsa-sha2-nistp256 public key"})) << key;
  }
}

TEST(ApiModel, AKeyIsShownByItsFingerprintAndItsLineWithoutItsComment) {
  directory::SshKey record;
  const std::string ed25519 = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOxSs7oCgEPFvrG5835qPgJ6m7q0Lt1ENQKnLcWYUt1f";
  const auto key = ssh::parse_key_line(ed25519 + " test@ed25519");
  record.blob = key.blob;
  record.fingerprint = ssh::fingerprint_of(key.blob);
  record.user.bytes.fill(0xab);
  record.title = "laptop";
  record.algorithm = "ssh-ed25519";
  record.created_ns = *parse_rfc3339("2027-01-15T08:00:00Z");
  const auto shown = parsed(key_json(record));
  EXPECT_EQ(shown.at("id").as_string(), dannan::encoding::hex(record.fingerprint));
  EXPECT_EQ(shown.at("id").as_string().size(), 64u);
  EXPECT_EQ(shown.at("fingerprint").as_string(), "SHA256:L1kMpxIhx/NkYuossa3vJkKussqJPvI4iZbQkYqykiE");
  EXPECT_EQ(shown.at("user").as_string(), "abababababababababababababababab");
  EXPECT_EQ(shown.at("title").as_string(), "laptop");
  EXPECT_EQ(shown.at("type").as_string(), "ssh-ed25519");
  EXPECT_EQ(shown.at("key").as_string(), ed25519);
  EXPECT_EQ(shown.at("created_at").as_string(), "2027-01-15T08:00:00Z");
  EXPECT_EQ(shown.as_object().size(), 7u);
}

TEST(ApiModel, ANewRepoIsReadWithItsDefaultsAndItsChoices) {
  const auto read = read_new_repo(R"({"owner":"ada","name":"engine"})");
  ASSERT_TRUE(std::holds_alternative<NewRepo>(read));
  const auto& made = std::get<NewRepo>(read);
  EXPECT_EQ(made.visibility, directory::Visibility::private_);
  EXPECT_EQ(made.default_branch, "main");
  EXPECT_EQ(made.format, git::ObjectFormat::sha1);
  const auto all =
      read_new_repo(R"({"owner":"ada","name":"engine.rs","visibility":"public","description":"d","default_branch":"trunk","object_format":"sha256"})");
  ASSERT_TRUE(std::holds_alternative<NewRepo>(all));
  EXPECT_EQ(std::get<NewRepo>(all), (NewRepo{"ada", "engine.rs", directory::Visibility::public_, "d", "trunk", git::ObjectFormat::sha256}));

  EXPECT_EQ(problem_of(read_new_repo(R"({"owner":"ada","name":"x.git"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_repo(R"({"owner":"ada","name":".."})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_repo(R"({"owner":"ada","name":"x","visibility":"internal"})")).message, "visibility must be \"private\" or \"public\"");
  EXPECT_EQ(problem_of(read_new_repo(R"({"owner":"ada","name":"x","object_format":"md5"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_repo(R"({"owner":"ada","name":"x","default_branch":"a..b"})")).code, code_invalid);
  EXPECT_EQ(problem_of(read_new_repo(R"({"name":"x"})")).message, "owner is required");
}

TEST(ApiModel, TimesAreRfc3339InUtcToTheSecondInOneSpelling) {
  EXPECT_EQ(parse_rfc3339("1970-01-01T00:00:00Z"), 0);
  EXPECT_EQ(parse_rfc3339("2026-12-02T10:00:00Z"), int64_t{1'796'205'600} * 1'000'000'000);
  EXPECT_EQ(rfc3339(int64_t{1'796'205'600} * 1'000'000'000 + 999), "2026-12-02T10:00:00Z");
  EXPECT_EQ(rfc3339(0), "1970-01-01T00:00:00Z");
  EXPECT_EQ(parse_rfc3339("2028-02-29T23:59:59Z"), parse_rfc3339("2028-03-01T00:00:00Z").value() - 1'000'000'000);
  for (const char* text : {"2027-02-29T00:00:00Z", "2026-13-01T00:00:00Z", "2026-12-02T24:00:00Z", "2026-12-02T10:00:00+00:00", "2026-12-02t10:00:00z",
                           "2026-12-02T10:00:00.5Z", "1969-12-31T23:59:59Z", "2026-12-2T10:00:00Z", ""})
    EXPECT_FALSE(parse_rfc3339(text)) << text;
}

TEST(ApiModel, RecordsAreShownWithHexIdsAndATokenNeverWithItsSecret) {
  directory::User user;
  user.id.bytes.fill(0xab);
  user.name = "ada";
  user.admin = true;
  const auto shown = parsed(user_json(user, false));
  EXPECT_EQ(shown.at("id").as_string(), "abababababababababababababababab");
  EXPECT_EQ(shown.at("needs_rename").as_bool(), true);
  EXPECT_EQ(shown.at("state").as_string(), "active");
  EXPECT_EQ(shown.at("created_at").as_string(), "1970-01-01T00:00:00Z");

  directory::Token token;
  token.secret_hash.fill(0x5a);
  token.scopes = {"repo:read"};
  token.name = "laptop";
  const auto token_shown = parsed(token_json(token));
  EXPECT_FALSE(token_shown.as_object().contains("secret_hash"));
  EXPECT_FALSE(token_shown.as_object().contains("token"));
  EXPECT_TRUE(token_shown.at("expires_at").is_null());
  EXPECT_EQ(token_shown.at("scopes").as_array().size(), 1u);
}

TEST(ApiModel, ARepositoryIsShownUnderItsOwnersNameWithItsCloneUrl) {
  directory::Repo repo;
  repo.owner.kind = directory::OwnerKind::org;
  repo.name = "engine";
  repo.visibility = directory::Visibility::public_;
  const auto with = parsed(repo_json(repo, "forge", std::string("https://git.example.org")));
  EXPECT_EQ(with.at("full_name").as_string(), "forge/engine");
  EXPECT_EQ(with.at("owner").at("kind").as_string(), "org");
  EXPECT_EQ(with.at("clone_url").as_string(), "https://git.example.org/forge/engine.git");
  EXPECT_EQ(with.at("visibility").as_string(), "public");
  EXPECT_TRUE(parsed(repo_json(repo, "forge", std::nullopt)).at("clone_url").is_null());
  EXPECT_EQ(parsed(error_json({"conflict", "taken"})).at("error").at("code").as_string(), "conflict");
}

}  // namespace
}  // namespace ilmarinen::api
