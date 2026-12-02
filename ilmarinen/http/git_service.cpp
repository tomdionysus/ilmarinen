//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/http/git_service.h"

#include <boost/asio/strand.hpp>
#include <exception>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#include "ilmarinen/access/access.h"
#include "ilmarinen/auth/authenticate.h"
#include "ilmarinen/http/body.h"
#include "ilmarinen/http/outbox.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/receive_pack.h"
#include "ilmarinen/protocol/response.h"
#include "ilmarinen/repo/advertisement.h"
#include "ilmarinen/repo/ls_refs.h"
#include "ilmarinen/repo/serve.h"
#include "ilmarinen/repo/v0_fetch_command.h"

namespace ilmarinen::http {

namespace bhttp = boost::beast::http;
using dannan::http::Exchange;
using dannan::http::Headers;
using dannan::http::Status;
using directory::AccessLevel;

namespace {

constexpr std::string_view upload_pack = "git-upload-pack";
constexpr std::string_view receive_pack = "git-receive-pack";

std::optional<std::string_view> field(const dannan::http::Request& head, std::string_view name) {
  const auto it = head.find(boost::beast::string_view(name.data(), name.size()));
  if (it == head.end()) return std::nullopt;
  const auto value = it->value();
  return std::string_view(value.data(), value.size());
}

// What git-http-backend sends so no cache keeps an answer.
Headers git_headers(std::string_view content_type) {
  Headers out;
  out.set(bhttp::field::content_type, boost::beast::string_view(content_type.data(), content_type.size()));
  out.set(bhttp::field::cache_control, "no-cache, max-age=0, must-revalidate");
  out.set(bhttp::field::pragma, "no-cache");
  out.set(bhttp::field::expires, "Fri, 01 Jan 1980 00:00:00 GMT");
  return out;
}

void respond_text(const std::shared_ptr<Exchange>& exchange, Status status, std::string text, Headers headers = {}) {
  dannan::http::Response response;
  response.status = status;
  response.headers = std::move(headers);
  response.headers.set(bhttp::field::content_type, "text/plain; charset=utf-8");
  response.body = std::move(text) + "\n";
  exchange->respond(std::move(response));
}

void respond_git(const std::shared_ptr<Exchange>& exchange, std::string_view content_type, std::string body) {
  dannan::http::Response response;
  response.headers = git_headers(content_type);
  response.body = std::move(body);
  exchange->respond(std::move(response));
}

std::string error_packet(const std::string& why) { return protocol::encode_data("ERR " + why); }

std::string service_header(std::string_view service) { return protocol::encode_data("# service=" + std::string(service) + "\n") + protocol::encode_flush(); }

std::string advertisement_type(std::string_view service) { return "application/x-" + std::string(service) + "-advertisement"; }
std::string result_type(std::string_view service) { return "application/x-" + std::string(service) + "-result"; }
std::string request_type(std::string_view service) { return "application/x-" + std::string(service) + "-request"; }

}  // namespace

int requested_version(std::string_view git_protocol) {
  int out = 0;
  while (!git_protocol.empty()) {
    const auto colon = git_protocol.find(':');
    const auto item = git_protocol.substr(0, colon);
    if (item == "version=1") out = 1;
    if (item == "version=2") out = 2;
    if (colon == std::string_view::npos) break;
    git_protocol.remove_prefix(colon + 1);
  }
  return out;
}

std::string repo_name_of(std::string_view segment) {
  if (segment.ends_with(".git")) segment.remove_suffix(4);
  return std::string(segment);
}

// One request, from its admission to its answer.
struct GitService::Call : std::enable_shared_from_this<GitService::Call> {
  std::shared_ptr<GitService> service;
  std::shared_ptr<Exchange> exchange;
  boost::asio::any_io_executor strand;
  std::string_view kind;  // upload_pack or receive_pack
  int version = 0;
  std::optional<directory::User> user;
  // The repository asked for.
  directory::Repo target;
  AccessLevel level = AccessLevel::read;
  std::shared_ptr<const repo::Repositories> repositories;
  std::shared_ptr<const repo::Snapshot> snapshot;

