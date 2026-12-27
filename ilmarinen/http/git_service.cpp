//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/http/git_service.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <cctype>
#include <exception>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#include "dannan/encoding/base.h"
#include "ilmarinen/access/access.h"
#include "ilmarinen/auth/authenticate.h"
#include "ilmarinen/http/body.h"
#include "ilmarinen/http/outbox.h"
#include "ilmarinen/http/route_guard.h"
#include "ilmarinen/lfs/batch.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/receive_pack.h"
#include "ilmarinen/protocol/response.h"
#include "ilmarinen/repo/advertisement.h"
#include "ilmarinen/repo/lfs_store.h"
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
constexpr std::string_view lfs_kind = "lfs";
constexpr std::string_view lfs_media = "application/vnd.git-lfs+json";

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

void respond_lfs(const std::shared_ptr<Exchange>& exchange, Status status, std::string body) {
  dannan::http::Response response;
  response.status = status;
  response.headers.set(bhttp::field::content_type, boost::beast::string_view(lfs_media.data(), lfs_media.size()));
  response.body = std::move(body);
  exchange->respond(std::move(response));
}

// Whether the request is a Git LFS JSON body (a charset may follow).
bool lfs_body(const std::shared_ptr<Exchange>& exchange) {
  const auto type = field(exchange->head(), "Content-Type");
  return type && type->starts_with(lfs_media) && (type->size() == lfs_media.size() || (*type)[lfs_media.size()] == ';');
}

std::optional<repo::LfsOid> lfs_oid_of(std::string_view hex) {
  if (!lfs::valid_oid(hex)) return std::nullopt;
  const auto bytes = dannan::encoding::unhex(hex);
  if (!bytes || bytes->size() != repo::LfsOid{}.size()) return std::nullopt;
  repo::LfsOid out;
  std::copy(bytes->begin(), bytes->end(), out.begin());
  return out;
}

// A Host field as an origin's host takes it: letters, digits, '-', '.',
// and a port or a bracketed address.
bool plain_host(std::string_view host) {
  if (host.empty() || host.size() > 261) return false;
  return std::all_of(host.begin(), host.end(),
                     [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '.' || c == ':' || c == '[' || c == ']'; });
}

