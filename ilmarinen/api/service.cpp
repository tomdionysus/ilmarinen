//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/api/service.h"

#include <algorithm>
#include <array>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <cctype>
#include <functional>
#include <utility>
#include <variant>

#include "dannan/encoding/base.h"
#include "dannan/identity/random_id.h"
#include "ilmarinen/access/access.h"
#include "ilmarinen/api/model.h"
#include "ilmarinen/auth/authenticate.h"
#include "ilmarinen/auth/token.h"

namespace ilmarinen::api {

namespace bhttp = boost::beast::http;
using dannan::http::Exchange;
using dannan::http::Headers;
using dannan::http::Status;
using directory::AccessLevel;

namespace {

std::optional<std::string_view> field(const dannan::http::Request& head, std::string_view name) {
  const auto it = head.find(boost::beast::string_view(name.data(), name.size()));
  if (it == head.end()) return std::nullopt;
  const auto value = it->value();
  return std::string_view(value.data(), value.size());
}

// "application/json", in any case, with or without parameters.
bool is_json(std::optional<std::string_view> type) {
  if (!type) return false;
  auto media = type->substr(0, type->find(';'));
  while (!media.empty() && media.back() == ' ') media.remove_suffix(1);
  constexpr std::string_view json_type = "application/json";
  return media.size() == json_type.size() &&
         std::equal(media.begin(), media.end(), json_type.begin(), [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; });
}

// An id in a path: 32 lower-case hex digits, the one spelling the API gives.
template <class Id>
std::optional<Id> id_in_path(const std::string& text) {
  if (text.size() != 32 || !std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); })) return std::nullopt;
  return Id::parse(text);
}

// A key in a path: its SHA-256 fingerprint in 64 lower-case hex digits, the
// one spelling the API gives.
std::optional<std::array<uint8_t, 32>> key_in_path(const std::string& text) {
  if (text.size() != 64 || !std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); })) return std::nullopt;
  const auto bytes = dannan::encoding::unhex(text);
  if (!bytes || bytes->size() != 32) return std::nullopt;
  std::array<uint8_t, 32> out{};
  std::copy(bytes->begin(), bytes->end(), out.begin());
  return out;
}

Status status_of(const Problem& problem) { return problem.code == code_malformed ? Status::bad_request : Status::unprocessable_entity; }

}  // namespace

// One request, from its authentication to its answer.
struct ApiService::Call : std::enable_shared_from_this<ApiService::Call> {
  std::shared_ptr<ApiService> service;
  std::shared_ptr<Exchange> exchange;
  boost::asio::any_io_executor strand;
  std::optional<directory::User> user;
  std::optional<AccessLevel> scope;
  bool administer = false;

  const ApiOptions& options() const { return service->_options; }
  const std::shared_ptr<const directory::Directory>& names() const { return service->_directory; }
  const dannan::status::ScopedLogger& log() const { return service->_log; }

  void send(Status status, const json::value& body, Headers headers = {}) {
    dannan::http::Response response;
    response.status = status;
    response.headers = std::move(headers);
    response.headers.set(bhttp::field::content_type, "application/json");
    response.headers.set(bhttp::field::cache_control, "no-store");
    const auto bytes = json::to_bytes(body);
    response.body.assign(bytes.begin(), bytes.end());
    exchange->respond(std::move(response));
  }
  void problem(Status status, std::string_view code, std::string message, Headers headers = {}) {
    send(status, error_json({std::string(code), std::move(message)}), std::move(headers));
  }
  void unavailable(const std::string& why) {
    log().warn(std::string(exchange->head().method_string()) + " " + exchange->path() + " answered 503: " + why);
    Headers headers;
    headers.set(bhttp::field::retry_after, std::to_string(options().retry_after.count()));
    problem(Status::service_unavailable, code_unavailable, "this node cannot answer now; try again", std::move(headers));
  }
  void unauthenticated() {
    Headers headers;
    headers.set(bhttp::field::www_authenticate, "Bearer realm=\"Ilmarinen\"");
    problem(Status::unauthorized, code_unauthenticated, "a personal access token is required", std::move(headers));
  }
  void not_found(std::string what) { problem(Status::not_found, code_not_found, std::move(what) + " not found"); }
  void forbidden(std::string what) { problem(Status::forbidden, code_forbidden, std::move(what)); }

