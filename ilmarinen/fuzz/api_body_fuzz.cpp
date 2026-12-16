//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A REST API request body as a client sent it, read as each kind of request
// (api/model.h). Nothing may escape: a body is taken or refused. A body taken
// is within the directory's bounds, so the record made from it encodes.

#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/api/model.h"
#include "ilmarinen/auth/token.h"

namespace {

using namespace ilmarinen;

void check(std::span<const uint8_t> data) {
  const std::string_view body(reinterpret_cast<const char*>(data.data()), data.size());
  const auto user_read = api::read_new_user(body);
  const auto token_read = api::read_new_token(body);
  const auto repo_read = api::read_new_repo(body);
  const auto change_read = api::read_repo_change(body);
  const auto user_change_read = api::read_user_change(body);
  if (const auto* user = std::get_if<api::NewUser>(&user_read)) {
    directory::User record;
    record.name = user->name;
    record.full_name = user->full_name;
    record.email = user->email;
    (void)directory::encode(record);
  }
  if (const auto* token = std::get_if<api::NewToken>(&token_read)) {
    directory::Token record;
    record.name = token->name;
    record.scopes = token->scopes;
    record.expires_ns = token->expires_ns;
    (void)directory::encode(record);
    if (token->expires_ns && api::parse_rfc3339(api::rfc3339(*token->expires_ns)) != token->expires_ns)
      throw std::logic_error("a time that does not read back as itself");
  }
  if (const auto* repo = std::get_if<api::NewRepo>(&repo_read)) {
    directory::Repo record;
    record.name = repo->name;
    record.description = repo->description;
    record.default_branch = repo->default_branch;
    (void)directory::encode(record);
    if (!directory::valid_owner_name(repo->owner)) throw std::logic_error("an owner taken that is no name");
  }
  if (const auto* change = std::get_if<api::RepoChange>(&change_read)) {
    directory::Repo record;
    record.name = change->name.value_or("x");
    record.description = change->description.value_or("");
    record.default_branch = change->default_branch.value_or("main");
    (void)directory::encode(record);
  }
  if (const auto* change = std::get_if<api::UserChange>(&user_change_read)) {
    directory::User record;
    record.name = change->name.value_or("x");
    record.full_name = change->full_name.value_or("");
    record.email = change->email.value_or("");
    (void)directory::encode(record);
  }
}

const dannan::fuzz::Registration registration("api_body", check, [] {
  const auto bytes = [](std::string_view text) { return std::vector<uint8_t>(text.begin(), text.end()); };
  return std::vector<std::vector<uint8_t>>{
      bytes(R"({"name":"ada","full_name":"Ada Lovelace","email":"ada@example.org","admin":true})"),
      bytes(R"({"name":"laptop","scopes":["repo:read","repo:write"],"expires_at":"2027-01-31T23:59:59Z"})"),
      bytes(R"({"owner":"ada","name":"engine","visibility":"public","description":"d","default_branch":"trunk","object_format":"sha256"})"),
      bytes(R"({"name":"x","scopes":["admin"],"expires_at":null})"),
      bytes(R"({"name":"mill","visibility":"private","description":"","default_branch":"trunk"})"),
      bytes(R"({"name":"ada","full_name":"","email":"ada@example.org","admin":false,"state":"suspended"})"),
      // Found by this target: a time past int64 nanoseconds, which once overflowed.
      bytes(R"({"name":"laptop","scopes":["repo:read","repo:write"],"expires_at":"4054-01-31T23:59:59Z"})"),
  };
});

}  // namespace
