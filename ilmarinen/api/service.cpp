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
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "dannan/contract/time_wait.h"
#include "dannan/identity/random_id.h"
#include "ilmarinen/access/access.h"
#include "ilmarinen/api/model.h"
#include "ilmarinen/auth/authenticate.h"
#include "ilmarinen/auth/token.h"
#include "ilmarinen/http/route_guard.h"
#include "ilmarinen/limit/call_limit.h"
#include "ilmarinen/repo/object_reader.h"
#include "ilmarinen/repo/readme.h"
#include "ilmarinen/repo/serve.h"
#include "ilmarinen/repo/snapshot.h"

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

// The refs read at a time when a repository is looked over for any.
constexpr size_t refs_page = 1000;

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
  std::vector<std::string> scopes;
  // Over the reads before the body, taken as the request comes; then a new
  // one over those after it.
  std::optional<limit::CallLimit> lookup;
  // The cluster's settings as the request came.
  std::shared_ptr<const directory::ClusterValues> values;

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
  void no_content() {
    dannan::http::Response response;
    response.status = Status::no_content;
    exchange->respond(std::move(response));
  }
  void not_found(std::string what) { problem(Status::not_found, code_not_found, std::move(what) + " not found"); }
  void readme_missing() { problem(Status::not_found, code_not_found, std::string(no_readme)); }
  void forbidden(std::string what) { problem(Status::forbidden, code_forbidden, std::move(what)); }

  // `work`, a completion this request continues on: what it throws ends this
  // request on a fault (http/route_guard.h), never the event loop.
  template <class Work>
  auto guard(Work work) {
    return [self = shared_from_this(), work = std::move(work)](auto&&... args) mutable {
      http::run_guarded(
          self->exchange, [&self](const std::string& what) { self->service->faulted(*self->exchange, what); },
          [&] { work(std::forward<decltype(args)>(args)...); });
    };
  }

  limit::CallLimit limit_of(std::chrono::milliseconds whole) const { return limit::CallLimit(names()->time(), whole); }
  // What `limit` leaves for the next step; nothing once 503 has been answered.
  std::optional<std::chrono::milliseconds> left(const limit::CallLimit& limit, std::string_view step) {
    const auto rest = limit.left();
    if (!rest) unavailable(std::string(step) + ": past its deadline");
    return rest;
  }

  // Who asks: `then` runs for a user, or for anonymous when `anonymous` may.
  void authenticate(bool anonymous, std::function<void()> then) {
    lookup.emplace(limit_of(options().lookup));
    const auto rest = left(*lookup, "signing in");
    if (!rest) return;
    auth::authenticate(names(), field(exchange->head(), "Authorization"), service->now_ns(), *rest, strand,
                       guard([self = shared_from_this(), anonymous, then = std::move(then)](auth::Authenticated who) {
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
                         self->scopes = std::move(who.scopes);
                         then();
                       }));
  }

  // The request's body, as JSON's text, all of it inside its limit: a client
  // that sends a byte now and then would hold its place for ever.
  void body(std::function<void(std::string)> then) {
    if (!is_json(field(exchange->head(), "Content-Type")))
      return problem(Status::unsupported_media_type, code_unsupported, "the request body must be application/json");
    // Answered, by the limit or by the body: the later of the two does nothing.
    auto over = std::make_shared<bool>(false);
    const auto& time = names()->time();
    auto wait = dannan::contract::TimeWait::start(strand, time, time.now() + options().body, guard([self = shared_from_this(), over] {
                                                    if (std::exchange(*over, true)) return;
                                                    self->log().info(self->exchange->path() + ": the body did not arrive in time");
                                                    self->problem(Status::request_timeout, code_timeout, "the request body did not arrive in time");
                                                  }));
    exchange->read_whole(body_max, guard([self = shared_from_this(), over, wait, then = std::move(then)](std::optional<std::string> got, std::string why) {
                           boost::asio::post(self->strand, self->guard([self, over, wait, got = std::move(got), why = std::move(why), then] {
                             if (std::exchange(*over, true)) return;
                             wait->cancel();
                             self->lookup.emplace(self->limit_of(self->options().lookup));
                             if (!got) return self->log().info(self->exchange->path() + ": the body was not read: " + why);
                             then(*got);
                           }));
                         }));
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

  // The owner's name, read: no value when the owner is gone.
  void owner_name(const directory::Owner& owner, std::chrono::milliseconds deadline, std::function<void(directory::Found<std::string>)> then) {
    const auto named = [then = std::move(then)](const auto& found) {
      directory::Found<std::string> out;
      out.finished = found.finished;
      out.why = found.why;
      if (found.value) out.value = found.value->entry.record.name;
      then(std::move(out));
    };
    if (owner.kind == directory::OwnerKind::user) {
      directory::UserId id;
      id.bytes = owner.id;
      return names()->user(id, deadline, strand, guard([named](directory::Found<directory::Named<directory::User>> found) { named(found); }));
    }
    directory::OrgId id;
    id.bytes = owner.id;
    names()->org(id, deadline, strand, guard([named](directory::Found<directory::Named<directory::Org>> found) { named(found); }));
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
      self->names()->create_user(made, self->options().write, self->strand, self->guard([self, made](directory::Written written) {
        if (written.outcome == directory::Written::Outcome::conflict)
          return self->problem(Status::conflict, code_conflict, "the name " + made.name + " is taken");
        if (!written.done()) return self->unavailable("the user could not be written: " + written.why);
        self->log().info("user " + made.name + " made" + (made.admin ? ", an administrator" : ""));
        Headers headers;
        headers.set(bhttp::field::location, "/api/v1/users/" + dannan::identity::to_string(made.id));
        self->send(Status::created, user_json(made, true), std::move(headers));
      }));
    });
  }

  void get_user() {
    const auto id = id_in_path<directory::UserId>(exchange->parameters().at("id"));
    if (!id || !(administer || is_self(*id))) return not_found("user");
    const auto rest = left(*lookup, "reading the user");
    if (!rest) return;
    names()->user(*id, *rest, strand, guard([self = shared_from_this()](directory::Found<directory::Named<directory::User>> found) {
      if (!found.finished) return self->unavailable("the user could not be read: " + found.why);
      if (!found.value) return self->not_found("user");
      self->send(Status::ok, user_json(found.value->entry.record, found.value->holds_name));
    }));
  }

  using NamedUser = directory::Named<directory::User>;

  // The path's user, for an administrator to change or delete; answered here
  // for anyone else, and for an administrator themselves when `undoes`.
  void administered_user(bool undoes, std::function<void(NamedUser)> then) {
    const auto id = id_in_path<directory::UserId>(exchange->parameters().at("id"));
    if (!id || !(administer || is_self(*id))) return not_found("user");
    if (!administer) return forbidden("only an administrator's admin token changes and deletes users");
    if (undoes && is_self(*id)) return undoes_oneself();
    const auto rest = left(*lookup, "reading the user");
    if (!rest) return;
    names()->user(*id, *rest, strand, guard([self = shared_from_this(), then = std::move(then)](directory::Found<NamedUser> found) {
      if (!found.finished) return self->unavailable("the user could not be read: " + found.why);
      if (!found.value) return self->not_found("user");
      then(std::move(*found.value));
    }));
  }
  // So that a cluster never loses its last administrator to a slip.
  void undoes_oneself() {
    problem(Status::unprocessable_entity, code_invalid, "an administrator does not demote, suspend or delete themselves; another administrator does");
  }
  void user_changed_meanwhile() { problem(Status::conflict, code_conflict, "the user was changed meanwhile; try again"); }

  void change_user() {
    administered_user(false, [self = shared_from_this()](NamedUser read) {
      self->body([self, read = std::move(read)](std::string text) {
        auto given = read_user_change(text);
        UserChange asked;
        if (!self->take(given, asked)) return;
        auto made = read.entry.record;
        if (asked.name) made.name = *asked.name;
        if (asked.full_name) made.full_name = *asked.full_name;
        if (asked.email) made.email = *asked.email;
        if (asked.admin) made.admin = *asked.admin;
        if (asked.state) made.state = *asked.state;
        if (self->is_self(made.id) && (!made.admin || made.state != directory::UserState::active)) return self->undoes_oneself();
        if (made == read.entry.record) return self->send(Status::ok, user_json(made, read.holds_name));
        // A name given anew is held by the commit that writes it.
        const bool holds = read.holds_name || made.name != read.entry.record.name;
        self->names()->change_user(read, made, self->options().write, self->strand, self->guard([self, made, holds](directory::Written written) {
          if (written.outcome == directory::Written::Outcome::conflict) {
            if (written.conflict == directory::owner_name_key(made.name))
              return self->problem(Status::conflict, code_conflict, "the name " + made.name + " is taken");
            return self->user_changed_meanwhile();
          }
          if (!written.done()) return self->unavailable("the user could not be changed: " + written.why);
          self->log().info("user " + dannan::identity::to_string(made.id) + " (" + made.name + ") changed by " + self->user->name);
          self->send(Status::ok, user_json(made, holds));
        }));
      });
    });
  }

  void delete_user() {
    administered_user(true, [self = shared_from_this()](NamedUser read) {
      if (!self->service->owned_whole()) return self->index_not_whole();
      self->names()->delete_user(read, self->options().write, self->strand, self->guard([self, read](directory::Written written) {
        const auto& gone = read.entry.record;
        if (written.outcome == directory::Written::Outcome::conflict) {
          if (written.conflict.starts_with(directory::repo_name_prefix(directory::Owner::of(gone.id))))
            return self->problem(Status::conflict, code_conflict, "the user owns repositories; delete them first");
          return self->user_changed_meanwhile();
        }
        if (!written.done()) return self->unavailable("the user could not be deleted: " + written.why);
        self->log().info("user " + dannan::identity::to_string(gone.id) + " (" + gone.name + ") deleted by " + self->user->name);
        self->no_content();
      }));
    });
  }
  void index_not_whole() { unavailable("the index of users' tokens and keys is not whole yet"); }

  void list_tokens() {
    const auto id = id_in_path<directory::UserId>(exchange->parameters().at("id"));
    if (!id || !(administer || is_self(*id))) return not_found("user");
    auto page = page_asked([](const std::string& after) { return id_in_path<directory::TokenId>(after).has_value(); });
    if (!page) return;
    if (!service->owned_whole()) return index_not_whole();
    const auto rest = left(*lookup, "reading the user");
    if (!rest) return;
    names()->user(*id, *rest, strand, guard([self = shared_from_this(), id = *id, page](directory::Found<NamedUser> found) {
      if (!found.finished) return self->unavailable("the user could not be read: " + found.why);
      if (!found.value) return self->not_found("user");
      self->list_tokens_of(id, page);
    }));
  }
  struct Page;
  void list_tokens_of(const directory::UserId& id, std::shared_ptr<Page> page) {
    using Token = directory::Entry<directory::Token>;
    auto list = std::make_shared<List<Token>>();
    list->read = [this, id](std::optional<std::string> after, size_t limit, std::chrono::milliseconds within,
                            std::function<void(directory::Listed<Token>)> then) {
      names()->tokens_of(id, after ? id_in_path<directory::TokenId>(*after) : std::nullopt, limit, within, strand, std::move(then));
    };
    list->show = [](std::vector<Token> tokens, auto then) {
      std::vector<Shown> shown;
      shown.reserve(tokens.size());
      for (const auto& each : tokens) shown.push_back({dannan::identity::to_string(each.record.id), token_json(each.record)});
      then(std::move(shown), std::nullopt);
    };
    list->done = [this](std::shared_ptr<Page> filled, bool more) { send_page(filled, more); };
    fill<Token>(std::move(list), std::move(page));
  }

  // The token's own user. Its sign-in held its name (auth/authenticate.h).
  void get_self() {
    std::string named;
    for (const auto& each : scopes) named += (named.empty() ? "" : ", ") + each;
    Headers headers;
    headers.set("X-OAuth-Scopes", named);
    send(Status::ok, user_json(*user, true), std::move(headers));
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
      const auto rest = self->left(*self->lookup, "reading the user");
      if (!rest) return;
      self->names()->user(id, *rest, self->strand, self->guard([self, id, asked, now](directory::Found<directory::Named<directory::User>> found) {
        if (!found.finished) return self->unavailable("the user could not be read: " + found.why);
        if (!found.value) return self->not_found("user");
        if (auth::grants_admin(asked.scopes) && !found.value->entry.record.admin)
          return self->problem(Status::unprocessable_entity, code_invalid, "scopes may hold admin only for an administrator");
        auto made = std::make_shared<auth::MadeToken>(auth::make_token(id, asked.name, asked.scopes, asked.expires_ns, now));
        self->names()->add_token(made->record, self->options().write, self->strand, self->guard([self, made](directory::Written written) {
          if (!written.done()) return self->unavailable("the token could not be written: " + written.why + written.conflict);
          const auto token_id = dannan::identity::to_string(made->record.id);
          self->log().info("token " + token_id + " made for user " + dannan::identity::to_string(made->record.user));
          auto shown = token_json(made->record);
          const auto secret = made->text.reveal();
          shown.as_object()["token"] = json::string(std::string_view(reinterpret_cast<const char*>(secret.data()), secret.size()));
          Headers headers;
          headers.set(bhttp::field::location, "/api/v1/users/" + dannan::identity::to_string(made->record.user) + "/tokens/" + token_id);
          self->send(Status::created, shown, std::move(headers));
        }));
      }));
    });
  }

  void delete_token() {
    const auto& parameters = exchange->parameters();
    const auto id = id_in_path<directory::UserId>(parameters.at("id"));
    const auto token = id_in_path<directory::TokenId>(parameters.at("token"));
    if (!id || !token || !(administer || is_self(*id))) return not_found("token");
    const auto rest = left(*lookup, "reading the token");
    if (!rest) return;
    names()->token(*token, *rest, strand, guard([self = shared_from_this(), id = *id, token = *token](directory::Found<directory::Token> found) {
      if (!found.finished) return self->unavailable("the token could not be read: " + found.why);
      if (!found.value || found.value->user != id) return self->not_found("token");
      self->names()->remove_token(*found.value, self->options().write, self->strand, self->guard([self, token](directory::Written written) {
        if (!written.done()) return self->unavailable("the token could not be removed: " + written.why);
        self->log().info("token " + dannan::identity::to_string(token) + " revoked");
        self->no_content();
      }));
    }));
  }

  void create_repo() {
    body([self = shared_from_this()](std::string text) {
      auto read = read_new_repo(text);
      NewRepo asked;
      if (!self->take(read, asked)) return;
      const auto rest = self->left(*self->lookup, "reading the owner");
      if (!rest) return;
      self->names()->owner(asked.owner, *rest, self->strand, self->guard([self, asked](directory::Found<directory::Owner> owner) {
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
        const auto to_read = self->left(*self->lookup, "reading the membership");
        if (!to_read) return;
        self->names()->member(org, self->user->id, *to_read, self->strand,
                              self->guard([self, asked, at = *owner.value, writes](directory::Found<directory::Member> member) {
                                if (!member.finished) return self->unavailable("the membership could not be read: " + member.why);
                                if (!member.value || member.value->role != directory::OrgRole::owner || !writes)
                                  return self->forbidden("an organisation's repository is made by its owners with a repo:write token, or by an administrator");
                                self->found_repo(asked, at);
                              }));
      }));
    });
  }

  // Founds the repository in its shard, then names it in the directory, then
  // reads its owner's name to show: one limit over the three. Once named, the
  // repository is made, and is answered so whatever becomes of that read: the
  // name the request gave, which the directory has just found, stands in.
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
    const auto writes = limit_of(options().write);
    const auto rest = left(writes, "founding the repository");
    if (!rest) return;
    repositories->commit({repo::CreateRepo{made.id, repo::Meta{made.format, "refs/heads/" + made.default_branch}}}, false, *rest, strand,
                         guard([self = shared_from_this(), made, writes, asked = asked.owner](repo::Committed committed) {
                           if (!committed.done()) return self->unavailable("the repository's shard did not hold it: " + committed.why);
                           const auto to_name = self->left(writes, "naming the repository");
                           if (!to_name) return;
                           self->names()->create_repo(made, *to_name, self->strand, self->guard([self, made, writes, asked](directory::Written written) {
                             if (written.outcome == directory::Written::Outcome::conflict)
                               return self->problem(Status::conflict, code_conflict, "the owner already has a repository named " + made.name);
                             if (!written.done()) return self->unavailable("the repository could not be named: " + written.why);
                             const auto to_read = writes.left();
                             if (!to_read) return self->made_repo(made, asked, "past its deadline");
                             self->owner_name(made.owner, *to_read, [self, made, asked](directory::Found<std::string> name) {
                               if (name.value) return self->made_repo(made, *name.value);
                               self->made_repo(made, asked, name.finished ? "the owner is gone" : name.why);
                             });
                           }));
                         }));
  }

  // `owner`: its owner's name, or the one asked for when `unread` says why the
  // directory's own spelling was not read.
  void made_repo(const directory::Repo& made, const std::string& owner, const std::string& unread = {}) {
    const auto id = dannan::identity::to_string(made.id);
    log().info("repository " + owner + "/" + made.name + " made");
    if (!unread.empty()) log().warn("repository " + id + " was made, but its owner's name was not read: " + unread);
    Headers headers;
    headers.set(bhttp::field::location, "/api/v1/repos/" + id);
    send(Status::created, repo_json(made, owner, values->public_url), std::move(headers));
  }

  void get_repo() {
    const auto id = id_in_path<directory::RepoId>(exchange->parameters().at("id"));
    if (!id) return user ? not_found("repository") : unauthenticated();
    const auto rest = left(*lookup, "reading the repository");
    if (!rest) return;
    access::resolve(names(), *id, user, reads_at(), *rest, strand,
                    guard([self = shared_from_this()](access::Resolved resolved) { self->show_repo(resolved); }));
  }

  void get_repo_by_name() { show_named(exchange->parameters().at("owner"), exchange->parameters().at("repo")); }

  void show_named(const std::string& owner, const std::string& name) {
    const auto rest = left(*lookup, "reading the repository");
    if (!rest) return;
    access::resolve(names(), owner, name, user, reads_at(), *rest, strand,
                    guard([self = shared_from_this()](access::Resolved resolved) { self->show_repo(resolved); }));
  }

  // An administrator's admin token sees every repository here; through git it reaches none.
  std::optional<AccessLevel> reads_at() const { return administer ? std::optional<AccessLevel>(AccessLevel::admin) : scope; }

  void show_repo(const access::Resolved& resolved) {
    if (!resolved.finished) return unavailable(resolved.why);
    if (!resolved.repo || !resolved.level) return user ? not_found("repository") : unauthenticated();
    show(resolved.repo->record, *lookup);
  }
  // The repository under its owner's name, which is read within `limit`.
  void show(const directory::Repo& made, const limit::CallLimit& limit) {
    const auto rest = left(limit, "reading the owner");
    if (!rest) return;
    owner_name(made.owner, *rest, [self = shared_from_this(), made](directory::Found<std::string> owner) {
      if (!owner.finished) return self->unavailable("the owner could not be read: " + owner.why);
      if (!owner.value) return self->not_found("repository");
      self->send(Status::ok, repo_json(made, *owner.value, self->values->public_url));
    });
  }

  // A README being found and read.
  struct ReadmeRead {
    ReadmeRead(const directory::Repo& repo, std::shared_ptr<repo::PackStore> from, std::shared_ptr<const repo::Snapshot> held, const git::ObjectId& at)
        : id(repo.id),
          packs(std::move(from)),
          snapshot(std::move(held)),
          layouts(repo.format, snapshot->packs),
          reader(repo.format, snapshot->locator(), layouts),
          search(repo.format, at) {}
    const directory::RepoId id;
    const std::shared_ptr<repo::PackStore> packs;
    const std::shared_ptr<const repo::Snapshot> snapshot;
    repo::PackLayouts layouts;
    repo::ObjectReader reader;
    repo::ReadmeSearch search;
    dannan::contract::TimePoint end;
  };

  void get_readme() {
    std::optional<std::string> ref;
    auto read = read_ref(exchange->query());
    if (!take(read, ref)) return;
    const auto& named = exchange->parameters();
    const auto rest = left(*lookup, "reading the repository");
    if (!rest) return;
    access::resolve(names(), named.at("owner"), named.at("repo"), user, reads_at(), *rest, strand,
                    guard([self = shared_from_this(), ref = std::move(ref)](access::Resolved resolved) {
                      if (!resolved.finished) return self->unavailable(resolved.why);
                      if (!resolved.repo || !resolved.level) return self->user ? self->not_found("repository") : self->unauthenticated();
                      self->load_readme(resolved.repo->record, ref);
                    }));
  }

  void load_readme(const directory::Repo& target, const std::optional<std::string>& ref) {
    auto repositories = service->repositories();
    auto packs = service->packs();
    if (!repositories || !packs) return unavailable("the shard spaces are not open yet");
    const auto rest = left(*lookup, "reading the refs");
    if (!rest) return;
    repo::load_snapshot(std::move(repositories), packs, target.id, true, *rest, strand,
                        guard([self = shared_from_this(), target, ref, packs](repo::SnapshotLoaded loaded) {
                          if (!loaded.finished) return self->unavailable(loaded.why);
                          if (!loaded.snapshot) return self->not_found("repository");
                          const auto at = ref ? named_by(*ref, target.format, *loaded.snapshot) : loaded.snapshot->resolve(loaded.snapshot->meta.head);
                          if (!at) return ref ? self->not_found("ref") : self->readme_missing();
                          auto reading = std::make_shared<ReadmeRead>(target, packs, std::move(loaded.snapshot), *at);
                          reading->end = packs->time().now() + self->options().readme;
                          self->find_readme(reading);
                        }));
  }

  // What `ref` names: a ref in full, a branch, a tag, or an object by its id.
  static std::optional<git::ObjectId> named_by(const std::string& ref, git::ObjectFormat format, const repo::Snapshot& snapshot) {
    for (const char* under : {"", "refs/heads/", "refs/tags/"})
      if (auto id = snapshot.resolve(under + ref)) return id;
    return git::ObjectId::from_hex(format, ref);
  }

  // One step of the search, until it ends.
  void find_readme(const std::shared_ptr<ReadmeRead>& reading) {
    if (const auto wanted = reading->search.wanted())
      return read_object(reading, wanted->first, wanted->second, [self = shared_from_this(), reading](const std::optional<repo::Looked>& looked) {
        try {
          reading->search.supply(looked);
        } catch (const repo::StoredPackError& error) {
          return self->damaged(reading->id, error.what());
        }
        self->find_readme(reading);
      });
    const auto& readme = reading->search.found();
    if (!readme) return readme_missing();
    if (readme->size > options().readme_content) return send(Status::ok, readme_json(*readme, std::nullopt));
    read_object(reading, readme->id, true, [self = shared_from_this(), reading](const std::optional<repo::Looked>& looked) {
      if (!looked) return self->damaged(reading->id, "a README's content is not there");
      self->send(Status::ok, readme_json(*reading->search.found(), looked->content));
    });
  }

  // One stored object, or the problem answered.
  void read_object(const std::shared_ptr<ReadmeRead>& reading, const git::ObjectId& id, bool content,
                   std::function<void(const std::optional<repo::Looked>&)> then) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(reading->end - reading->packs->time().now());
    if (left.count() <= 0) return unavailable("the deadline passed before the README was read");
    repo::read_objects(repo::stored_ranges(reading->packs, reading->snapshot), std::shared_ptr<repo::ObjectReader>(reading, &reading->reader), {{id, content}},
                       reading->packs->time(), left, strand, guard([self = shared_from_this(), reading, then = std::move(then)](repo::ObjectsRead read) {
                         if (read.damage) return self->damaged(reading->id, read.why);
                         if (!read.finished) return self->unavailable(read.why);
                         then(read.objects.at(0).second);
                       }));
  }

  // The repository's stored objects found damaged: this request ends alone,
  // and an operator is told of the repository.
  void damaged(const directory::RepoId& id, const std::string& what) {
    service->_damage.fetch_add(1, std::memory_order_relaxed);
    log().error(std::string(exchange->head().method_string()) + " " + exchange->path() + " (repository " + dannan::identity::to_string(id) +
                ") found damaged stored state: " + what);
    problem(Status::internal_server_error, code_damaged, "the repository's stored objects are damaged");
  }

  using NamedRepo = directory::Named<directory::Repo>;

  void change_repo() {
    administered([self = shared_from_this()](NamedRepo read) {
      self->body([self, read = std::move(read)](std::string text) {
        auto given = read_repo_change(text);
        RepoChange asked;
        if (!self->take(given, asked)) return;
        if (!asked.default_branch) return self->write_change(read, asked);
        self->find_branch(read.entry.record.id, *asked.default_branch, [self, read, asked] { self->write_change(read, asked); });
      });
    });
  }

  void delete_repo() {
    administered([self = shared_from_this()](NamedRepo read) {
      self->names()->delete_repo(read, self->service->now_ns(), self->options().write, self->strand, self->guard([self, read](directory::Written written) {
        if (written.outcome == directory::Written::Outcome::conflict) return self->changed_meanwhile();
        if (!written.done()) return self->unavailable("the repository could not be deleted: " + written.why);
        const auto& gone = read.entry.record;
        self->log().info("repository " + dannan::identity::to_string(gone.id) + " (" + gone.name + ") deleted by " + self->user->name);
        // Until the shard spaces are open there is none to tell: the purge reads every marker when it starts.
        if (const auto deleted = self->service->deleted()) deleted(gone.id);
        self->no_content();
      }));
    });
  }

  void changed_meanwhile() { problem(Status::conflict, code_conflict, "the repository was changed meanwhile; try again"); }

  // The path's repository, by its id or its owner and name, for a user who
  // may change and delete it: an administrator by an admin token, or one who
  // administers the repository itself, by a repo:write token. Answered here
  // for anyone else.
  void administered(std::function<void(NamedRepo)> then) {
    auto judge = guard([self = shared_from_this(), then = std::move(then)](access::Resolved seen) {
      if (!seen.finished) return self->unavailable(seen.why);
      if (!seen.repo || !seen.level) return self->not_found("repository");
      const auto id = seen.repo->record.id;
      if (self->administer) return self->read_named(id, then);
      if (!self->scope || *self->scope < AccessLevel::write) return self->not_its_administrator();
      // What the user holds on this repository: not as an administrator of the cluster, nor as the token caps it.
      auto own = *self->user;
      own.admin = false;
      const auto rest = self->left(*self->lookup, "reading what the user holds");
      if (!rest) return;
      access::resolve(self->names(), id, own, AccessLevel::admin, *rest, self->strand, self->guard([self, id, then](access::Resolved held) {
        if (!held.finished) return self->unavailable(held.why);
        if (held.level != AccessLevel::admin) return self->not_its_administrator();
        self->read_named(id, then);
      }));
    });
    const auto& parameters = exchange->parameters();
    const auto owner = parameters.find("owner");
    const auto id = owner == parameters.end() ? id_in_path<directory::RepoId>(parameters.at("id")) : std::nullopt;
    if (owner == parameters.end() && !id) return not_found("repository");
    const auto rest = left(*lookup, "reading the repository");
    if (!rest) return;
    if (id) return access::resolve(names(), *id, user, reads_at(), *rest, strand, std::move(judge));
    access::resolve(names(), owner->second, parameters.at("repo"), user, reads_at(), *rest, strand, std::move(judge));
  }
  void not_its_administrator() {
    forbidden("a repository is changed and deleted by those who administer it with a repo:write token, or by an administrator's admin token");
  }

  void read_named(const directory::RepoId& id, std::function<void(NamedRepo)> then) {
    const auto rest = left(*lookup, "reading the repository");
    if (!rest) return;
    names()->named_repo(id, *rest, strand, guard([self = shared_from_this(), then = std::move(then)](directory::Found<NamedRepo> found) {
                          if (!found.finished) return self->unavailable("the repository could not be read: " + found.why);
                          if (!found.value) return self->not_found("repository");
                          then(std::move(*found.value));
                        }));
  }

  // `then`, when HEAD may name `branch`: it is there, or the repository has no
  // refs yet. Answered here otherwise.
  void find_branch(const directory::RepoId& id, const std::string& branch, std::function<void()> then) {
    const auto repositories = service->repositories();
    if (!repositories) return unavailable("the shard spaces are not open yet");
    const auto rest = left(*lookup, "reading the branch");
    if (!rest) return;
    repositories->ref(id, "refs/heads/" + branch, std::nullopt, *rest, strand,
                      guard([self = shared_from_this(), repositories, id, then = std::move(then)](repo::Found<repo::RefSlot> found) {
                        if (!found.finished) return self->unavailable("the branch could not be read: " + found.why);
                        if (found.value && !repo::deleted(*found.value)) return then();
                        self->expect_no_refs(repositories, id, std::nullopt, found.at, then);
                      }));
  }
  void expect_no_refs(std::shared_ptr<const repo::Repositories> repositories, const directory::RepoId& id, std::optional<std::string> from,
                      const dagda::heads::HeadIdentity& at, std::function<void()> then) {
    const auto rest = left(*lookup, "reading the refs");
    if (!rest) return;
    repositories->refs(
        id, from, refs_page, at, *rest, strand,
        guard([self = shared_from_this(), repositories, id, from, at, then = std::move(then)](repo::Listing<std::pair<std::string, repo::RefSlot>> listed) {
          if (!listed.finished) return self->unavailable("the refs could not be read: " + listed.why);
          for (const auto& [name, ref] : listed.items)
            if (!repo::deleted(ref)) return self->no_such_branch();
          if (listed.complete) return then();
          if (!listed.next || listed.next == from) return self->unavailable("the refs could not be read to their end");
          self->expect_no_refs(repositories, id, listed.next, at, then);
        }));
  }
  void no_such_branch() { problem(Status::unprocessable_entity, code_invalid, "default_branch names no branch of the repository"); }

  // The directory's record, then HEAD in the shard: a name already taken so
  // changes nothing. HEAD is set whenever the branch is named, which finishes
  // a change that failed between the two. One limit over both and over the
  // reading of the owner's name to show; asked for again, it finishes.
  void write_change(const NamedRepo& read, const RepoChange& asked) {
    auto made = read.entry.record;
    if (asked.name) made.name = *asked.name;
    if (asked.visibility) made.visibility = *asked.visibility;
    if (asked.description) made.description = *asked.description;
    if (asked.default_branch) made.default_branch = *asked.default_branch;
    const auto writes = limit_of(options().write);
    auto then = [self = shared_from_this(), made, writes, head = asked.default_branch.has_value()] {
      head ? self->set_head(made, writes) : self->show(made, writes);
    };
    if (made == read.entry.record) return then();
    const auto rest = left(writes, "changing the repository");
    if (!rest) return;
    names()->update_repo(read, made, *rest, strand, guard([self = shared_from_this(), made, then](directory::Written written) {
                           if (written.outcome == directory::Written::Outcome::conflict) {
                             if (written.conflict == directory::repo_name_key(made.owner, made.name))
                               return self->problem(Status::conflict, code_conflict, "the owner already has a repository named " + made.name);
                             return self->changed_meanwhile();
                           }
                           if (!written.done()) return self->unavailable("the repository could not be changed: " + written.why);
                           self->log().info("repository " + dannan::identity::to_string(made.id) + " (" + made.name + ") changed by " + self->user->name);
                           then();
                         }));
  }
  void set_head(const directory::Repo& made, const limit::CallLimit& writes) {
    const auto repositories = service->repositories();
    if (!repositories) return unavailable("the shard spaces are not open yet");
    const auto rest = left(writes, "setting HEAD");
    if (!rest) return;
    repositories->commit({repo::SetHead{made.id, "refs/heads/" + made.default_branch}}, false, *rest, strand,
                         guard([self = shared_from_this(), made, writes](repo::Committed committed) {
                           if (committed.done()) return self->show(made, writes);
                           if (!committed.outcomes.empty() && committed.outcomes.front() == repo::Outcome::no_ref) return self->no_such_branch();
                           self->unavailable("HEAD could not be set: " + committed.why);
                         }));
  }

  // A list's page being filled: what it shows, the last one's cursor, and
  // from where the listing goes on.
  struct Page {
    PageAsked asked;
    std::optional<std::string> from;
    json::array items;
    std::string last;
  };
  // One record of a listing: its cursor, and how it shows, none for what the
  // asker may not see.
  struct Shown {
    std::string cursor;
    std::optional<json::value> item;
  };
  // What a list is made of, all of it inside the request's one limit however
  // many readings a page takes: the directory's listing from a cursor, how its
  // records show (each in its place, or why they could not be read), and
  // the answer once a page is filled, `more` when another item follows it.
  template <class T>
  struct List {
    std::function<void(std::optional<std::string> after, size_t limit, std::chrono::milliseconds within, std::function<void(directory::Listed<T>)>)> read;
    std::function<void(std::vector<T>, std::function<void(std::vector<Shown>, std::optional<std::string> failed)>)> show;
    std::function<void(std::shared_ptr<Page>, bool more)> done;
  };

  // Reads on until the page is full and one more is seen, or the listing
  // ends: a page short of what it was asked for would tell of what it hides.
  template <class T>
  void fill(std::shared_ptr<const List<T>> list, std::shared_ptr<Page> page) {
    // As many as would do when nothing is hidden, then whole pages.
    const size_t limit = page->from == page->asked.after ? page->asked.per_page + 1 : page_max + 1;
    const auto rest = left(*lookup, "reading the list");
    if (!rest) return;
    list->read(page->from, limit, *rest, guard([self = shared_from_this(), list, page](directory::Listed<T> listed) {
                 if (!listed.finished) return self->unavailable("the list could not be read: " + listed.why);
                 const bool complete = listed.complete;
                 list->show(std::move(listed.items),
                            [self, list, page, complete, next = std::move(listed.next)](std::vector<Shown> shown, std::optional<std::string> failed) {
                              if (failed) return self->unavailable("the list could not be read: " + *failed);
                              for (auto& one : shown) {
                                if (!one.item) continue;
                                if (page->items.size() == page->asked.per_page) return list->done(page, true);
                                page->items.emplace_back(std::move(*one.item));
                                page->last = std::move(one.cursor);
                              }
                              if (complete) return list->done(page, false);
                              if (!next || next == page->from) return self->unavailable("the list could not be read on in the time allowed");
                              page->from = next;
                              self->fill(list, page);
                            });
               }));
  }

  void send_page(const std::shared_ptr<Page>& page, bool more) {
    Headers headers;
    if (more) headers.set(bhttp::field::link, next_link(values->public_url, exchange->path(), page->asked.per_page, page->last));
    send(Status::ok, std::move(page->items), std::move(headers));
  }

  // The page the query asks for, its cursor one `valid` takes; none when the problem is answered.
  template <class Valid>
  std::shared_ptr<Page> page_asked(Valid valid) {
    auto read = read_page(exchange->query());
    auto page = std::make_shared<Page>();
    if (!take(read, page->asked)) return nullptr;
    if (page->asked.after && !valid(*page->asked.after)) {
      problem(Status::unprocessable_entity, code_invalid, "after is not a cursor of this list");
      return nullptr;
    }
    page->from = page->asked.after;
    return page;
  }

  void list_users() {
    if (!administer) return forbidden("only an administrator lists the users");
    auto page = page_asked([](const std::string& after) { return id_in_path<directory::UserId>(after).has_value(); });
    if (!page) return;
    auto read = read_name(exchange->query());
    std::optional<std::string> name;
    if (!take(read, name)) return;
    if (name) return list_user_named(*name);
    using User = directory::Named<directory::User>;
    auto list = std::make_shared<List<User>>();
    // The call outlives the list: each step's completion holds it.
    list->read = [this](std::optional<std::string> after, size_t limit, std::chrono::milliseconds within, std::function<void(directory::Listed<User>)> then) {
      names()->users(after ? id_in_path<directory::UserId>(*after) : std::nullopt, limit, within, strand, std::move(then));
    };
    list->show = [](std::vector<User> users, auto then) {
      std::vector<Shown> shown;
      shown.reserve(users.size());
      for (const auto& each : users) shown.push_back({dannan::identity::to_string(each.entry.record.id), user_json(each.entry.record, each.holds_name)});
      then(std::move(shown), std::nullopt);
    };
    list->done = [this](std::shared_ptr<Page> filled, bool more) { send_page(filled, more); };
    fill<User>(std::move(list), std::move(page));
  }

  // The one user who holds the name, or an empty list: a name may look like an
  // id, so one is not taken in an id's place.
  void list_user_named(const std::string& name) {
    const auto none = [this] { send(Status::ok, json::array()); };
    if (!directory::valid_owner_name(name)) return none();
    const auto rest = left(*lookup, "reading the name");
    if (!rest) return;
    names()->owner(name, *rest, strand, guard([self = shared_from_this(), none](directory::Found<directory::Owner> found) {
                     if (!found.finished) return self->unavailable("the user could not be read: " + found.why);
                     if (!found.value || found.value->kind != directory::OwnerKind::user) return none();
                     directory::UserId id;
                     id.bytes = found.value->id;
                     const auto to_read = self->left(*self->lookup, "reading the user");
                     if (!to_read) return;
                     self->names()->user(id, *to_read, self->strand, self->guard([self, none](directory::Found<NamedUser> read) {
                       if (!read.finished) return self->unavailable("the user could not be read: " + read.why);
                       if (!read.value || !read.value->holds_name) return none();
                       self->send(Status::ok, json::array{user_json(read.value->entry.record, true)});
                     }));
                   }));
  }

  // Reads that run side by side on the strand: `then` runs once all have
  // ended, with why the last that failed did.
  struct Reads {
    size_t left;
    std::optional<std::string> failed;
    std::function<void(std::optional<std::string>)> then;
    void ended(bool finished, const std::string& why) {
      if (!finished) failed = why;
      if (--left == 0) then(std::move(failed));
    }
  };

  using RepoEntry = directory::Entry<directory::Repo>;

  // Every repository, each under its owner's name; one whose owner is gone is not shown.
  void list_repositories() {
    if (!administer) return forbidden("only an administrator lists every repository");
    auto page = page_asked([](const std::string& after) { return id_in_path<directory::RepoId>(after).has_value(); });
    if (!page) return;
    auto list = std::make_shared<List<RepoEntry>>();
    list->read = [this](std::optional<std::string> after, size_t limit, std::chrono::milliseconds within,
                        std::function<void(directory::Listed<RepoEntry>)> then) {
      names()->repos(after ? id_in_path<directory::RepoId>(*after) : std::nullopt, limit, within, strand, std::move(then));
    };
    list->show = [this](std::vector<RepoEntry> repos, std::function<void(std::vector<Shown>, std::optional<std::string>)> then) {
      using OwnerKey = std::pair<directory::OwnerKind, std::array<uint8_t, 16>>;
      const auto key_of = [](const directory::Owner& owner) { return OwnerKey{owner.kind, owner.id}; };
      auto owners = std::make_shared<std::map<OwnerKey, std::optional<std::string>>>();
      for (const auto& repo : repos) owners->emplace(key_of(repo.record.owner), std::nullopt);
      if (owners->empty()) return then({}, std::nullopt);
      const auto rest = left(*lookup, "reading the owners");
      if (!rest) return;
      auto reads = std::make_shared<Reads>();
      reads->left = owners->size();
      reads->then = [this, owners, key_of, repos = std::move(repos), then = std::move(then)](std::optional<std::string> failed) {
        std::vector<Shown> shown;
        shown.reserve(repos.size());
        for (const auto& repo : repos) {
          const auto& owner = owners->at(key_of(repo.record.owner));
          shown.push_back(
              {dannan::identity::to_string(repo.record.id), owner ? std::optional(repo_json(repo.record, *owner, values->public_url)) : std::nullopt});
        }
        then(std::move(shown), std::move(failed));
      };
      for (auto& [key, name] : *owners) {
        // `owners` holds still: no key is added once the reads begin.
        owner_name({key.first, key.second}, *rest, [owners, reads, &name](directory::Found<std::string> found) {
          name = std::move(found.value);
          reads->ended(found.finished, found.why);
        });
      }
    };
    list->done = [this](std::shared_ptr<Page> filled, bool more) { send_page(filled, more); };
    fill<RepoEntry>(std::move(list), std::move(page));
  }

  void list_own_repos() {
    if (auto page = owner_page_asked()) list_repos_of(std::move(page), directory::Owner::of(user->id), user->name, std::nullopt);
  }
  std::shared_ptr<Page> owner_page_asked() {
    return page_asked([](const std::string& after) { return directory::valid_repo_name(after) && directory::fold_name(after) == after; });
  }

  // An owner with nothing the asker may read is answered as an owner that is
  // not there, unless the asker is the owner, its member or an administrator.
  void list_owners_repos() {
    // The query is read before the owner is: a wrong one is refused the same whether or not the owner is there.
    auto page = owner_page_asked();
    if (!page) return;
    const auto& name = exchange->parameters().at("name");
    if (!directory::valid_owner_name(name)) return no_owner();
    const auto rest = left(*lookup, "reading the owner");
    if (!rest) return;
    names()->owner(name, *rest, strand, guard([self = shared_from_this(), page](directory::Found<directory::Owner> found) {
                     if (!found.finished) return self->unavailable("the owner could not be read: " + found.why);
                     if (!found.value) return self->no_owner();
                     const auto owner = *found.value;
                     const auto to_name = self->left(*self->lookup, "reading the owner's name");
                     if (!to_name) return;
                     self->owner_name(owner, *to_name, [self, page, owner](directory::Found<std::string> held) {
                       if (!held.finished) return self->unavailable("the owner could not be read: " + held.why);
                       if (!held.value) return self->no_owner();
                       if (!self->user || owner.kind == directory::OwnerKind::user) return self->list_repos_of(page, owner, *held.value, std::nullopt);
                       directory::OrgId org;
                       org.bytes = owner.id;
                       const auto to_read = self->left(*self->lookup, "reading the membership");
                       if (!to_read) return;
                       self->names()->member(org, self->user->id, *to_read, self->strand,
                                             self->guard([self, page, owner, owned_by = *held.value](directory::Found<directory::Member> member) {
                                               if (!member.finished) return self->unavailable("the membership could not be read: " + member.why);
                                               self->list_repos_of(page, owner, owned_by, member.value);
                                             }));
                     });
                   }));
  }
  void no_owner() { user ? not_found("owner") : unauthenticated(); }

  void list_repos_of(std::shared_ptr<Page> page, const directory::Owner& owner, const std::string& owner_name, std::optional<directory::Member> membership) {
    auto list = std::make_shared<List<RepoEntry>>();
    list->read = [this, owner](std::optional<std::string> after, size_t limit, std::chrono::milliseconds within,
                               std::function<void(directory::Listed<RepoEntry>)> then) {
      names()->repos_of(owner, std::move(after), limit, within, strand, std::move(then));
    };
    list->show = [this, owner_name, membership](std::vector<RepoEntry> repos, std::function<void(std::vector<Shown>, std::optional<std::string>)> then) {
      readable(std::move(repos), membership,
               [this, owner_name, then = std::move(then)](const std::vector<RepoEntry>& all, const std::vector<char>& may, std::optional<std::string> failed) {
                 std::vector<Shown> shown;
                 shown.reserve(all.size());
                 for (size_t i = 0; i < all.size(); ++i)
                   shown.push_back({directory::fold_name(all[i].record.name),
                                    may[i] ? std::optional(repo_json(all[i].record, owner_name, values->public_url)) : std::nullopt});
                 then(std::move(shown), std::move(failed));
               });
    };
    const bool known = user && (user->admin || owner == directory::Owner::of(user->id) || membership);
    list->done = [this, known, list = std::weak_ptr(list)](std::shared_ptr<Page> filled, bool more) {
      if (known || !filled->items.empty()) return send_page(filled, more);
      if (!filled->asked.after) return no_owner();
      // Nothing after the cursor. Whether anything before it shows decides
      // which answer this is, so that a cursor does not tell the owner is there.
      auto probe = std::make_shared<Page>();
      probe->asked.per_page = 1;
      auto looks = std::make_shared<List<RepoEntry>>(*list.lock());
      looks->done = [this, filled](std::shared_ptr<Page> first, bool) { first->items.empty() ? no_owner() : send_page(filled, false); };
      fill<RepoEntry>(std::move(looks), std::move(probe));
    };
    fill<RepoEntry>(std::move(list), std::move(page));
  }

  // Which of one owner's repositories the asker may read, in their places.
  // What ownership, membership and visibility do not settle, the
  // repository's own grant does, read for each.
  void readable(std::vector<RepoEntry> repos, std::optional<directory::Member> membership,
                std::function<void(const std::vector<RepoEntry>&, const std::vector<char>&, std::optional<std::string>)> then) {
    auto all = std::make_shared<const std::vector<RepoEntry>>(std::move(repos));
    auto may = std::make_shared<std::vector<char>>(all->size(), 0);
    const auto level_of = [this, all, membership](size_t i, std::optional<directory::Access> grant) {
      return access::level({&(*all)[i].record, user ? &*user : nullptr, std::move(grant), membership, user ? reads_at() : std::nullopt}).has_value();
    };
    std::vector<size_t> unsettled;
    for (size_t i = 0; i < all->size(); ++i) {
      (*may)[i] = level_of(i, std::nullopt);
      // A token of no scope is given nothing by a grant.
      if (!(*may)[i] && user && reads_at()) unsettled.push_back(i);
    }
    if (unsettled.empty()) return then(*all, *may, std::nullopt);
    const auto rest = left(*lookup, "reading the grants");
    if (!rest) return;
    auto reads = std::make_shared<Reads>();
    reads->left = unsettled.size();
    reads->then = [all, may, then = std::move(then)](std::optional<std::string> failed) { then(*all, *may, std::move(failed)); };
    for (const size_t i : unsettled)
      names()->access((*all)[i].record.id, user->id, *rest, strand, guard([level_of, may, reads, i](directory::Found<directory::Access> grant) {
                        (*may)[i] = level_of(i, grant.value);
                        reads->ended(grant.finished, grant.why);
                      }));
  }

  // Administrators only: anyone else is told the repository is not there. A
  // path that names no repository by its id is an owner's repository named
  // `copies`, which this route would otherwise hide.
  void get_copies() {
    const auto& asked = exchange->parameters().at("id");
    const auto id = id_in_path<directory::RepoId>(asked);
    if (!id || !administer) return show_named(asked, "copies");
    auto census = service->census();
    if (!census) return unavailable("the shard spaces are not open yet");
    auto read = read_after(exchange->query());
    std::optional<std::string> text;
    if (!take(read, text)) return;
    std::optional<repo::CensusCursor> after;
    if (text && !(after = repo::parse_census_cursor(*text))) return problem(Status::unprocessable_entity, code_invalid, "after is not a cursor of this census");
    const auto rest = left(*lookup, "reading the repository");
    if (!rest) return;
    access::resolve(names(), *id, user, AccessLevel::admin, *rest, strand,
                    guard([self = shared_from_this(), id = *id, asked, after, census = std::move(census)](access::Resolved resolved) {
                      if (!resolved.finished) return self->unavailable(resolved.why);
                      if (!resolved.repo || !resolved.level) return self->show_named(asked, "copies");
                      census->count(id, after, self->options().census, self->strand, self->guard([self, id](repo::Census counted) {
                        if (counted.refused)
                          return self->problem(Status::unprocessable_entity, code_invalid, "after is not a cursor of this census: " + counted.why);
                        if (!counted.finished) return self->unavailable("the copy census did not finish: " + counted.why);
                        Headers headers;
                        if (counted.next)
                          headers.set(bhttp::field::link, after_link(self->values->public_url, self->exchange->path(), repo::to_string(*counted.next)));
                        self->send(Status::ok, copies_json(id, counted), std::move(headers));
                      }));
                    }));
  }

  // This node's checks, for administrators only: anyone else is told there is no such path.
  // Nothing when the answer is already sent.
  std::shared_ptr<const NodeChecks> checks() {
    if (!user) return unauthenticated(), nullptr;
    if (!administer) return not_found("path"), nullptr;
    auto given = service->node_checks();
    if (!given) unavailable("the shard spaces are not open yet");
    return given;
  }

  void get_peers() {
    const auto given = checks();
    if (!given) return;
    auto read = read_expected_peers(exchange->query());
    size_t expected = 0;
    if (!take(read, expected)) return;
    given->peers->check(expected, options().peers, strand, guard([self = shared_from_this(), given](node::PeerReport report) {
                          self->send(Status::ok, peers_json(given->self, report, given->owed(), given->figures(), given->maintenance()));
                        }));
  }

  // The cluster's settings, an administrator's only, as the node's checks
  // are: false when the answer is already sent.
  bool settings_allowed() {
    if (!user) return unauthenticated(), false;
    if (!administer) return not_found("path"), false;
    return true;
  }
  // The setting the path names; none when the answer is already sent.
  const directory::SettingSpec* setting_named() {
    if (!settings_allowed()) return nullptr;
    const auto* spec = directory::find_setting(exchange->parameters().at("name"));
    if (!spec) not_found("setting");
    return spec;
  }
  using SettingsSet = std::map<std::string, directory::SettingValue>;
  void read_settings(std::function<void(const SettingsSet&)> then) {
    const auto rest = left(*lookup, "reading the settings");
    if (!rest) return;
    names()->settings(*rest, strand, guard([self = shared_from_this(), then = std::move(then)](directory::Found<SettingsSet> found) {
      if (!found.finished) return self->unavailable("the settings could not be read: " + found.why);
      then(found.value.value_or(SettingsSet{}));
    }));
  }

  void list_settings() {
    if (!settings_allowed()) return;
    read_settings([self = shared_from_this()](const SettingsSet& set) { self->send(Status::ok, settings_json(set)); });
  }

  void get_setting() {
    const auto* spec = setting_named();
    if (!spec) return;
    read_settings([self = shared_from_this(), spec](const SettingsSet& set) {
      const auto it = set.find(std::string(spec->name));
      self->send(Status::ok, setting_json(*spec, it == set.end() ? std::nullopt : std::optional<directory::SettingValue>(it->second)));
    });
  }

  void put_setting() {
    const auto* spec = setting_named();
    if (!spec) return;
    body([self = shared_from_this(), spec](std::string text) {
      auto read = read_setting_value(*spec, text);
      directory::SettingValue value;
      if (!self->take(read, value)) return;
      self->names()->set_setting(spec->name, value, self->options().write, self->strand, self->guard([self, spec, value](directory::Written written) {
        if (!written.done()) return self->unavailable(std::string(spec->name) + " could not be written: " + written.why);
        self->log().info(std::string(spec->name) + " set");
        self->send(Status::ok, setting_json(*spec, value));
      }));
    });
  }

  // Returns the setting to its default: the same answer when it held it already.
  void delete_setting() {
    const auto* spec = setting_named();
    if (!spec) return;
    names()->clear_setting(spec->name, options().write, strand, guard([self = shared_from_this(), spec](directory::Written written) {
                             if (!written.done()) return self->unavailable(std::string(spec->name) + " could not be cleared: " + written.why);
                             self->log().info(std::string(spec->name) + " returned to its default");
                             self->send(Status::ok, setting_json(*spec, std::nullopt));
                           }));
  }

  void get_claims() { walk_claims(false); }
  void make_claims() { walk_claims(true); }

  // Every space asked in turn by `ask`, within one deadline, then `then` with the reports, each a
  // Named{name, report}.
  template <class Named>
  struct Walk {
    using Report = decltype(Named::report);
    std::shared_ptr<const NodeChecks> given;
    dannan::contract::TimePoint end;
    std::function<void(const dagda::heads::SpaceId&, std::chrono::milliseconds, std::function<void(Report)>)> ask;
    std::function<void(const std::vector<Named>&)> then;
    std::vector<Named> out;
  };
  template <class Named>
  void walk_next(const std::shared_ptr<Walk<Named>>& walk) {
    const auto& spaces = walk->given->spaces;
    while (walk->out.size() < spaces.size()) {
      const auto& space = spaces[walk->out.size()];
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(walk->end - walk->given->time.now());
      if (left.count() > 0)
        return walk->ask(space.id, left, guard([self = shared_from_this(), walk, name = space.name](typename Walk<Named>::Report report) {
                           walk->out.push_back({name, std::move(report)});
                           self->walk_next(walk);
                         }));
      typename Walk<Named>::Report never;
      never.why = "the deadline passed before this space was walked";
      walk->out.push_back({space.name, std::move(never)});
    }
    walk->then(walk->out);
  }

  void walk_claims(bool make) {
    auto given = checks();
    if (!given) return;
    auto walk = std::make_shared<Walk<SpaceClaims>>();
    walk->end = given->time.now() + options().claims;
    walk->ask = [claims = given->claims, strand = strand, make](const dagda::heads::SpaceId& space, std::chrono::milliseconds left, auto done) {
      return make ? claims->claim(space, left, strand, std::move(done)) : claims->check(space, left, strand, std::move(done));
    };
    walk->then = [self = shared_from_this(), node = given->self, make](const std::vector<SpaceClaims>& spaces) {
      const auto answer = claims_json(node, spaces);
      if (make)
        self->log().info("CONTROL claims made again by " + self->user->name + ": " + std::to_string(answer.at("named").as_uint64()) + " named, " +
                         std::to_string(answer.at("unclaimed").as_uint64()) + " still unclaimed here" +
                         (answer.at("complete").as_bool() ? "" : "; not complete"));
      self->send(Status::ok, answer);
    };
    walk->given = std::move(given);
    walk_next(walk);
  }

  void refill() {
    auto given = checks();
    if (!given) return;
    auto walk = std::make_shared<Walk<SpaceRefill>>();
    walk->end = given->time.now() + options().refill;
    walk->ask = [refill = given->refill, strand = strand](const dagda::heads::SpaceId& space, std::chrono::milliseconds left, auto done) {
      refill->fill(space, left, strand, std::move(done));
    };
    walk->then = [self = shared_from_this(), node = given->self](const std::vector<SpaceRefill>& spaces) {
      const auto answer = refill_json(node, spaces);
      const auto count = [&](const char* name) { return std::to_string(answer.at(name).as_uint64()) + " " + name; };
      self->log().info("this node's stores filled again by " + self->user->name + ": " + count("named") + ", " + count("held") + ", " + count("fetched") +
                       ", " + count("missing") + ", " + count("unvisited") + "; packs " + count("unlisted") +
                       (answer.at("complete").as_bool() ? "" : "; not complete"));
      self->send(Status::ok, answer);
    };
    walk->given = std::move(given);
    walk_next(walk);
  }
};