  // Who asks: `then` runs for a user, or for anonymous when `anonymous` may.
  void authenticate(bool anonymous, std::function<void()> then) {
    auth::authenticate(names(), field(exchange->head(), "Authorization"), service->now_ns(), options().lookup, strand,
                       [self = shared_from_this(), anonymous, then = std::move(then)](auth::Authenticated who) {
                         using Result = auth::Authenticated::Result;
                         if (who.result == Result::failed) return self->unavailable(who.why);
                         if (who.result == Result::refused) {
                           self->log().info(self->exchange->path() + ": " + who.why);
                           return self->unauthenticated();
                         }
                         if (who.result == Result::anonymous && !anonymous) return self->unauthenticated();
                         self->user = std::move(who.user);
                         self->scope = who.scope;
                         self->administer = who.administer;
                         then();
                       });
  }

  // The request's body, as JSON's text.
  void body(std::function<void(std::string)> then) {
    if (!is_json(field(exchange->head(), "Content-Type")))
      return problem(Status::unsupported_media_type, code_unsupported, "the request body must be application/json");
    exchange->read_whole(body_max, [self = shared_from_this(), then = std::move(then)](std::optional<std::string> got, std::string why) {
      boost::asio::post(self->strand, [self, got = std::move(got), why = std::move(why), then] {
        if (!got) return self->log().info(self->exchange->path() + ": the body was not read: " + why);
        then(*got);
      });
    });
  }

  // `T`'s request read from the body, or the problem answered.
  template <class T>
  bool take(Read<T>& read, T& out) {
    if (auto* refused = std::get_if<Problem>(&read)) {
      problem(status_of(*refused), refused->code, refused->message);
      return false;
    }
    out = std::move(std::get<T>(read));
    return true;
  }

  bool is_self(const directory::UserId& id) const { return user && user->id == id; }

  // The owner's name, read: none when the owner is gone.
  void owner_name(const directory::Owner& owner, std::function<void(std::optional<std::string>)> then) {
    auto fail = [self = shared_from_this()](const std::string& why) { self->unavailable("the owner could not be read: " + why); };
    if (owner.kind == directory::OwnerKind::user) {
      directory::UserId id;
      id.bytes = owner.id;
      return names()->user(id, options().lookup, strand, [fail, then = std::move(then)](directory::Found<directory::Named<directory::User>> found) {
        if (!found.finished) return fail(found.why);
        then(found.value ? std::optional<std::string>(found.value->entry.record.name) : std::nullopt);
      });
    }
    directory::OrgId id;
    id.bytes = owner.id;
    names()->org(id, options().lookup, strand, [fail, then = std::move(then)](directory::Found<directory::Named<directory::Org>> found) {
      if (!found.finished) return fail(found.why);
      then(found.value ? std::optional<std::string>(found.value->entry.record.name) : std::nullopt);
    });
  }

  void create_user() {
    if (!administer) return forbidden("only an administrator's admin token makes users");
    body([self = shared_from_this()](std::string text) {
      auto read = read_new_user(text);
      NewUser asked;
      if (!self->take(read, asked)) return;
      directory::User made;
      made.id = directory::UserId::random();
      made.name = asked.name;
      made.full_name = asked.full_name;
      made.email = asked.email;
      made.admin = asked.admin;
      made.created_ns = self->service->now_ns();
      self->names()->create_user(made, self->options().write, self->strand, [self, made](directory::Written written) {
        if (written.outcome == directory::Written::Outcome::conflict)
          return self->problem(Status::conflict, code_conflict, "the name " + made.name + " is taken");
        if (!written.done()) return self->unavailable("the user could not be written: " + written.why);
        self->log().info("user " + made.name + " made" + (made.admin ? ", an administrator" : ""));
        Headers headers;
        headers.set(bhttp::field::location, "/api/v1/users/" + dannan::identity::to_string(made.id));
        self->send(Status::created, user_json(made, true), std::move(headers));
      });
    });
  }

