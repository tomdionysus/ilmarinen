//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A personal access token (design, sections 5 and 6.1): what a git client
// gives as the password of HTTP Basic, and the REST API as a bearer. Its text
// is "ilm_", the token's id in 32 lower-case hex digits, "_", and 32 random
// bytes in unpadded base64url (43 characters): 80 characters, one spelling
// per token. The directory keeps only the SHA-256 of the 32 bytes
// (`token/<id>`), so the text is shown once, when the token is made, and
// a token is checked by its id's record, the hash compared in constant time.
//
// Scopes say what the token may do of what its user may: `repo:read`
// fetches, `repo:write` pushes and fetches; `admin` administers the cluster
// through the REST API, for a user who is an administrator, and reaches no
// repository by itself. A token holds at most its user's access; with
// neither repo scope it reaches no repository.
//
// Pure: waits on nothing; thread-safe. The secret parts are Dannan's Secret,
// in locked memory, never text.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/identity/secure_memory.h"
#include "ilmarinen/directory/records.h"

namespace ilmarinen::auth {

inline constexpr std::string_view token_prefix = "ilm_";
inline constexpr size_t token_secret_bytes = 32;
// "ilm_" + 32 + "_" + 43.
inline constexpr size_t token_text_length = 80;

inline constexpr std::string_view scope_repo_read = "repo:read";
inline constexpr std::string_view scope_repo_write = "repo:write";
inline constexpr std::string_view scope_admin = "admin";

// Whether `scope` is one of the three.
bool known_scope(std::string_view scope) noexcept;
// Whether the scopes hold `admin`.
bool grants_admin(const std::vector<std::string>& scopes) noexcept;

// A token's text, read: its id and its secret.
struct TokenText {
  directory::TokenId id;
  dannan::identity::Secret secret;
};

// The text as a token's, or nothing for anything that is not exactly one:
// another length, prefix or separator, an id that is not 32 lower-case hex
// digits, a secret that is not the canonical base64url of 32 bytes.
std::optional<TokenText> parse_token(std::string_view text);

// The SHA-256 the directory keeps for a token's secret.
std::array<uint8_t, 32> secret_hash(const dannan::identity::Secret& secret);

// A token made: its record, for the directory, and its text, shown once.
struct MadeToken {
  directory::Token record;
  dannan::identity::Secret text;
};

// A fresh token for `user`, its id and secret random. `now_ns` and
// `expires_ns` are wall-clock nanoseconds since the Unix epoch.
MadeToken make_token(const directory::UserId& user, std::string name, std::vector<std::string> scopes, std::optional<int64_t> expires_ns, int64_t now_ns);

enum class TokenVerdict : uint8_t { good, wrong, expired };

// Whether `presented` is the token `record` keeps, at wall-clock `now_ns`:
// wrong for another id or secret, expired at or past its expiry.
TokenVerdict check_token(const directory::Token& record, const TokenText& presented, int64_t now_ns);

// The most access the token's scopes allow on any repository: none with
// neither repo scope.
std::optional<directory::AccessLevel> scope_level(const std::vector<std::string>& scopes);

}  // namespace ilmarinen::auth