  const GitServiceOptions& options() const { return service->_options; }
  const dannan::status::ScopedLogger& log() const { return service->_log; }

  void unavailable(const std::string& why) {
    log().warn(std::string(kind) + " on /" + path() + " answered 503: " + why);
    Headers headers;
    headers.set(bhttp::field::retry_after, std::to_string(options().retry_after.count()));
    respond_text(exchange, Status::service_unavailable, "this node cannot serve the repository now; try again", std::move(headers));
  }
  void challenge() {
    Headers headers;
    headers.set(bhttp::field::www_authenticate, "Basic realm=\"Ilmarinen\"");
    respond_text(exchange, Status::unauthorized, "authentication required", std::move(headers));
  }
  std::string path() const { return exchange->parameters().at("owner") + "/" + exchange->parameters().at("repo"); }

  // Who asks, and whether they may: `then` runs once they may, at `needed`.
  void admit(AccessLevel needed, std::function<void()> then) {
    repositories = service->repositories();
    if (!repositories) return unavailable("the shard spaces are not open yet");
    const auto authorization = field(exchange->head(), "Authorization");
    const auto now_ns = static_cast<int64_t>(service->_wall->unix_ms()) * 1'000'000;
    auth::authenticate(service->_directory, authorization, now_ns, options().lookup, strand,
                       [self = shared_from_this(), needed, then = std::move(then)](auth::Authenticated who) mutable {
                         using Result = auth::Authenticated::Result;
                         if (who.result == Result::failed) return self->unavailable(who.why);
                         if (who.result == Result::refused) {
                           self->log().info("/" + self->path() + ": " + who.why);
                           return self->challenge();
                         }
                         if (who.result == Result::anonymous && needed >= AccessLevel::write) return self->challenge();
                         self->user = std::move(who.user);
                         const auto& params = self->exchange->parameters();
                         access::resolve(self->service->_directory, params.at("owner"), repo_name_of(params.at("repo")), self->user, who.scope,
                                         self->options().lookup, self->strand, [self, needed, then = std::move(then)](access::Resolved resolved) {
                                           if (!resolved.finished) return self->unavailable(resolved.why);
                                           if (!resolved.repo || !resolved.level) {
                                             if (!self->user) return self->challenge();
                                             return respond_text(self->exchange, Status::not_found, "repository not found");
                                           }
                                           if (*resolved.level < needed) {
                                             if (!self->user) return self->challenge();
                                             return respond_text(self->exchange, Status::forbidden, "you may not push to this repository");
                                           }
                                           self->target = resolved.repo->record;
                                           self->level = *resolved.level;
                                           then();
                                         });
                       });
  }

  // The repository's snapshot, loaded once this node is caught up.
  void load(std::function<void()> then) {
    repo::load_snapshot(
        repositories, service->_packs, target.id, true, options().lookup, strand,
        [self = shared_from_this(), then = std::move(then)](repo::SnapshotLoaded loaded) {
          if (loaded.behind) return self->unavailable("behind its shard's majority: " + loaded.why);
          if (!loaded.finished) return self->unavailable(loaded.why);
          if (!loaded.snapshot) return respond_text(self->exchange, Status::not_found, "repository not found");
          self->snapshot = std::move(loaded.snapshot);
          then();
        },
        options().snapshot);
  }

  // Runs `command` over the snapshot's packs, its response streamed through `outbox`. `failed`
  // ends the answer when it does not finish.
  void stream(repo::Commanded command, std::shared_ptr<Outbox> outbox, std::function<void(const std::string& why)> failed) {
    repo::serve(Outbox::gated(repo::stored_ranges(service->_packs, snapshot), outbox), std::move(command), options().fetch, strand,
                [self = shared_from_this(), outbox, failed = std::move(failed)](repo::Served served) {
                  if (served.finished) return outbox->end();
                  self->log().warn(std::string(self->kind) + " on /" + self->path() + " did not finish: " + served.why);
                  failed(served.why);
                });
  }