  void get_user() {
    const auto id = id_in_path<directory::UserId>(exchange->parameters().at("id"));
    if (!id || !(administer || is_self(*id))) return not_found("user");
    names()->user(*id, options().lookup, strand, [self = shared_from_this()](directory::Found<directory::Named<directory::User>> found) {
      if (!found.finished) return self->unavailable("the user could not be read: " + found.why);
      if (!found.value) return self->not_found("user");
      self->send(Status::ok, user_json(found.value->entry.record, found.value->holds_name));
    });
  }

  void create_token() {
    const auto id = id_in_path<directory::UserId>(exchange->parameters().at("id"));
    if (!id || !(administer || is_self(*id))) return not_found("user");
    if (!administer) return forbidden("only an administrator's admin token makes tokens");
    body([self = shared_from_this(), id = *id](std::string text) {
      auto read = read_new_token(text);
      NewToken asked;
      if (!self->take(read, asked)) return;
      const auto now = self->service->now_ns();
      if (asked.expires_ns && *asked.expires_ns <= now) return self->problem(Status::unprocessable_entity, code_invalid, "expires_at must be in the future");
      self->names()->user(id, self->options().lookup, self->strand, [self, id, asked, now](directory::Found<directory::Named<directory::User>> found) {
        if (!found.finished) return self->unavailable("the user could not be read: " + found.why);
        if (!found.value) return self->not_found("user");
        if (auth::grants_admin(asked.scopes) && !found.value->entry.record.admin)
          return self->problem(Status::unprocessable_entity, code_invalid, "scopes may hold admin only for an administrator");
        auto made = std::make_shared<auth::MadeToken>(auth::make_token(id, asked.name, asked.scopes, asked.expires_ns, now));
        self->names()->add_token(made->record, self->options().write, self->strand, [self, made](directory::Written written) {
          if (!written.done()) return self->unavailable("the token could not be written: " + written.why + written.conflict);
          const auto token_id = dannan::identity::to_string(made->record.id);
          self->log().info("token " + token_id + " made for user " + dannan::identity::to_string(made->record.user));
          auto shown = token_json(made->record);
          const auto secret = made->text.reveal();
          shown.as_object()["token"] = json::string(std::string_view(reinterpret_cast<const char*>(secret.data()), secret.size()));
          Headers headers;
          headers.set(bhttp::field::location, "/api/v1/users/" + dannan::identity::to_string(made->record.user) + "/tokens/" + token_id);
          self->send(Status::created, shown, std::move(headers));
        });
      });
    });
  }

  void delete_token() {
    const auto& parameters = exchange->parameters();
    const auto id = id_in_path<directory::UserId>(parameters.at("id"));
    const auto token = id_in_path<directory::TokenId>(parameters.at("token"));
    if (!id || !token || !(administer || is_self(*id))) return not_found("token");
    names()->token(*token, options().lookup, strand, [self = shared_from_this(), id = *id, token = *token](directory::Found<directory::Token> found) {
      if (!found.finished) return self->unavailable("the token could not be read: " + found.why);
      if (!found.value || found.value->user != id) return self->not_found("token");
      self->names()->remove_token(token, self->options().write, self->strand, [self, token](directory::Written written) {
        if (!written.done()) return self->unavailable("the token could not be removed: " + written.why);
        self->log().info("token " + dannan::identity::to_string(token) + " revoked");
        dannan::http::Response response;
        response.status = Status::no_content;
        self->exchange->respond(std::move(response));
      });
    });
  }

