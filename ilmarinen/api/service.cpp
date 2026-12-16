//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/api/service.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <cctype>
#include <functional>
#include <utility>
#include <variant>
#include <vector>

#include "dannan/identity/random_id.h"
#include "ilmarinen/access/access.h"
#include "ilmarinen/api/model.h"
#include "ilmarinen/auth/authenticate.h"
#include "ilmarinen/auth/token.h"
#include "ilmarinen/http/route_guard.h"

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

  // Who asks: `then` runs for a user, or for anonymous when `anonymous` may.
  void authenticate(bool anonymous, std::function<void()> then) {
    auth::authenticate(names(), field(exchange->head(), "Authorization"), service->now_ns(), options().lookup, strand,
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

  // The request's body, as JSON's text.
  void body(std::function<void(std::string)> then) {
    if (!is_json(field(exchange->head(), "Content-Type")))
      return problem(Status::unsupported_media_type, code_unsupported, "the request body must be application/json");
    exchange->read_whole(body_max, guard([self = shared_from_this(), then = std::move(then)](std::optional<std::string> got, std::string why) {
                           boost::asio::post(self->strand, self->guard([self, got = std::move(got), why = std::move(why), then] {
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

  // The owner's name, read: none when the owner is gone.
  void owner_name(const directory::Owner& owner, std::function<void(std::optional<std::string>)> then) {
    auto fail = [self = shared_from_this()](const std::string& why) { self->unavailable("the owner could not be read: " + why); };
    if (owner.kind == directory::OwnerKind::user) {
      directory::UserId id;
      id.bytes = owner.id;
      return names()->user(id, options().lookup, strand, guard([fail, then = std::move(then)](directory::Found<directory::Named<directory::User>> found) {
                             if (!found.finished) return fail(found.why);
                             then(found.value ? std::optional<std::string>(found.value->entry.record.name) : std::nullopt);
                           }));
    }
    directory::OrgId id;
    id.bytes = owner.id;
    names()->org(id, options().lookup, strand, guard([fail, then = std::move(then)](directory::Found<directory::Named<directory::Org>> found) {
                   if (!found.finished) return fail(found.why);
                   then(found.value ? std::optional<std::string>(found.value->entry.record.name) : std::nullopt);
                 }));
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
    names()->user(*id, options().lookup, strand, guard([self = shared_from_this()](directory::Found<directory::Named<directory::User>> found) {
      if (!found.finished) return self->unavailable("the user could not be read: " + found.why);
      if (!found.value) return self->not_found("user");
      self->send(Status::ok, user_json(found.value->entry.record, found.value->holds_name));
    }));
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
      self->names()->user(id, self->options().lookup, self->strand,
                          self->guard([self, id, asked, now](directory::Found<directory::Named<directory::User>> found) {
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
    names()->token(*token, options().lookup, strand, guard([self = shared_from_this(), id = *id, token = *token](directory::Found<directory::Token> found) {
      if (!found.finished) return self->unavailable("the token could not be read: " + found.why);
      if (!found.value || found.value->user != id) return self->not_found("token");
      self->names()->remove_token(token, self->options().write, self->strand, self->guard([self, token](directory::Written written) {
        if (!written.done()) return self->unavailable("the token could not be removed: " + written.why);
        self->log().info("token " + dannan::identity::to_string(token) + " revoked");
        dannan::http::Response response;
        response.status = Status::no_content;
        self->exchange->respond(std::move(response));
      }));
    }));
  }

  void create_repo() {
    body([self = shared_from_this()](std::string text) {
      auto read = read_new_repo(text);
      NewRepo asked;
      if (!self->take(read, asked)) return;
      self->names()->owner(asked.owner, self->options().lookup, self->strand, self->guard([self, asked](directory::Found<directory::Owner> owner) {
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
                              self->guard([self, asked, at = *owner.value, writes](directory::Found<directory::Member> member) {
                                if (!member.finished) return self->unavailable("the membership could not be read: " + member.why);
                                if (!member.value || member.value->role != directory::OrgRole::owner || !writes)
                                  return self->forbidden("an organisation's repository is made by its owners with a repo:write token, or by an administrator");
                                self->found_repo(asked, at);
                              }));
      }));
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
                         guard([self = shared_from_this(), made](repo::Committed committed) {
                           if (!committed.done()) return self->unavailable("the repository's shard did not hold it: " + committed.why);
                           self->names()->create_repo(made, self->options().write, self->strand, self->guard([self, made](directory::Written written) {
                             if (written.outcome == directory::Written::Outcome::conflict)
                               return self->problem(Status::conflict, code_conflict, "the owner already has a repository named " + made.name);
                             if (!written.done()) return self->unavailable("the repository could not be named: " + written.why);
                             self->owner_name(made.owner, [self, made](std::optional<std::string> name) {
                               self->log().info("repository " + name.value_or("?") + "/" + made.name + " made");
                               Headers headers;
                               headers.set(bhttp::field::location, "/api/v1/repos/" + dannan::identity::to_string(made.id));
                               self->send(Status::created, repo_json(made, name.value_or(""), self->options().public_url), std::move(headers));
                             });
                           }));
                         }));
  }

  void get_repo() {
    const auto id = id_in_path<directory::RepoId>(exchange->parameters().at("id"));
    if (!id) return user ? not_found("repository") : unauthenticated();
    access::resolve(names(), *id, user, reads_at(), options().lookup, strand,
                    guard([self = shared_from_this()](access::Resolved resolved) { self->show_repo(resolved); }));
  }

  void get_repo_by_name() { show_named(exchange->parameters().at("owner"), exchange->parameters().at("repo")); }

  void show_named(const std::string& owner, const std::string& name) {
    access::resolve(names(), owner, name, user, reads_at(), options().lookup, strand,
                    guard([self = shared_from_this()](access::Resolved resolved) { self->show_repo(resolved); }));
  }

  // An administrator's admin token sees every repository here; through git it reaches none.
  std::optional<AccessLevel> reads_at() const { return administer ? std::optional<AccessLevel>(AccessLevel::admin) : scope; }

  void show_repo(const access::Resolved& resolved) {
    if (!resolved.finished) return unavailable(resolved.why);
    if (!resolved.repo || !resolved.level) return user ? not_found("repository") : unauthenticated();
    const auto made = resolved.repo->record;
    owner_name(made.owner, [self = shared_from_this(), made](std::optional<std::string> owner) {
      if (!owner) return self->not_found("repository");
      self->send(Status::ok, repo_json(made, *owner, self->options().public_url));
    });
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
    access::resolve(names(), *id, user, AccessLevel::admin, options().lookup, strand,
                    guard([self = shared_from_this(), id = *id, asked, census = std::move(census)](access::Resolved resolved) {
                      if (!resolved.finished) return self->unavailable(resolved.why);
                      if (!resolved.repo || !resolved.level) return self->show_named(asked, "copies");
                      census->count(id, self->options().census, self->strand, self->guard([self, id](repo::Census counted) {
                        if (!counted.finished) return self->unavailable("the copy census did not finish: " + counted.why);
                        self->send(Status::ok, copies_json(id, counted));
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
                          self->send(Status::ok, peers_json(given->self, report, given->owed(), given->figures()));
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
                                             dannan::status::ScopedLogger log, std::atomic<uint64_t>& faults, const dannan::contract::WallClock* wall) {
  return std::make_shared<ApiService>(std::move(directory), std::move(executor), std::move(options), std::move(log), faults, wall);
}

ApiService::ApiService(std::shared_ptr<const directory::Directory> directory, boost::asio::any_io_executor executor, ApiOptions options,
                       dannan::status::ScopedLogger log, std::atomic<uint64_t>& faults, const dannan::contract::WallClock* wall)
    : _directory(std::move(directory)), _executor(std::move(executor)), _options(std::move(options)), _log(std::move(log)), _faults(faults), _wall(wall) {}

void ApiService::serve_repositories(std::shared_ptr<const repo::Repositories> repositories, std::shared_ptr<const repo::CopyCensus> census) {
  dannan::contract::Lock lock(_mutex);
  _repositories = std::move(repositories);
  _census = std::move(census);
}

void ApiService::serve_node(std::shared_ptr<const NodeChecks> checks) {
  dannan::contract::Lock lock(_mutex);
  _node_checks = std::move(checks);
}

std::shared_ptr<const NodeChecks> ApiService::node_checks() const {
  dannan::contract::Lock lock(_mutex);
  return _node_checks;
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
      call->authenticate(anonymous, [call, step] { ((*call).*step)(); });
    });
  };
  dannan::http::RouteOptions small;
  small.body_limit = body_max;

  router.add(dannan::http::Verb::get, "/api/v1/openapi.json", guard([](std::shared_ptr<Exchange> exchange) {
               dannan::http::Response response;
               response.headers.set(bhttp::field::content_type, "application/json");
               response.body = std::string(openapi_document());
               exchange->respond(std::move(response));
             }));
  router.add(dannan::http::Verb::get, "/api/v1/user", handle(false, &Call::get_self), small);
  router.add(dannan::http::Verb::post, "/api/v1/users", handle(false, &Call::create_user), small);
  router.add(dannan::http::Verb::get, "/api/v1/users/{id}", handle(false, &Call::get_user), small);
  router.add(dannan::http::Verb::post, "/api/v1/users/{id}/tokens", handle(false, &Call::create_token), small);
  router.add(dannan::http::Verb::delete_, "/api/v1/users/{id}/tokens/{token}", handle(false, &Call::delete_token), small);
  router.add(dannan::http::Verb::post, "/api/v1/repos", handle(false, &Call::create_repo), small);
  router.add(dannan::http::Verb::get, "/api/v1/repos/{id}", handle(true, &Call::get_repo), small);
  router.add(dannan::http::Verb::get, "/api/v1/repos/{id}/copies", handle(true, &Call::get_copies), small);
  // After the route above, which hands on what it does not serve: the first that matches wins.
  router.add(dannan::http::Verb::get, "/api/v1/repos/{owner}/{repo}", handle(true, &Call::get_repo_by_name), small);
  router.add(dannan::http::Verb::get, "/api/v1/node/peers", handle(false, &Call::get_peers), small);
  router.add(dannan::http::Verb::get, "/api/v1/node/claims", handle(false, &Call::get_claims), small);
  router.add(dannan::http::Verb::post, "/api/v1/node/claims", handle(false, &Call::make_claims), small);
  router.add(dannan::http::Verb::post, "/api/v1/node/refill", handle(false, &Call::refill), small);
}

}  // namespace ilmarinen::api