  // An answer of only an ERR packet.
  void refuse(const std::string& why) { respond_git(exchange, result_type(kind), error_packet(why)); }

  // --- info/refs --------------------------------------------------------------------------------

  void advertise() {
    if (kind == receive_pack) return load([self = shared_from_this()] { self->advertise_receive_pack(); });
    if (version == 2) {
      protocol::V2Capabilities capabilities{target.format, options().agent};
      return respond_git(exchange, advertisement_type(kind), protocol::encode_v2_advertisement(capabilities));
    }
    load([self = shared_from_this()] { self->advertise_upload_pack_v0(); });
  }

  void advertise_upload_pack_v0() {
    auto outbox = std::make_shared<Outbox>(exchange, Status::ok, git_headers(advertisement_type(kind)), options().outbox_bytes);
    outbox->append(service_header(kind));
    protocol::V0Capabilities capabilities{target.format, options().agent, true};
    std::shared_ptr<repo::LsRefsCommand> command;
    try {
      command = std::make_shared<repo::LsRefsCommand>(
          target.format, capabilities, version == 1, snapshot->meta, snapshot->refs, snapshot->locator(), snapshot->packs,
          [outbox](std::string_view bytes) { outbox->append(bytes); }, options().fetch_command.reader);
    } catch (const std::exception& error) {
      outbox->append(error_packet(error.what()));
      return outbox->end();
    }
    stream(repo::commanded(command), outbox, [outbox](const std::string& why) {
      outbox->append(error_packet(why));
      outbox->end();
    });
  }

  void advertise_receive_pack() {
    std::vector<protocol::AdvertisedRef> refs;
    for (const auto& entry : repo::advertised_refs(snapshot->meta, snapshot->refs))
      if (entry.name != "HEAD" && entry.id) refs.push_back({entry.name, *entry.id});
    protocol::ReceivePackCapabilities capabilities = options().push_options.capabilities;
    capabilities.format = target.format;
    capabilities.agent = options().agent;
    std::string body = service_header(kind);
    if (version == 1) body += protocol::encode_data("version 1\n");
    body += protocol::encode_receive_pack_advertisement(refs, capabilities);
    respond_git(exchange, advertisement_type(kind), std::move(body));
  }

  // --- POST git-upload-pack ----------------------------------------------------------------------

  // Reads the whole request body, bounded, into `body`, then `then`.
  void read_request(std::shared_ptr<BodyReader> reader, std::shared_ptr<std::vector<uint8_t>> body, std::function<void()> then) {
    reader->next([self = shared_from_this(), reader, body, then = std::move(then)](BodyPiece piece) mutable {
      if (!piece.bytes) {
        if (piece.too_large) return respond_text(self->exchange, Status::payload_too_large, "the request is past its limit");
        return respond_text(self->exchange, Status::bad_request, "the request body could not be read: " + piece.why);
      }
      if (piece.bytes->empty()) return then();
      body->insert(body->end(), piece.bytes->begin(), piece.bytes->end());
      self->read_request(reader, body, std::move(then));
    });
  }

  void upload(const std::vector<uint8_t>& body) {
    std::vector<protocol::Packet> packets;
    try {
      protocol::PktLineReader reader;
      reader.feed(body);
      while (auto packet = reader.next()) packets.push_back(std::move(*packet));
      if (version == 2) return upload_v2(packets);
      upload_v0(packets);
    } catch (const std::exception& error) {
      refuse(error.what());
    }
  }

