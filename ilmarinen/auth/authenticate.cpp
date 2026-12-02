//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/auth/authenticate.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <cctype>
#include <utility>

#include "dannan/encoding/base.h"
#include "ilmarinen/auth/token.h"

namespace ilmarinen::auth {

namespace encoding = dannan::encoding;
namespace identity = dannan::identity;

namespace {

bool scheme_is_basic(std::string_view scheme) {
  constexpr std::string_view basic = "basic";
  return scheme.size() == basic.size() &&
         std::equal(scheme.begin(), scheme.end(), basic.begin(), [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; });
}

void post(const boost::asio::any_io_executor& executor, std::function<void(Authenticated)> done, Authenticated value) {
  boost::asio::post(executor, [done = std::move(done), value = std::move(value)]() mutable { done(std::move(value)); });
}

Authenticated refused(std::string why) {
  Authenticated out;
  out.result = Authenticated::Result::refused;
  out.why = std::move(why);
  return out;
}

Authenticated failed(std::string why) {
  Authenticated out;
  out.result = Authenticated::Result::failed;
  out.why = std::move(why);
  return out;
}

}  // namespace

std::optional<BasicCredentials> parse_basic(std::string_view field) {
  if (field.size() > basic_field_max) return std::nullopt;
  const auto space = field.find(' ');
  if (space == std::string_view::npos || !scheme_is_basic(field.substr(0, space))) return std::nullopt;
  const auto encoded = field.substr(space + 1);
  auto decoded = encoding::base64_decode<identity::SecureBuffer>(encoded, encoding::Strictness::canonical);
  if (!decoded) return std::nullopt;
  const auto colon = std::find(decoded->begin(), decoded->end(), uint8_t{':'});
  if (colon == decoded->end()) return std::nullopt;
  BasicCredentials out;
  out.user.assign(decoded->begin(), colon);
  out.password = identity::Secret(std::span<const uint8_t>(&*colon + 1, static_cast<size_t>(decoded->end() - colon - 1)));
  identity::cleanse(std::span<uint8_t>(decoded->data(), decoded->size()));
  return out;
}

void authenticate(std::shared_ptr<const directory::Directory> directory, std::optional<std::string_view> field, int64_t now_ns,
                  std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(Authenticated)> done) {
  if (!field) {
    Authenticated out;
    out.result = Authenticated::Result::anonymous;
    post(executor, std::move(done), std::move(out));
    return;
  }
  auto credentials = parse_basic(*field);
  if (!credentials) return post(executor, std::move(done), refused("the Authorization field is not HTTP Basic"));
  const auto password = credentials->password.reveal();
  auto token = parse_token(std::string_view(reinterpret_cast<const char*>(password.data()), password.size()));
  if (!token) return post(executor, std::move(done), refused("the password is not a personal access token"));

  const auto id = token->id;
  auto presented = std::make_shared<TokenText>(std::move(*token));
  directory->token(
      id, deadline, executor, [directory, presented, now_ns, deadline, executor, done = std::move(done)](directory::Found<directory::Token> read) mutable {
        if (!read.finished) return done(failed("the token could not be read: " + read.why));
        if (!read.value) return done(refused("no such token"));
        const auto verdict = check_token(*read.value, *presented, now_ns);
        if (verdict == TokenVerdict::wrong) return done(refused("the token does not match"));
        if (verdict == TokenVerdict::expired) return done(refused("the token has expired"));
        const auto scope = scope_level(read.value->scopes);
        directory->user(read.value->user, deadline, executor, [scope, done = std::move(done)](directory::Found<directory::Named<directory::User>> user) {
          if (!user.finished) return done(failed("the token's user could not be read: " + user.why));
          if (!user.value) return done(refused("the token's user is gone"));
          if (user.value->entry.record.state != directory::UserState::active) return done(refused("the token's user is suspended"));
          if (!user.value->holds_name) return done(refused("the token's user must be renamed before signing in"));
          Authenticated out;
          out.result = Authenticated::Result::user;
          out.user = user.value->entry.record;
          out.scope = scope;
          done(std::move(out));
        });
      });
}

}  // namespace ilmarinen::auth