std::shared_ptr<ApiService> ApiService::make(std::shared_ptr<const directory::Directory> directory, boost::asio::any_io_executor executor, ApiOptions options,
                                             dannan::status::ScopedLogger log, std::atomic<uint64_t>& faults, std::atomic<uint64_t>& damage,
                                             const dannan::contract::WallClock* wall) {
  return std::make_shared<ApiService>(std::move(directory), std::move(executor), std::move(options), std::move(log), faults, damage, wall);
}

ApiService::ApiService(std::shared_ptr<const directory::Directory> directory, boost::asio::any_io_executor executor, ApiOptions options,
                       dannan::status::ScopedLogger log, std::atomic<uint64_t>& faults, std::atomic<uint64_t>& damage, const dannan::contract::WallClock* wall)
    : _held(options.held),
      _directory(std::move(directory)),
      _executor(std::move(executor)),
      _options(std::move(options)),
      _log(std::move(log)),
      _faults(faults),
      _damage(damage),
      _wall(wall) {}

void ApiService::serve_repositories(std::shared_ptr<const repo::Repositories> repositories, std::shared_ptr<repo::PackStore> packs,
                                    std::shared_ptr<const repo::CopyCensus> census, Deleted deleted) {
  dannan::contract::Lock lock(_mutex);
  _repositories = std::move(repositories);
  _packs = std::move(packs);
  _census = std::move(census);
  _deleted = std::move(deleted);
}