  void upload_v2(const std::vector<protocol::Packet>& packets) {
    protocol::RequestReader reader(options().v2_request);
    for (const auto& packet : packets) {
      auto got = reader.add(packet);
      if (!got) continue;
      if (std::holds_alternative<protocol::EndOfSession>(*got)) return respond_git(exchange, result_type(kind), {});
      auto request = std::get<protocol::CommandRequest>(std::move(*got));
      if (const auto format = request.capability("object-format"); format && *format != git::format_name(target.format))
        throw protocol::ProtocolError("the repository's object format is " + std::string(git::format_name(target.format)));
      if (request.command == "ls-refs") {
        auto arguments = protocol::parse_ls_refs(request.arguments, options().ls_refs_limits);
        return load([self = shared_from_this(), arguments = std::move(arguments)] { self->ls_refs(arguments); });
      }
      if (request.command == "fetch") {
        auto arguments = protocol::parse_fetch(target.format, request.arguments, options().fetch_limits);
        return load([self = shared_from_this(), arguments = std::move(arguments)] { self->fetch_v2(arguments); });
      }
      throw protocol::ProtocolError("unknown command '" + request.command + "'");
    }
    throw protocol::ProtocolError("the request ended before its flush");
  }

  void ls_refs(const protocol::LsRefsArguments& arguments) {
    auto outbox = std::make_shared<Outbox>(exchange, Status::ok, git_headers(result_type(kind)), options().outbox_bytes);
    std::shared_ptr<repo::LsRefsCommand> command;
    try {
      command = std::make_shared<repo::LsRefsCommand>(
          target.format, arguments, snapshot->meta, snapshot->refs, snapshot->locator(), snapshot->packs,
          [outbox](std::string_view bytes) { outbox->append(bytes); }, options().fetch_command.reader);
    } catch (const std::exception& error) {
      outbox->append(error_packet(error.what()));
      return outbox->end();
    }
    stream(repo::commanded(command), outbox, [outbox](const std::string& why) {
      outbox->append(error_packet(why));
      outbox->end();
    });
  }

  void fetch_v2(const protocol::FetchArguments& arguments) {
    auto outbox = std::make_shared<Outbox>(exchange, Status::ok, git_headers(result_type(kind)), options().outbox_bytes);
    const auto held = snapshot;
    const repo::RefResolver resolve = [held](const std::string& name) { return held->resolve(name); };
    std::shared_ptr<repo::FetchCommand> command;
    try {
      command = std::make_shared<repo::FetchCommand>(
          target.format, arguments, resolve, held->tags(), held->locator(), held->packs, [outbox](std::string_view bytes) { outbox->append(bytes); },
          options().fetch_command);
    } catch (const std::exception& error) {
      outbox->append(error_packet(error.what()));
      return outbox->end();
    }
    stream(repo::commanded(command), outbox, [outbox, command](const std::string& why) {
      // Once the pack has begun, its side-band carries the error.
      if (command->pack_started()) {
        const std::string message = "fatal: " + why + "\n";
        outbox->append(
            protocol::encode_sideband(protocol::Band::error, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(message.data()), message.size())));
        outbox->append(protocol::encode_flush());
      } else {
        outbox->append(error_packet(why));
      }
      outbox->end();
    });
  }

  void upload_v0(const std::vector<protocol::Packet>& packets) {
    protocol::UploadRequestReader reader(protocol::V0Capabilities{target.format, options().agent, true}, options().fetch_limits);
    for (const auto& packet : packets) {
      if (auto request = reader.add(packet)) {
        return load([self = shared_from_this(), request = std::move(*request)] { self->fetch_v0(request); });
      }
    }
    throw protocol::ProtocolError("the request ended before its flush");
  }

