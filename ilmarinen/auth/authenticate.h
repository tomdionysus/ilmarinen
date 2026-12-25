//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Who a request is (design, sections 5, 6.1 and 7): no Authorization field is
// anonymous; HTTP Basic (RFC 7617) whose password is a personal access token
// (auth/token.h) is that token's user, the user name ignored, as GitHub's;
// so is a Bearer token (RFC 6750), as the REST API is called.
// The token is read from the directory by its id and checked; its user must
// be active and hold its name (a user whose name was taken twice across a
// split is refused sign-in until renamed, section 5).
//
// The field is untrusted input: bounded (basic_field_max), and anything that
// is not Basic with a token's text is refused, never guessed at. The
// password is decoded into locked memory and never logged; a refusal's
// reason names no value.
//
// Contract. Completes on the caller's executor exactly once, never inline, by
// the deadline; waits on the directory's reads. `refused` is the client's
// fault (401); `failed` is a read that could not happen (503).

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/identity/secure_memory.h"
#include "ilmarinen/directory/directory.h"

namespace ilmarinen::auth {

// The longest Authorization field read: a token's Basic is about 120 bytes.
inline constexpr size_t basic_field_max = 1024;

struct BasicCredentials {
  std::string user;
  dannan::identity::Secret password;
};

// An Authorization field's Basic credentials: the scheme case-insensitive,
// one space, padded base64 of "user:password". Nothing for any other scheme,
// a field past basic_field_max, base64 that is not canonical, or no colon.
std::optional<BasicCredentials> parse_basic(std::string_view field);

// An Authorization field's Bearer token: the scheme case-insensitive, one
// space, the token's text. Nothing for any other scheme or a field past
// basic_field_max.
std::optional<dannan::identity::Secret> parse_bearer(std::string_view field);

struct Authenticated {
  enum class Result : uint8_t { anonymous, user, refused, failed };
  Result result = Result::failed;
  // With `user`: the user and the most the token's scopes allow.
  std::optional<directory::User> user;
  std::optional<directory::AccessLevel> scope;
  // The user is an administrator and the token's scopes hold `admin`.
  bool administer = false;
  // With `user`: the token's scopes, as its record names them.
  std::vector<std::string> scopes;
  // With `user`: when the token expires, wall-clock nanoseconds since the Unix
  // epoch; none for a token that never does.
  std::optional<int64_t> expires_ns;
  std::string why;
};

// `field`: the request's Authorization field, none when absent. `now_ns`:
// wall-clock nanoseconds since the Unix epoch, for the token's expiry.
void authenticate(std::shared_ptr<const directory::Directory> directory, std::optional<std::string_view> field, int64_t now_ns,
                  std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Authenticated)> done);

// The same, by a token's text alone, as the administration API's kit hands it
// on: never anonymous. `text` is read before this returns.
void authenticate_token(std::shared_ptr<const directory::Directory> directory, std::string_view text, int64_t now_ns, std::chrono::milliseconds deadline,
                        boost::asio::any_io_executor executor, std::function<void(Authenticated)> done);

}  // namespace ilmarinen::auth