// A decimal Content-Length, or none.
std::optional<uint64_t> length_of(std::string_view text) {
  if (text.empty() || text.size() > 19) return std::nullopt;
  uint64_t out = 0;
  for (const char c : text) {
    if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
    out = out * 10 + static_cast<uint64_t>(c - '0');
  }
  return out;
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

  // A request's work that threw (law 1: it ends this request alone):
  // damaged stored state or a defect, reported as an error and counted, so
  // an operator sees it rather than a quiet 500.
  void faulted(const std::string& what) {
    service->_faults.fetch_add(1, std::memory_order_relaxed);
    log().error(std::string(kind) + " on /" + path() + " (repository " + dannan::encoding::hex(target.id.bytes) + ") ended on a fault: " + what);
  }
  // The repository's stored objects found damaged (law 1: this request ends
  // alone): no code of ours threw, so it is counted apart from faults, and
  // logged as an error naming the repository, and the pack and offset where
  // the reader knew them.
  void damaged(const std::string& what) {
    service->_damage.fetch_add(1, std::memory_order_relaxed);
    log().error(std::string(kind) + " on /" + path() + " (repository " + dannan::encoding::hex(target.id.bytes) + ") found damaged stored state: " + what);
  }

  // `work`, a completion this request continues on: what it throws ends this
  // request on a fault (http/route_guard.h), never the event loop.
  template <class Work>
  auto guard(Work work) {
    return [self = shared_from_this(), work = std::move(work)](auto&&... args) mutable {
      run_guarded(self->exchange, [&self](const std::string& what) { self->faulted(what); }, [&] { work(std::forward<decltype(args)>(args)...); });
    };
  }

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
                       guard([self = shared_from_this(), needed, then = std::move(then)](auth::Authenticated who) mutable {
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
                                         self->options().lookup, self->strand, self->guard([self, needed, then = std::move(then)](access::Resolved resolved) {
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
                                         }));
                       }));
  }

  // A fetch that finds the indexes behind the packs asks for their build:
  // speculative work, never waited for (law 2).
  void index_if_behind(const repo::Snapshot& held) {
    if (held.indexes_behind() && service->_maintenance) service->_maintenance->after_fetch(repositories, target.id);
  }

  // The repository's snapshot, loaded once this node is caught up.
  void load(std::function<void()> then) {
    repo::load_snapshot(repositories, service->_packs, target.id, true, options().lookup, strand,
                        guard([self = shared_from_this(), then = std::move(then)](repo::SnapshotLoaded loaded) {
                          if (!loaded.finished) return self->unavailable(loaded.why);
                          if (!loaded.snapshot) return respond_text(self->exchange, Status::not_found, "repository not found");
                          self->snapshot = std::move(loaded.snapshot);
                          then();
                        }),
                        options().snapshot);
  }

  // `why`, with the repository's lost packs named when it has any: what the
  // command lacked may be in one of them.
  std::string naming_lost(const std::string& why) const {
    const auto lost = snapshot->lost_text();
    return lost.empty() ? why : why + "; " + lost;
  }

  // Runs `command` over the snapshot's packs, its response streamed through `outbox`. `failed`
  // ends the answer when it does not finish.
  void stream(repo::Commanded command, std::shared_ptr<Outbox> outbox, std::function<void(const std::string& why)> failed) {
    repo::serve(Outbox::gated(repo::stored_ranges(service->_packs, snapshot), outbox), std::move(command), service->_packs->time(), options().fetch, strand,
                guard([self = shared_from_this(), outbox, failed = std::move(failed)](repo::Served served) {
                  if (served.finished) return outbox->end();
                  const auto why = self->naming_lost(served.why);
                  // An object not there is no damage while a pack is known to be lost.
                  if (served.damage && self->snapshot->lost.empty()) {
                    self->damaged(why);
                  } else {
                    self->log().warn(std::string(self->kind) + " on /" + self->path() + " did not finish: " + why);
                  }
                  failed(why);
                }));
  }

  // Ends the answer of a command that could not be made. An ordinary refusal
  // is the client's to read; with a pack lost, the operator is told too.
  void refuse_command(const std::string& refusal, Outbox& outbox) {
    const auto why = naming_lost(refusal);
    if (!snapshot->lost.empty()) log().warn(std::string(kind) + " on /" + path() + " did not finish: " + why);
    outbox.append(error_packet(why));
    outbox.end();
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
      return refuse_command(error.what(), *outbox);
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
    reader->next(guard([self = shared_from_this(), reader, body, then = std::move(then)](BodyPiece piece) mutable {
      if (!piece.bytes) {
        if (piece.too_large) return respond_text(self->exchange, Status::payload_too_large, "the request is past its limit");
        return respond_text(self->exchange, Status::bad_request, "the request body could not be read: " + piece.why);
      }
      if (piece.bytes->empty()) return then();
      body->insert(body->end(), piece.bytes->begin(), piece.bytes->end());
      self->read_request(reader, body, std::move(then));
    }));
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
        auto arguments = protocol::parse_ls_refs(request.arguments);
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
      return refuse_command(error.what(), *outbox);
    }
    stream(repo::commanded(command), outbox, [outbox](const std::string& why) {
      outbox->append(error_packet(why));
      outbox->end();
    });
  }

  void fetch_v2(const protocol::FetchArguments& arguments) {
    auto outbox = std::make_shared<Outbox>(exchange, Status::ok, git_headers(result_type(kind)), options().outbox_bytes);
    const auto held = snapshot;
    index_if_behind(*held);
    const repo::RefResolver resolve = [held](const std::string& name) { return held->resolve(name); };
    std::shared_ptr<repo::FetchCommand> command;
    try {
      command = std::make_shared<repo::FetchCommand>(
          target.format, arguments, resolve, held->tags(), held->locator(), held->packs, [outbox](std::string_view bytes) { outbox->append(bytes); },
          options().fetch_command, held->reach);
    } catch (const std::exception& error) {
      return refuse_command(error.what(), *outbox);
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
    index_if_behind(*held);
    const repo::RefResolver resolve = [held](const std::string& name) { return held->resolve(name); };
    std::shared_ptr<repo::V0FetchCommand> command;
    try {
      command = std::make_shared<repo::V0FetchCommand>(
          target.format, request, resolve, held->advertised(), held->tags(), held->locator(), held->packs,
          [outbox](std::string_view bytes) { outbox->append(bytes); }, options().fetch_command, held->reach);
    } catch (const std::exception& error) {
      return refuse_command(error.what(), *outbox);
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
    repo::Push::start(repositories, service->_packs, service->_blocking, target.id, options().spool, service->_spool, service->_entropy,
                      level >= AccessLevel::write, options().push_options, options().lookup, strand,
                      guard([self = shared_from_this(), reader](repo::PushStarted started) {
                        if (!started.finished) return self->unavailable(started.why);
                        if (!started.push) return respond_text(self->exchange, Status::not_found, "repository not found");
                        self->feed(reader, started.push);
                      }));
  }

  void feed(std::shared_ptr<BodyReader> reader, std::shared_ptr<repo::Push> push) {
    reader->next(guard([self = shared_from_this(), reader, push](BodyPiece piece) {
      if (!piece.bytes) {
        if (piece.too_large) return respond_text(self->exchange, Status::payload_too_large, "the push is past its limit");
        return respond_text(self->exchange, Status::bad_request, "the push could not be read: " + piece.why);
      }
      if (piece.bytes->empty()) return self->finish(push);
      push->feed(std::move(*piece.bytes), self->strand, self->guard([self, reader, push](std::optional<std::string> refused) {
        if (refused) return respond_text(self->exchange, Status::bad_request, *refused);
        self->feed(reader, push);
      }));
    }));
  }

  void finish(std::shared_ptr<repo::Push> push) {
    push->finish(options().push, strand, guard([self = shared_from_this(), push](repo::Pushed pushed) {
                   if (!pushed.fault.empty()) {
                     self->faulted(pushed.fault);
                     return respond_text(self->exchange, Status::internal_server_error, "the push could not be answered: " + pushed.why);
                   }
                   if (!pushed.damage.empty()) {
                     self->damaged(pushed.damage);
                     return respond_text(self->exchange, Status::internal_server_error, "the push could not be answered: " + pushed.why);
                   }
                   if (pushed.unavailable) return self->unavailable(pushed.why);
                   if (!pushed.finished) {
                     self->log().warn("a push to /" + self->path() + " could not be answered: " + pushed.why);
                     return respond_text(self->exchange, Status::internal_server_error, "the push could not be answered: " + pushed.why);
                   }
                   if (!pushed.pack_refused.empty()) self->log().info("a push to /" + self->path() + " had its pack refused: " + pushed.pack_refused);
                   if (pushed.committed && !pushed.committed->done())
                     self->log().info("a push to /" + self->path() + " was not committed: " + pushed.committed->why);
                   // Speculative work, never waited for (law 2): the indexes catch up
                   // after the client has its answer.
                   if (pushed.committed && pushed.committed->done() && self->service->_maintenance)
                     self->service->_maintenance->after_push(self->repositories, self->target.id);
                   respond_git(self->exchange, result_type(self->kind), std::move(pushed.report));
                 }));
  }

  // --- Git LFS -----------------------------------------------------------------------------------

  using At = std::optional<dagda::heads::HeadIdentity>;

  // The head to read LFS objects at, as a snapshot's load chooses it (design
  // 4.5): the caught-up answer's, the peers' heads taken when this node is
  // behind, or its own view when alone or unheard.
  void lfs_view(std::function<void(At)> then) {
    repositories->caught_up(target.id, options().lookup, strand, guard([self = shared_from_this(), then = std::move(then)](dagda::CaughtUp answer) mutable {
                              if (answer.finished && answer.caught_up) return then(answer.at);
                              if (!answer.finished || answer.behind.empty()) return then(std::nullopt);
                              self->repositories->converge(self->target.id, self->options().lookup, self->strand,
                                                           self->guard([then = std::move(then)](repo::Found<bool> converged) {
                                                             if (converged.finished && converged.value) return then(converged.at);
                                                             then(std::nullopt);
                                                           }));
                            }));
  }

  // Where the object's bytes are: none for an object not held whole.
  void lfs_find(const repo::LfsOid& oid, At at, std::function<void(std::optional<repo::LfsValue>)> then) {
    repositories->lfs(target.id, oid, at, options().lookup, strand,
                      guard([self = shared_from_this(), then = std::move(then)](repo::Found<repo::LfsSlot> found) {
                        if (!found.finished) return self->unavailable(found.why);
                        if (!found.value) return then(std::nullopt);
                        then(repo::served_bytes(*found.value));
                      }));
  }

  std::optional<std::string> objects_url() const {
    std::string origin;
    if (options().public_url) {
      origin = *options().public_url;
    } else {
      const auto host = field(exchange->head(), "Host");
      if (!host || !plain_host(*host)) return std::nullopt;
      origin = "https://" + std::string(*host);
    }
    const auto& params = exchange->parameters();
    return origin + "/" + params.at("owner") + "/" + repo_name_of(params.at("repo")) + ".git/info/lfs/objects";
  }

  void batch(const std::vector<uint8_t>& body) {
    auto read = lfs::read_batch(std::string_view(reinterpret_cast<const char*>(body.data()), body.size()), options().lfs_batch);
    if (const auto* problem = std::get_if<lfs::BatchProblem>(&read))
      return respond_lfs(exchange, static_cast<Status>(problem->status), lfs::encode_batch_error(problem->message));
    auto request = std::make_shared<const lfs::BatchRequest>(std::move(std::get<lfs::BatchRequest>(read)));
    const auto needed = request->operation == lfs::Operation::upload ? AccessLevel::write : AccessLevel::read;
    admit(needed, [self = shared_from_this(), request] {
      self->lfs_view([self, request](At at) { self->answer_objects(request, 0, at, std::make_shared<std::vector<lfs::ObjectAnswer>>()); });
    });
  }

  // Answers the batch's objects from the `i`th, one lookup at a time.
  void answer_objects(std::shared_ptr<const lfs::BatchRequest> request, size_t i, At at, std::shared_ptr<std::vector<lfs::ObjectAnswer>> answers) {
    const bool upload = request->operation == lfs::Operation::upload;
    while (i < request->objects.size() && request->objects[i].size > options().lfs_max_object_bytes) {
      answers->push_back({request->objects[i].oid, request->objects[i].size, lfs::Answer::too_large});
      ++i;
    }
    if (i == request->objects.size()) {
      const auto url = objects_url();
      if (!url) return respond_lfs(exchange, Status::bad_request, lfs::encode_batch_error("the request names no host the actions could be given at"));
      lfs::BatchContext context;
      context.objects_url = *url;
      if (const auto authorization = field(exchange->head(), "Authorization")) context.authorization = std::string(*authorization);
      return respond_lfs(exchange, Status::ok, lfs::encode_batch_response(context, *answers));
    }
    const auto& object = request->objects[i];
    lfs_find(*lfs_oid_of(object.oid), at, [self = shared_from_this(), request, i, at, answers, upload](std::optional<repo::LfsValue> held) {
      const auto& asked = request->objects[i];
      if (upload)
        answers->push_back({asked.oid, asked.size, held && held->length == asked.size ? lfs::Answer::held : lfs::Answer::upload});
      else
        answers->push_back({asked.oid, held ? held->length : asked.size, held ? lfs::Answer::download : lfs::Answer::missing});
      self->answer_objects(request, i + 1, at, answers);
    });
  }

  void verify_object(const std::vector<uint8_t>& body) {
    auto read = lfs::read_verify(std::string_view(reinterpret_cast<const char*>(body.data()), body.size()), options().lfs_batch);
    if (const auto* problem = std::get_if<lfs::BatchProblem>(&read))
      return respond_lfs(exchange, static_cast<Status>(problem->status), lfs::encode_batch_error(problem->message));
    const auto spec = std::get<lfs::ObjectSpec>(read);
    lfs_view([self = shared_from_this(), spec](At at) {
      self->lfs_find(*lfs_oid_of(spec.oid), at, [self, spec](std::optional<repo::LfsValue> held) {
        if (!held || held->length != spec.size) return respond_lfs(self->exchange, Status::not_found, lfs::encode_batch_error("object not found"));
        respond_lfs(self->exchange, Status::ok, "{}");
      });
    });
  }

  void upload_object(const repo::LfsOid& oid, uint64_t length) {
    auto upload =
        repo::LfsUpload::start(repositories, service->_packs, service->_blocking, target.id, oid, length, options().spool, service->_spool, service->_entropy);
    feed_object(std::make_shared<BodyReader>(exchange, false, length, options().body_piece, strand), std::move(upload));
  }

  void feed_object(std::shared_ptr<BodyReader> reader, std::shared_ptr<repo::LfsUpload> upload) {
    reader->next(guard([self = shared_from_this(), reader, upload](BodyPiece piece) {
      if (!piece.bytes) {
        if (piece.too_large)
          return respond_lfs(self->exchange, Status::unprocessable_entity, lfs::encode_batch_error("the object is longer than its Content-Length"));
        return respond_text(self->exchange, Status::bad_request, "the object could not be read: " + piece.why);
      }
      if (piece.bytes->empty()) return self->finish_object(upload);
      upload->feed(std::move(*piece.bytes), self->strand, self->guard([self, reader, upload](std::optional<std::string> refused) {
        if (refused) return respond_lfs(self->exchange, Status::unprocessable_entity, lfs::encode_batch_error(*refused));
        self->feed_object(reader, upload);
      }));
    }));
  }

  void finish_object(std::shared_ptr<repo::LfsUpload> upload) {
    upload->finish(options().lfs_store, strand, guard([self = shared_from_this(), upload](repo::LfsStored stored) {
                     using Result = repo::LfsStored::Result;
                     if (stored.result == Result::stored) return respond_lfs(self->exchange, Status::ok, "{}");
                     if (!stored.fault.empty()) {
                       self->faulted(stored.fault);
                       return respond_lfs(self->exchange, Status::internal_server_error, lfs::encode_batch_error("the object could not be stored"));
                     }
                     if (stored.result == Result::refused) {
                       self->log().info("an LFS upload to /" + self->path() + " was refused: " + stored.why);
                       return respond_lfs(self->exchange, Status::unprocessable_entity, lfs::encode_batch_error(stored.why));
                     }
                     self->unavailable(stored.why);
                   }));
  }

  void download_object(const repo::LfsOid& oid) {
    lfs_view([self = shared_from_this(), oid](At at) {
      self->lfs_find(oid, at, [self](std::optional<repo::LfsValue> held) {
        if (!held) return respond_lfs(self->exchange, Status::not_found, lfs::encode_batch_error("object not found"));
        if (held->length == 0) {
          dannan::http::Response response;
          response.headers.set(bhttp::field::content_type, "application/octet-stream");
          return self->exchange->respond(std::move(response));
        }
        auto where = std::make_shared<const repo::LfsValue>(std::move(*held));
        // The first read before the head, so an object that cannot be read is a 503.
        self->read_object(where, 0, [self, where](std::vector<uint8_t> bytes) {
          Headers headers;
          headers.set(bhttp::field::content_type, "application/octet-stream");
          self->exchange->begin(Status::ok, std::move(headers), where->length, self->guard([self, where, bytes = std::move(bytes)](bool ok) mutable {
            if (!ok) return;
            boost::asio::post(self->strand, self->guard([self, where, bytes = std::move(bytes)]() mutable { self->send_object(where, 0, std::move(bytes)); }));
          }));
        });
      });
    });
  }

  // The read from `offset`; a failure before the head is a 503, after it
  // drops the exchange, which closes the connection.
  void read_object(std::shared_ptr<const repo::LfsValue> where, uint64_t offset, std::function<void(std::vector<uint8_t>)> then) {
    const auto length = std::min(options().lfs_read_bytes, where->length - offset);
    const auto failed = [self = shared_from_this(), offset](const std::string& why) {
      if (offset == 0) return self->unavailable(why);
      self->log().warn("an LFS download from /" + self->path() + " stopped: " + why);
    };
    try {
      service->_packs->read(*where, offset, length, options().fetch, strand, guard([failed, then = std::move(then)](repo::RangeRead got) {
        if (!got.finished) return failed(got.why);
        then(std::move(got.bytes));
      }));
    } catch (const std::exception& error) {
      failed(error.what());
    }
  }

  void send_object(std::shared_ptr<const repo::LfsValue> where, uint64_t offset, std::vector<uint8_t> bytes) {
    const uint64_t next = offset + bytes.size();
    exchange->write(std::string(bytes.begin(), bytes.end()), guard([self = shared_from_this(), where, next](bool ok) {
                      if (!ok) return;
                      boost::asio::post(self->strand, self->guard([self, where, next] {
                        if (next >= where->length) return self->exchange->end();
                        self->read_object(where, next, [self, where, next](std::vector<uint8_t> piece) { self->send_object(where, next, std::move(piece)); });
                      }));
                    }));
  }
};

std::shared_ptr<GitService> GitService::make(std::shared_ptr<const directory::Directory> directory, std::shared_ptr<repo::PackStore> packs,
                                             boost::asio::any_io_executor executor, boost::asio::any_io_executor blocking, GitServiceOptions options,
                                             dannan::status::ScopedLogger log, std::atomic<uint64_t>& faults, std::atomic<uint64_t>& damage, repo::Spool& spool,
                                             const repo::Entropy& entropy, const dannan::contract::WallClock* wall,
                                             std::shared_ptr<repo::Maintenance> maintenance) {
  return std::make_shared<GitService>(std::move(directory), std::move(packs), std::move(executor), std::move(blocking), std::move(options), std::move(log),
                                      faults, damage, spool, entropy, wall, std::move(maintenance));
}

GitService::GitService(std::shared_ptr<const directory::Directory> directory, std::shared_ptr<repo::PackStore> packs, boost::asio::any_io_executor executor,
                       boost::asio::any_io_executor blocking, GitServiceOptions options, dannan::status::ScopedLogger log, std::atomic<uint64_t>& faults,
                       std::atomic<uint64_t>& damage, repo::Spool& spool, const repo::Entropy& entropy, const dannan::contract::WallClock* wall,
                       std::shared_ptr<repo::Maintenance> maintenance)
    : _held(options.held),
      _directory(std::move(directory)),
      _packs(std::move(packs)),
      _executor(std::move(executor)),
      _blocking(std::move(blocking)),
      _options(std::move(options)),
      _log(std::move(log)),
      _faults(faults),
      _damage(damage),
      _spool(spool),
      _entropy(entropy),
      _wall(wall),
      _maintenance(std::move(maintenance)) {}

void GitService::serve_repositories(std::shared_ptr<const repo::Repositories> repositories) {
  dannan::contract::Lock lock(_mutex);
  _repositories = std::move(repositories);
}

std::shared_ptr<const repo::Repositories> GitService::repositories() const {
  dannan::contract::Lock lock(_mutex);
  return _repositories;
}

dannan::http::Handler GitService::guard(dannan::http::Handler handler) {
  return guarded(std::move(handler), [self = shared_from_this()](const Exchange& exchange, const std::string& what) { self->faulted(exchange, what); });
}

void GitService::faulted(const Exchange& exchange, const std::string& what) {
  _faults.fetch_add(1, std::memory_order_relaxed);
  _log.error(std::string(bhttp::to_string(exchange.head().method())) + " " + exchange.path() + " ended on a fault: " + what);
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
  router.add(dannan::http::Verb::get, "/{owner}/{repo}/info/refs", guard([call_for](std::shared_ptr<Exchange> exchange) {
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
             }),
             advertisement);

  dannan::http::RouteOptions upload;
  upload.idle = _options.idle;
  upload.body_limit = _options.upload_request_bytes;
  router.add(dannan::http::Verb::post, "/{owner}/{repo}/git-upload-pack",
             guard([call_for, encoding, limit = _options.upload_request_bytes](std::shared_ptr<Exchange> exchange) {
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
             }),
             upload);

  dannan::http::RouteOptions push;
  push.idle = _options.idle;
  push.body_limit = _options.push_options.receive.pack.max_pack_bytes + _options.push_request_overhead;
  router.add(dannan::http::Verb::post, "/{owner}/{repo}/git-receive-pack",
             guard([call_for, encoding, limit = push.body_limit](std::shared_ptr<Exchange> exchange) {
               if (field(exchange->head(), "Content-Type") != request_type(receive_pack))
                 return respond_text(exchange, Status::unsupported_media_type, "the request is not " + request_type(receive_pack));
               const auto gzip = encoding(exchange);
               if (!gzip) return respond_text(exchange, Status::unsupported_media_type, "the request's content coding is not gzip");
               auto call = call_for(std::move(exchange), receive_pack);
               call->admit(AccessLevel::write, [call, gzip = *gzip, limit] {
                 call->push(std::make_shared<BodyReader>(call->exchange, gzip, limit, call->options().body_piece, call->strand));
               });
             }),
             push);

  // Git LFS (design 6.5). batch and verify before {oid}: the first route that matches serves.
  dannan::http::RouteOptions lfs_json;
  lfs_json.idle = _options.idle;
  lfs_json.body_limit = _options.lfs_batch.max_body;
  const auto lfs_request = [call_for, limit = _options.lfs_batch.max_body](std::shared_ptr<Exchange> exchange, auto then) {
    if (!lfs_body(exchange)) return respond_text(exchange, Status::unsupported_media_type, "the request is not " + std::string(lfs_media));
    auto call = call_for(std::move(exchange), lfs_kind);
    auto reader = std::make_shared<BodyReader>(call->exchange, false, limit, call->options().body_piece, call->strand);
    auto body = std::make_shared<std::vector<uint8_t>>();
    call->read_request(reader, body, [call, body, then = std::move(then)] { then(*call, *body); });
  };
  router.add(dannan::http::Verb::post, "/{owner}/{repo}/info/lfs/objects/batch", guard([lfs_request](std::shared_ptr<Exchange> exchange) {
               lfs_request(std::move(exchange), [](Call& call, const std::vector<uint8_t>& body) { call.batch(body); });
             }),
             lfs_json);
  router.add(dannan::http::Verb::post, "/{owner}/{repo}/info/lfs/objects/verify", guard([lfs_request](std::shared_ptr<Exchange> exchange) {
               lfs_request(std::move(exchange), [](Call& call, const std::vector<uint8_t>& body) {
                 call.admit(AccessLevel::write, [self = call.shared_from_this(), body] { self->verify_object(body); });
               });
             }),
             lfs_json);

  dannan::http::RouteOptions lfs_upload;
  lfs_upload.idle = _options.idle;
  lfs_upload.body_limit = _options.lfs_max_object_bytes;
  router.add(dannan::http::Verb::put, "/{owner}/{repo}/info/lfs/objects/{oid}",
             guard([call_for, most = _options.lfs_max_object_bytes](std::shared_ptr<Exchange> exchange) {
               const auto oid = lfs_oid_of(exchange->parameters().at("oid"));
               if (!oid) return respond_text(exchange, Status::not_found, "not an LFS object");
               const auto stated = field(exchange->head(), "Content-Length");
               if (!stated) return respond_text(exchange, Status::length_required, "an LFS upload states its Content-Length");
               const auto length = length_of(*stated);
               if (!length) return respond_text(exchange, Status::bad_request, "the Content-Length is not a length");
               if (*length > most)
                 return respond_lfs(exchange, Status::payload_too_large, lfs::encode_batch_error("the object is past " + std::to_string(most) + " bytes"));
               auto call = call_for(std::move(exchange), lfs_kind);
               call->admit(AccessLevel::write, [call, oid = *oid, length = *length] { call->upload_object(oid, length); });
             }),
             lfs_upload);

  dannan::http::RouteOptions lfs_download;
  lfs_download.idle = _options.idle;
  router.add(dannan::http::Verb::get, "/{owner}/{repo}/info/lfs/objects/{oid}", guard([call_for](std::shared_ptr<Exchange> exchange) {
               const auto oid = lfs_oid_of(exchange->parameters().at("oid"));
               if (!oid) return respond_text(exchange, Status::not_found, "not an LFS object");
               auto call = call_for(std::move(exchange), lfs_kind);
               call->admit(AccessLevel::read, [call, oid = *oid] { call->download_object(oid); });
             }),
             lfs_download);
}

}  // namespace ilmarinen::http