  void fetch_v0(const protocol::UploadRequest& request) {
    auto outbox = std::make_shared<Outbox>(exchange, Status::ok, git_headers(result_type(kind)), options().outbox_bytes);
    const auto held = snapshot;
    const repo::RefResolver resolve = [held](const std::string& name) { return held->resolve(name); };
    std::shared_ptr<repo::V0FetchCommand> command;
    try {
      command = std::make_shared<repo::V0FetchCommand>(
          target.format, request, resolve, held->advertised(), held->tags(), held->locator(), held->packs,
          [outbox](std::string_view bytes) { outbox->append(bytes); }, options().fetch_command);
    } catch (const std::exception& error) {
      outbox->append(error_packet(error.what()));
      return outbox->end();
    }
    const bool sideband = request.side_band_64k;
    stream(repo::commanded(command), outbox, [self = shared_from_this(), outbox, command, sideband](const std::string& why) {
      if (!command->pack_started()) {
        outbox->append(error_packet(why));
        return outbox->end();
      }
      if (!sideband) {
        // A raw pack cut short: the client sees the stream end before the pack does.
        self->exchange.reset();
        return outbox->abort();
      }
      const std::string message = "fatal: " + why + "\n";
      outbox->append(
          protocol::encode_sideband(protocol::Band::error, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(message.data()), message.size())));
      outbox->append(protocol::encode_flush());
      outbox->end();
    });
  }

  // --- POST git-receive-pack ---------------------------------------------------------------------

  void push(std::shared_ptr<BodyReader> reader) {
    repo::Push::start(repositories, service->_packs, service->_blocking, target.id, options().spool, level >= AccessLevel::write, options().push_options,
                      options().lookup, strand, [self = shared_from_this(), reader](repo::PushStarted started) {
                        if (started.behind) return self->unavailable("behind its shard's majority: " + started.why);
                        if (!started.finished) return self->unavailable(started.why);
                        if (!started.push) return respond_text(self->exchange, Status::not_found, "repository not found");
                        self->feed(reader, started.push);
                      });
  }

  void feed(std::shared_ptr<BodyReader> reader, std::shared_ptr<repo::Push> push) {
    reader->next([self = shared_from_this(), reader, push](BodyPiece piece) {
      if (!piece.bytes) {
        if (piece.too_large) return respond_text(self->exchange, Status::payload_too_large, "the push is past its limit");
        return respond_text(self->exchange, Status::bad_request, "the push could not be read: " + piece.why);
      }
      if (piece.bytes->empty()) return self->finish(push);
      push->feed(std::move(*piece.bytes), self->strand, [self, reader, push](std::optional<std::string> refused) {
        if (refused) return respond_text(self->exchange, Status::bad_request, *refused);
        self->feed(reader, push);
      });
    });
  }

  void finish(std::shared_ptr<repo::Push> push) {
    push->finish(options().push, strand, [self = shared_from_this(), push](repo::Pushed pushed) {
      if (!pushed.finished) {
        self->log().warn("a push to /" + self->path() + " could not be answered: " + pushed.why);
        return respond_text(self->exchange, Status::internal_server_error, "the push could not be answered: " + pushed.why);
      }
      if (pushed.committed && !pushed.committed->done()) self->log().info("a push to /" + self->path() + " was not committed: " + pushed.committed->why);
      respond_git(self->exchange, result_type(self->kind), std::move(pushed.report));
    });
  }
};

std::shared_ptr<GitService> GitService::make(std::shared_ptr<const directory::Directory> directory, std::shared_ptr<repo::PackStore> packs,
                                             boost::asio::any_io_executor executor, boost::asio::any_io_executor blocking, GitServiceOptions options,
                                             dannan::status::ScopedLogger log, const dannan::contract::WallClock* wall) {
  return std::make_shared<GitService>(std::move(directory), std::move(packs), std::move(executor), std::move(blocking), std::move(options), std::move(log),
                                      wall);
}

GitService::GitService(std::shared_ptr<const directory::Directory> directory, std::shared_ptr<repo::PackStore> packs, boost::asio::any_io_executor executor,
                       boost::asio::any_io_executor blocking, GitServiceOptions options, dannan::status::ScopedLogger log,
                       const dannan::contract::WallClock* wall)
    : _directory(std::move(directory)),
      _packs(std::move(packs)),
      _executor(std::move(executor)),
      _blocking(std::move(blocking)),
      _options(std::move(options)),
      _log(std::move(log)),
      _wall(wall) {}

void GitService::serve_repositories(std::shared_ptr<const repo::Repositories> repositories) {
  dannan::contract::Lock lock(_mutex);
  _repositories = std::move(repositories);
}

