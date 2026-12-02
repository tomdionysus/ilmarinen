//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/auth/token.h"

#include <algorithm>
#include <utility>

#include "dannan/encoding/base.h"
#include "dannan/identity/crypto.h"

namespace ilmarinen::auth {

namespace encoding = dannan::encoding;
namespace identity = dannan::identity;

namespace {

constexpr size_t id_digits = 32;
constexpr size_t secret_digits = 43;

bool lower_hex(std::string_view text) {
  return std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

}  // namespace

std::optional<TokenText> parse_token(std::string_view text) {
  if (text.size() != token_text_length || !text.starts_with(token_prefix)) return std::nullopt;
  const auto id_text = text.substr(token_prefix.size(), id_digits);
  if (text[token_prefix.size() + id_digits] != '_' || !lower_hex(id_text)) return std::nullopt;
  const auto id = directory::TokenId::parse(id_text);
  if (!id) return std::nullopt;
  const auto secret_text = text.substr(token_prefix.size() + id_digits + 1);
  if (secret_text.size() != secret_digits) return std::nullopt;
  auto secret = encoding::base64url_decode<identity::SecureBuffer>(secret_text, encoding::Padding::none, encoding::Strictness::canonical);
  if (!secret || secret->size() != token_secret_bytes) return std::nullopt;
  return TokenText{*id, identity::Secret(std::move(*secret))};
}

std::array<uint8_t, 32> secret_hash(const identity::Secret& secret) { return identity::sha256(secret.reveal()).bytes; }

MadeToken make_token(const directory::UserId& user, std::string name, std::vector<std::string> scopes, std::optional<int64_t> expires_ns, int64_t now_ns) {
  MadeToken out;
  out.record.id = directory::TokenId::random();
  out.record.user = user;
  out.record.name = std::move(name);
  out.record.scopes = std::move(scopes);
  out.record.expires_ns = expires_ns;
  out.record.created_ns = now_ns;
  const auto secret = identity::Secret::random(token_secret_bytes);
  out.record.secret_hash = secret_hash(secret);
  // The text is built in secure memory: the secret never sits in an ordinary string.
  const std::string head = std::string(token_prefix) + dannan::identity::to_string(out.record.id) + "_";
  const std::string encoded = encoding::base64url(secret.reveal());
  identity::SecureBuffer text(head.begin(), head.end());
  text.insert(text.end(), encoded.begin(), encoded.end());
  out.text = identity::Secret(std::move(text));
  return out;
}

TokenVerdict check_token(const directory::Token& record, const TokenText& presented, int64_t now_ns) {
  const auto hash = secret_hash(presented.secret);
  const bool same = record.id == presented.id && identity::constant_time_equal(hash, record.secret_hash);
  if (!same) return TokenVerdict::wrong;
  if (record.expires_ns && now_ns >= *record.expires_ns) return TokenVerdict::expired;
  return TokenVerdict::good;
}

bool known_scope(std::string_view scope) noexcept { return scope == scope_repo_read || scope == scope_repo_write || scope == scope_admin; }

bool grants_admin(const std::vector<std::string>& scopes) noexcept { return std::find(scopes.begin(), scopes.end(), scope_admin) != scopes.end(); }

std::optional<directory::AccessLevel> scope_level(const std::vector<std::string>& scopes) {
  std::optional<directory::AccessLevel> out;
  for (const auto& scope : scopes) {
    if (scope == scope_repo_write) return directory::AccessLevel::write;
    if (scope == scope_repo_read) out = directory::AccessLevel::read;
  }
  return out;
}

}  // namespace ilmarinen::auth