  void create_key() {
    const auto id = id_in_path<directory::UserId>(exchange->parameters().at("id"));
    if (!id || !(administer || is_self(*id))) return not_found("user");
    if (!administer) return forbidden("only an administrator's admin token adds keys");
    body([self = shared_from_this(), id = *id](std::string text) {
      auto read = read_new_key(text);
      NewKey asked;
      if (!self->take(read, asked)) return;
      self->names()->user(id, self->options().lookup, self->strand, [self, id, asked](directory::Found<directory::Named<directory::User>> found) {
        if (!found.finished) return self->unavailable("the user could not be read: " + found.why);
        if (!found.value) return self->not_found("user");
        directory::SshKey made;
        made.fingerprint = ssh::fingerprint_of(asked.key.blob);
        made.user = id;
        made.title = asked.title;
        made.algorithm = std::string(ssh::key_type_name(asked.key.type));
        made.blob.assign(asked.key.blob.begin(), asked.key.blob.end());
        made.created_ns = self->service->now_ns();
        self->names()->add_key(made, self->options().write, self->strand, [self, made](directory::Written written) {
          // Whose key it is, is not said: a key names no one to another.
          if (written.outcome == directory::Written::Outcome::conflict) return self->problem(Status::conflict, code_conflict, "the key is already held");
          if (!written.done()) return self->unavailable("the key could not be written: " + written.why);
          const auto key_id = dannan::encoding::hex(made.fingerprint);
          self->log().info("key " + ssh::fingerprint_text(made.fingerprint) + " added for user " + dannan::identity::to_string(made.user));
          Headers headers;
          headers.set(bhttp::field::location, "/api/v1/users/" + dannan::identity::to_string(made.user) + "/keys/" + key_id);
          self->send(Status::created, key_json(made), std::move(headers));
        });
      });
    });
  }

  // The key, when it is the user's and the caller may see it; `then` runs for
  // it, and anything else is a 404.
  void users_key(std::function<void(directory::SshKey)> then) {
    const auto& parameters = exchange->parameters();
    const auto id = id_in_path<directory::UserId>(parameters.at("id"));
    const auto key = key_in_path(parameters.at("key"));
    if (!id || !key || !(administer || is_self(*id))) return not_found("key");
    names()->key(*key, options().lookup, strand, [self = shared_from_this(), id = *id, then = std::move(then)](directory::Found<directory::SshKey> found) {
      if (!found.finished) return self->unavailable("the key could not be read: " + found.why);
      if (!found.value || found.value->user != id) return self->not_found("key");
      then(std::move(*found.value));
    });
  }

  void get_key() {
    users_key([self = shared_from_this()](directory::SshKey key) { self->send(Status::ok, key_json(key)); });
  }

  void delete_key() {
    users_key([self = shared_from_this()](directory::SshKey key) {
      self->names()->remove_key(key.fingerprint, self->options().write, self->strand, [self, key](directory::Written written) {
        if (!written.done()) return self->unavailable("the key could not be removed: " + written.why);
        self->log().info("key " + ssh::fingerprint_text(key.fingerprint) + " removed");
        dannan::http::Response response;
        response.status = Status::no_content;
        self->exchange->respond(std::move(response));
      });
    });
  }

  void create_repo() {
    body([self = shared_from_this()](std::string text) {
      auto read = read_new_repo(text);
      NewRepo asked;
      if (!self->take(read, asked)) return;
      self->names()->owner(asked.owner, self->options().lookup, self->strand, [self, asked](directory::Found<directory::Owner> owner) {
        if (!owner.finished) return self->unavailable("the owner could not be read: " + owner.why);
        if (!owner.value) return self->problem(Status::unprocessable_entity, code_invalid, "owner names no user or organisation");
        const bool writes = self->scope && *self->scope >= AccessLevel::write;
        if (self->administer) return self->found_repo(asked, *owner.value);
        if (owner.value->kind == directory::OwnerKind::user) {
          if (!(self->user && self->user->id.bytes == owner.value->id) || !writes)
            return self->forbidden("a repository is made by its owner with a repo:write token, or by an administrator");
          return self->found_repo(asked, *owner.value);
        }
        directory::OrgId org;
        org.bytes = owner.value->id;
        self->names()->member(org, self->user->id, self->options().lookup, self->strand,
                              [self, asked, at = *owner.value, writes](directory::Found<directory::Member> member) {
                                if (!member.finished) return self->unavailable("the membership could not be read: " + member.why);
                                if (!member.value || member.value->role != directory::OrgRole::owner || !writes)
                                  return self->forbidden("an organisation's repository is made by its owners with a repo:write token, or by an administrator");
                                self->found_repo(asked, at);
                              });
      });
    });
  }