ApiService::Deleted ApiService::deleted() const {
  dannan::contract::Lock lock(_mutex);
  return _deleted;
}

void ApiService::serve_owned(std::function<bool()> whole) {
  dannan::contract::Lock lock(_mutex);
  _owned_whole = std::move(whole);
}

bool ApiService::owned_whole() const {
  std::function<bool()> whole;
  {
    dannan::contract::Lock lock(_mutex);
    whole = _owned_whole;
  }
  return whole && whole();
}

void ApiService::serve_node(std::shared_ptr<const NodeChecks> checks) {
  dannan::contract::Lock lock(_mutex);
  _node_checks = std::move(checks);
}

std::shared_ptr<const NodeChecks> ApiService::node_checks() const {
  dannan::contract::Lock lock(_mutex);
  return _node_checks;
}

std::shared_ptr<repo::PackStore> ApiService::packs() const {
  dannan::contract::Lock lock(_mutex);
  return _packs;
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

void ApiService::faulted(const Exchange& exchange, const std::string& what) {
  _faults.fetch_add(1, std::memory_order_relaxed);
  _log.error(std::string(exchange.head().method_string()) + " " + exchange.path() + " ended on a fault: " + what);
}

dannan::http::Handler ApiService::guard(dannan::http::Handler handler) {
  return http::guarded(std::move(handler), [self = shared_from_this()](const Exchange& exchange, const std::string& what) { self->faulted(exchange, what); });
}

void ApiService::route(dannan::http::Router& router) {
  const auto self = shared_from_this();
  // A call authenticated first, then `step`; `anonymous`: one without a token may go on.
  const auto handle = [self](bool anonymous, void (Call::*step)()) {
    return self->guard([self, anonymous, step](std::shared_ptr<Exchange> exchange) {
      auto call = std::make_shared<Call>();
      call->service = self;
      call->exchange = std::move(exchange);
      call->strand = boost::asio::make_strand(self->_executor);
      call->values = self->_options.settings();
      call->authenticate(anonymous, [call, step] { ((*call).*step)(); });
    });
  };
  dannan::http::RouteOptions small;
  small.body_limit = body_max;
  // The whole of a request, at worst (docs/api.md gives the same sum):
  //   lookup (signing in and the reads before the body)
  //   + body
  //   + lookup (the reads after the body)
  //   + the longest of write, census, peers, claims, refill and readme (a handler has one of them)
  //   + answer (sending it).
  // Each part is answered at its own limit, so the server's two, which only
  // cut the connection, stand above them: `total` is the sum, and `idle`
  // passes the longest a request may be silent.
  const auto work = _options.lookup + std::max({_options.write, _options.census, _options.peers, _options.claims, _options.refill, _options.readme});
  small.idle = std::max(work, _options.lookup + _options.body) + _options.answer;
  small.total = _options.lookup + _options.body + work + _options.answer;

  router.add(dannan::http::Verb::get, "/api/v1/openapi.json", guard([](std::shared_ptr<Exchange> exchange) {
               dannan::http::Response response;
               response.headers.set(bhttp::field::content_type, "application/json");
               response.body = std::string(openapi_document());
               exchange->respond(std::move(response));
             }));
  router.add(dannan::http::Verb::get, "/api/v1/user", handle(false, &Call::get_self), small);
  router.add(dannan::http::Verb::get, "/api/v1/user/repos", handle(false, &Call::list_own_repos), small);
  router.add(dannan::http::Verb::get, "/api/v1/users", handle(false, &Call::list_users), small);
  router.add(dannan::http::Verb::get, "/api/v1/users/{name}/repos", handle(true, &Call::list_owners_repos), small);
  router.add(dannan::http::Verb::get, "/api/v1/repositories", handle(false, &Call::list_repositories), small);
  router.add(dannan::http::Verb::post, "/api/v1/users", handle(false, &Call::create_user), small);
  router.add(dannan::http::Verb::get, "/api/v1/users/{id}", handle(false, &Call::get_user), small);
  router.add(dannan::http::Verb::patch, "/api/v1/users/{id}", handle(false, &Call::change_user), small);
  router.add(dannan::http::Verb::delete_, "/api/v1/users/{id}", handle(false, &Call::delete_user), small);
  router.add(dannan::http::Verb::get, "/api/v1/users/{id}/tokens", handle(false, &Call::list_tokens), small);
  router.add(dannan::http::Verb::post, "/api/v1/users/{id}/tokens", handle(false, &Call::create_token), small);
  router.add(dannan::http::Verb::delete_, "/api/v1/users/{id}/tokens/{token}", handle(false, &Call::delete_token), small);
  router.add(dannan::http::Verb::post, "/api/v1/repos", handle(false, &Call::create_repo), small);
  router.add(dannan::http::Verb::get, "/api/v1/repos/{id}", handle(true, &Call::get_repo), small);
  router.add(dannan::http::Verb::get, "/api/v1/repos/{id}/copies", handle(true, &Call::get_copies), small);
  // After the route above, which hands on what it does not serve: the first that matches wins.
  router.add(dannan::http::Verb::get, "/api/v1/repos/{owner}/{repo}", handle(true, &Call::get_repo_by_name), small);
  router.add(dannan::http::Verb::get, "/api/v1/repos/{owner}/{repo}/readme", handle(true, &Call::get_readme), small);
  for (const char* path : {"/api/v1/repos/{id}", "/api/v1/repos/{owner}/{repo}"}) {
    router.add(dannan::http::Verb::patch, path, handle(false, &Call::change_repo), small);
    router.add(dannan::http::Verb::delete_, path, handle(false, &Call::delete_repo), small);
  }
  router.add(dannan::http::Verb::get, "/api/v1/node/peers", handle(false, &Call::get_peers), small);
  router.add(dannan::http::Verb::get, "/api/v1/node/claims", handle(false, &Call::get_claims), small);
  router.add(dannan::http::Verb::post, "/api/v1/node/claims", handle(false, &Call::make_claims), small);
  router.add(dannan::http::Verb::post, "/api/v1/node/refill", handle(false, &Call::refill), small);
  router.add(dannan::http::Verb::get, "/api/v1/settings", handle(false, &Call::list_settings), small);
  router.add(dannan::http::Verb::get, "/api/v1/settings/{name}", handle(false, &Call::get_setting), small);
  router.add(dannan::http::Verb::put, "/api/v1/settings/{name}", handle(false, &Call::put_setting), small);
  router.add(dannan::http::Verb::delete_, "/api/v1/settings/{name}", handle(false, &Call::delete_setting), small);
}

}  // namespace ilmarinen::api
