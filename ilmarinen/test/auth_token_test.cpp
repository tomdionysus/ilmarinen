//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Personal access tokens and HTTP Basic (design, sections 5 and 6.1;
// RFC 7617): a token made is read back from its text and checks against its
// record, which keeps only its secret's SHA-256; another secret, another id
// or a past expiry does not. A text is a token's in exactly one spelling, and
// anything else is refused. Basic is the scheme in any case, one space and
// canonical base64 of "user:password"; anything else is no credentials.
// Scopes cap what a token reaches.

#include <gtest/gtest.h>

#include <cctype>
#include <span>
#include <string>
#include <string_view>

#include "dannan/encoding/base.h"
#include "ilmarinen/auth/authenticate.h"
#include "ilmarinen/auth/token.h"

namespace ilmarinen::auth {
namespace {

std::string text_of(const dannan::identity::Secret& secret) {
  const auto bytes = secret.reveal();
  return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

std::string basic(std::string_view credentials) {
  return "Basic " + dannan::encoding::base64(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(credentials.data()), credentials.size()));
}

constexpr int64_t now = 1'800'000'000'000'000'000;

TEST(AuthToken, AMadeTokenIsReadFromItsTextAndChecksAgainstItsRecord) {
  const auto user = directory::UserId::random();
  const auto made = make_token(user, "laptop", {std::string(scope_repo_write)}, std::nullopt, now);
  const auto text = text_of(made.text);
  EXPECT_EQ(text.size(), token_text_length);
  EXPECT_TRUE(text.starts_with("ilm_" + dannan::identity::to_string(made.record.id) + "_"));
  EXPECT_EQ(made.record.user, user);
  EXPECT_EQ(made.record.created_ns, now);

  const auto parsed = parse_token(text);
  ASSERT_TRUE(parsed);
  EXPECT_EQ(parsed->id, made.record.id);
  EXPECT_EQ(secret_hash(parsed->secret), made.record.secret_hash);
  EXPECT_EQ(check_token(made.record, *parsed, now), TokenVerdict::good);
}

TEST(AuthToken, AnotherSecretOrIdIsWrongAndAPastExpiryIsExpired) {
  const auto user = directory::UserId::random();
  auto made = make_token(user, "t", {}, now + 10, now);
  const auto other = make_token(user, "u", {}, std::nullopt, now);
  const auto mine = parse_token(text_of(made.text));
  const auto theirs = parse_token(text_of(other.text));
  ASSERT_TRUE(mine && theirs);
  EXPECT_EQ(check_token(made.record, *theirs, now), TokenVerdict::wrong);
  // The same secret under another id is not the token either.
  auto moved = made.record;
  moved.id = directory::TokenId::random();
  EXPECT_EQ(check_token(moved, *mine, now), TokenVerdict::wrong);
  EXPECT_EQ(check_token(made.record, *mine, now + 9), TokenVerdict::good);
  EXPECT_EQ(check_token(made.record, *mine, now + 10), TokenVerdict::expired);
}

TEST(AuthToken, OnlyOneSpellingIsAToken) {
  const auto text = text_of(make_token(directory::UserId::random(), "t", {}, std::nullopt, now).text);
  ASSERT_TRUE(parse_token(text));
  EXPECT_FALSE(parse_token(""));
  EXPECT_FALSE(parse_token(text.substr(0, text.size() - 1)));
  EXPECT_FALSE(parse_token(text + "A"));
  EXPECT_FALSE(parse_token("ghp_" + text.substr(4)));
  // The id's hex in upper case.
  std::string upper = text;
  for (size_t i = 4; i < 36; ++i) upper[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(upper[i])));
  if (upper != text) {
    EXPECT_FALSE(parse_token(upper));
  }
  std::string separator = text;
  separator[36] = '-';
  EXPECT_FALSE(parse_token(separator));
  // A secret character outside base64url, and the two trailing bits an encoder leaves zero set
  // (43 symbols carry 258 bits for 256).
  std::string outside = text;
  outside.back() = '+';
  EXPECT_FALSE(parse_token(outside));
  std::string trailing = text;
  const std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  trailing.back() = alphabet[alphabet.find(trailing.back()) | 3];
  EXPECT_FALSE(parse_token(trailing));
}

TEST(AuthToken, ScopesCapTheToken) {
  EXPECT_FALSE(scope_level({}));
  EXPECT_FALSE(scope_level({"admin"}));
  EXPECT_EQ(scope_level({std::string(scope_repo_read)}), directory::AccessLevel::read);
  EXPECT_EQ(scope_level({std::string(scope_repo_read), std::string(scope_repo_write)}), directory::AccessLevel::write);
}

TEST(AuthBasic, BasicIsTheSchemeInAnyCaseAndCanonicalBase64OfUserAndPassword) {
  const auto read = parse_basic(basic("someone:pass:word"));
  ASSERT_TRUE(read);
  EXPECT_EQ(read->user, "someone");
  EXPECT_EQ(text_of(read->password), "pass:word");
  auto lower = basic("a:b");
  lower.replace(0, 5, "bAsIc");
  EXPECT_TRUE(parse_basic(lower));
  const auto empty = parse_basic(basic(":"));
  ASSERT_TRUE(empty);
  EXPECT_EQ(empty->password.size(), 0u);
}

TEST(AuthBasic, AnythingElseIsNoCredentials) {
  EXPECT_FALSE(parse_basic(""));
  EXPECT_FALSE(parse_basic("Bearer abc"));
  EXPECT_FALSE(parse_basic(basic("no colon")));
  EXPECT_TRUE(parse_basic("Basic YTpi"));        // "a:b" needs no padding
  EXPECT_TRUE(parse_basic("Basic YTpiYw=="));    // "a:bc"
  EXPECT_FALSE(parse_basic("Basic YTpiYw"));     // its padding missing
  EXPECT_FALSE(parse_basic("Basic  YTpiYw=="));  // two spaces
  EXPECT_FALSE(parse_basic("Basic YTpi Yw=="));
  EXPECT_FALSE(parse_basic(basic(std::string(basic_field_max, 'a') + ":b")));
}

TEST(AuthToken, AdminIsAKnownScopeThatReachesNoRepository) {
  for (const auto scope : {scope_repo_read, scope_repo_write, scope_admin}) EXPECT_TRUE(known_scope(scope)) << scope;
  for (const char* scope : {"repo", "Admin", "repo:admin", ""}) EXPECT_FALSE(known_scope(scope)) << scope;
  EXPECT_TRUE(grants_admin({std::string(scope_repo_read), std::string(scope_admin)}));
  EXPECT_FALSE(grants_admin({std::string(scope_repo_write)}));
  EXPECT_FALSE(scope_level({std::string(scope_admin)}));
}

TEST(AuthBearer, BearerIsTheSchemeInAnyCaseAndTheTokenAfterOneSpace) {
  const auto read = parse_bearer("Bearer ilm_abc");
  ASSERT_TRUE(read);
  EXPECT_EQ(text_of(*read), "ilm_abc");
  EXPECT_TRUE(parse_bearer("bEARER x"));
  EXPECT_FALSE(parse_bearer("Basic YTpi"));
  EXPECT_FALSE(parse_bearer("Bearer"));
  EXPECT_FALSE(parse_bearer("Bearer " + std::string(basic_field_max, 'a')));
}

}  // namespace
}  // namespace ilmarinen::auth