  // Founds the repository in its shard, then names it in the directory.
  void found_repo(const NewRepo& asked, const directory::Owner& owner) {
    const auto repositories = service->repositories();
    if (!repositories) return unavailable("the shard spaces are not open yet");
    directory::Repo made;
    made.id = directory::RepoId::random();
    made.owner = owner;
    made.name = asked.name;
    made.visibility = asked.visibility;
    made.description = asked.description;
    made.default_branch = asked.default_branch;
    made.format = asked.format;
    made.created_ns = service->now_ns();
    repositories->commit({repo::CreateRepo{made.id, repo::Meta{made.format, "refs/heads/" + made.default_branch}}}, false, options().write, strand,
                         [self = shared_from_this(), made](repo::Committed committed) {
                           if (!committed.done()) return self->unavailable("the repository's shard did not hold it: " + committed.why);
                           self->names()->create_repo(made, self->options().write, self->strand, [self, made](directory::Written written) {
                             if (written.outcome == directory::Written::Outcome::conflict)
                               return self->problem(Status::conflict, code_conflict, "the owner already has a repository named " + made.name);
                             if (!written.done()) return self->unavailable("the repository could not be named: " + written.why);
                             self->owner_name(made.owner, [self, made](std::optional<std::string> name) {
                               self->log().info("repository " + name.value_or("?") + "/" + made.name + " made");
                               Headers headers;
                               headers.set(bhttp::field::location, "/api/v1/repos/" + dannan::identity::to_string(made.id));
                               self->send(Status::created, repo_json(made, name.value_or(""), self->options().public_url), std::move(headers));
                             });
                           });
                         });
  }

  void get_repo() {
    const auto id = id_in_path<directory::RepoId>(exchange->parameters().at("id"));
    if (!id) return user ? not_found("repository") : unauthenticated();
    // An administrator's admin token sees every repository here; through git it reaches none.
    access::resolve(names(), *id, user, administer ? std::optional<AccessLevel>(AccessLevel::admin) : scope, options().lookup, strand,
                    [self = shared_from_this()](access::Resolved resolved) {
                      if (!resolved.finished) return self->unavailable(resolved.why);
                      if (!resolved.repo || !resolved.level) return self->user ? self->not_found("repository") : self->unauthenticated();
                      const auto made = resolved.repo->record;
                      self->owner_name(made.owner, [self, made](std::optional<std::string> owner) {
                        if (!owner) return self->not_found("repository");
                        self->send(Status::ok, repo_json(made, *owner, self->options().public_url));
                      });
                    });
  }

  // Administrators only: anyone else is told the repository is not there.
  void get_copies() {
    const auto id = id_in_path<directory::RepoId>(exchange->parameters().at("id"));
    if (!user) return unauthenticated();
    if (!id || !administer) return not_found("repository");
    auto census = service->census();
    if (!census) return unavailable("the shard spaces are not open yet");
    access::resolve(names(), *id, user, AccessLevel::admin, options().lookup, strand,
                    [self = shared_from_this(), id = *id, census = std::move(census)](access::Resolved resolved) {
                      if (!resolved.finished) return self->unavailable(resolved.why);
                      if (!resolved.repo || !resolved.level) return self->not_found("repository");
                      census->count(id, self->options().census, self->strand, [self, id](repo::Census counted) {
                        if (!counted.finished) return self->unavailable("the copy census did not finish: " + counted.why);
                        self->send(Status::ok, copies_json(id, counted));
                      });
                    });
  }
};