std::shared_ptr<const repo::Repositories> GitService::repositories() const {
  dannan::contract::Lock lock(_mutex);
  return _repositories;
}

void GitService::route(dannan::http::Router& router) {
  const auto self = shared_from_this();
  const auto call_for = [self](std::shared_ptr<Exchange> exchange, std::string_view kind) {
    auto call = std::make_shared<Call>();
    call->service = self;
    call->exchange = std::move(exchange);
    call->strand = boost::asio::make_strand(self->_executor);
    call->kind = kind;
    if (const auto protocol = field(call->exchange->head(), "Git-Protocol")) call->version = requested_version(*protocol);
    return call;
  };
  // The body as sent: gzipped or not, anything else refused.
  const auto encoding = [](const std::shared_ptr<Exchange>& exchange) -> std::optional<bool> {
    const auto coding = field(exchange->head(), "Content-Encoding");
    if (!coding || coding->empty() || *coding == "identity") return false;
    if (*coding == "gzip" || *coding == "x-gzip") return true;
    return std::nullopt;
  };

  dannan::http::RouteOptions advertisement;
  advertisement.idle = _options.idle;
  router.add(
      dannan::http::Verb::get, "/{owner}/{repo}/info/refs",
      [call_for](std::shared_ptr<Exchange> exchange) {
        const auto& query = exchange->query();
        const auto services = query.equal_range("service");
        std::string_view kind;
        if (query.count("service") == 1) {
          if (services.first->second == upload_pack) kind = upload_pack;
          if (services.first->second == receive_pack) kind = receive_pack;
        }
        if (kind.empty()) return respond_text(exchange, Status::forbidden, "this server speaks smart HTTP only: ask for ?service=git-upload-pack");
        auto call = call_for(std::move(exchange), kind);
        call->admit(kind == receive_pack ? AccessLevel::write : AccessLevel::read, [call] { call->advertise(); });
      },
      advertisement);

  dannan::http::RouteOptions upload;
  upload.idle = _options.idle;
  upload.body_limit = _options.upload_request_bytes;
  router.add(
      dannan::http::Verb::post, "/{owner}/{repo}/git-upload-pack",
      [call_for, encoding, limit = _options.upload_request_bytes](std::shared_ptr<Exchange> exchange) {
        if (field(exchange->head(), "Content-Type") != request_type(upload_pack))
          return respond_text(exchange, Status::unsupported_media_type, "the request is not " + request_type(upload_pack));
        const auto gzip = encoding(exchange);
        if (!gzip) return respond_text(exchange, Status::unsupported_media_type, "the request's content coding is not gzip");
        auto call = call_for(std::move(exchange), upload_pack);
        call->admit(AccessLevel::read, [call, gzip = *gzip, limit] {
          auto reader = std::make_shared<BodyReader>(call->exchange, gzip, limit, call->options().body_piece, call->strand);
          auto body = std::make_shared<std::vector<uint8_t>>();
          call->read_request(reader, body, [call, body] { call->upload(*body); });
        });
      },
      upload);

  dannan::http::RouteOptions push;
  push.idle = _options.idle;
  push.body_limit = _options.push_options.receive.pack.max_pack_bytes + _options.push_request_overhead;
  router.add(
      dannan::http::Verb::post, "/{owner}/{repo}/git-receive-pack",
      [call_for, encoding, limit = push.body_limit](std::shared_ptr<Exchange> exchange) {
        if (field(exchange->head(), "Content-Type") != request_type(receive_pack))
          return respond_text(exchange, Status::unsupported_media_type, "the request is not " + request_type(receive_pack));
        const auto gzip = encoding(exchange);
        if (!gzip) return respond_text(exchange, Status::unsupported_media_type, "the request's content coding is not gzip");
        auto call = call_for(std::move(exchange), receive_pack);
        call->admit(AccessLevel::write, [call, gzip = *gzip, limit] {
          call->push(std::make_shared<BodyReader>(call->exchange, gzip, limit, call->options().body_piece, call->strand));
        });
      },
      push);
}

}  // namespace ilmarinen::http