std::shared_ptr<ApiService> ApiService::make(std::shared_ptr<const directory::Directory> directory, boost::asio::any_io_executor executor, ApiOptions options,
                                             dannan::status::ScopedLogger log, const dannan::contract::WallClock* wall) {
  return std::make_shared<ApiService>(std::move(directory), std::move(executor), std::move(options), std::move(log), wall);
}

ApiService::ApiService(std::shared_ptr<const directory::Directory> directory, boost::asio::any_io_executor executor, ApiOptions options,
                       dannan::status::ScopedLogger log, const dannan::contract::WallClock* wall)
    : _directory(std::move(directory)), _executor(std::move(executor)), _options(std::move(options)), _log(std::move(log)), _wall(wall) {}

void ApiService::serve_repositories(std::shared_ptr<const repo::Repositories> repositories, std::shared_ptr<const repo::CopyCensus> census) {
  dannan::contract::Lock lock(_mutex);
  _repositories = std::move(repositories);
  _census = std::move(census);
}

std::shared_ptr<const repo::CopyCensus> ApiService::census() const {
  dannan::contract::Lock lock(_mutex);
  return _census;
}

std::shared_ptr<const repo::Repositories> ApiService::repositories() const {
  dannan::contract::Lock lock(_mutex);
  return _repositories;
}

int64_t ApiService::now_ns() const { return static_cast<int64_t>(_wall->unix_ms()) * 1'000'000; }

void ApiService::route(dannan::http::Router& router) {
  const auto self = shared_from_this();
  // A call authenticated first, then `step`; `anonymous`: one without a token may go on.
  const auto handle = [self](bool anonymous, void (Call::*step)()) {
    return [self, anonymous, step](std::shared_ptr<Exchange> exchange) {
      auto call = std::make_shared<Call>();
      call->service = self;
      call->exchange = std::move(exchange);
      call->strand = boost::asio::make_strand(self->_executor);
      call->authenticate(anonymous, [call, step] { ((*call).*step)(); });
    };
  };
  dannan::http::RouteOptions small;
  small.body_limit = body_max;

  router.add(dannan::http::Verb::get, "/api/v1/openapi.json", [](std::shared_ptr<Exchange> exchange) {
    dannan::http::Response response;
    response.headers.set(bhttp::field::content_type, "application/json");
    response.body = std::string(openapi_document());
    exchange->respond(std::move(response));
  });
  router.add(dannan::http::Verb::post, "/api/v1/users", handle(false, &Call::create_user), small);
  router.add(dannan::http::Verb::get, "/api/v1/users/{id}", handle(false, &Call::get_user), small);
  router.add(dannan::http::Verb::post, "/api/v1/users/{id}/tokens", handle(false, &Call::create_token), small);
  router.add(dannan::http::Verb::delete_, "/api/v1/users/{id}/tokens/{token}", handle(false, &Call::delete_token), small);
  router.add(dannan::http::Verb::post, "/api/v1/users/{id}/keys", handle(false, &Call::create_key), small);
  router.add(dannan::http::Verb::get, "/api/v1/users/{id}/keys/{key}", handle(false, &Call::get_key), small);
  router.add(dannan::http::Verb::delete_, "/api/v1/users/{id}/keys/{key}", handle(false, &Call::delete_key), small);
  router.add(dannan::http::Verb::post, "/api/v1/repos", handle(false, &Call::create_repo), small);
  router.add(dannan::http::Verb::get, "/api/v1/repos/{id}", handle(true, &Call::get_repo), small);
  router.add(dannan::http::Verb::get, "/api/v1/repos/{id}/copies", handle(false, &Call::get_copies), small);
}

}  // namespace ilmarinen::api
