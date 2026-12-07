//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/ssh/session.h"

#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <exception>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/response.h"
#include "ilmarinen/repo/answers.h"
#include "ilmarinen/repo/outbox.h"
#include "ilmarinen/repo/serve.h"

namespace ilmarinen::ssh {

struct Sessions::Shared {
  std::shared_ptr<repo::PackStore> packs;
  boost::asio::any_io_executor executor;
  boost::asio::any_io_executor blocking;
  SessionOptions options;
  dannan::status::ScopedLogger log;
  const dannan::contract::TimeSource& time;
  std::shared_ptr<repo::Maintenance> maintenance;
};

namespace {

constexpr uint8_t served = 0;
// What git's own programs exit with when they die.
constexpr uint8_t died = 128;

const char* const unavailable = "this node cannot serve the repository now; try again";

std::span<const uint8_t> span_of(const std::string& text) { return {reinterpret_cast<const uint8_t*>(text.data()), text.size()}; }

// An answer's bytes written to stdout. A stream has no head, so begin()
// writes nothing. Once the answer has ended, been cut or met a write the
// client did not take, the session is told, once, after any write under
// way has completed, so that exit() follows the last write (pipe.h). Every
// call runs on the session's strand.
class StreamWriter final : public repo::AnswerWriter, public std::enable_shared_from_this<StreamWriter> {
 public:
  enum class Outcome : uint8_t { ended, cut, broken };

  StreamWriter(std::shared_ptr<Pipe> pipe, boost::asio::any_io_executor strand, std::function<void(Outcome)> told)
      : _pipe(std::move(pipe)), _strand(std::move(strand)), _told(std::move(told)) {}

  void begin(std::function<void(bool)> done) override {
    boost::asio::post(_strand, [done = std::move(done)] { done(true); });
  }
  void write(std::string bytes, std::function<void(bool)> done) override {
    boost::asio::post(_strand, [self = shared_from_this(), bytes = std::move(bytes), done = std::move(done)]() mutable {
      self->_writing = true;
      self->_pipe->write(std::move(bytes), self->_strand, [self, done = std::move(done)](bool ok) {
        self->_writing = false;
        if (!ok) self->_outcome = Outcome::broken;
        done(ok);
        self->settle();
      });
    });
  }
  void end() override { finish(Outcome::ended); }
  void abort() override { finish(Outcome::cut); }

 private:
  void finish(Outcome outcome) {
    boost::asio::post(_strand, [self = shared_from_this(), outcome] {
      if (!self->_outcome) self->_outcome = outcome;
      self->settle();
    });
  }
  void settle() {
    if (_writing || !_outcome || !_told) return;
    auto told = std::move(_told);
    _told = nullptr;
    told(*_outcome);
  }

  std::shared_ptr<Pipe> _pipe;
  boost::asio::any_io_executor _strand;
  std::function<void(Outcome)> _told;
  std::optional<Outcome> _outcome;
  bool _writing = false;
};

// One session, kept alive by each step under way. Every member is touched
// on the strand only.
class Session : public std::enable_shared_from_this<Session> {
 public:
  Session(std::shared_ptr<const Sessions::Shared> shared, std::shared_ptr<const repo::Repositories> repositories, Admitted admitted, std::shared_ptr<Pipe> pipe,
          std::function<void(Ended)> done)
      : _shared(std::move(shared)),
        _strand(boost::asio::make_strand(_shared->executor)),
        _repositories(std::move(repositories)),
        _admitted(std::move(admitted)),
        _pipe(std::move(pipe)),
        _done(std::move(done)) {}

  const boost::asio::any_io_executor& strand() const { return _strand; }

  void run() {
    _until = _shared->time.now() + options().fetch;
    if (!_repositories) return fail(unavailable, "the shard spaces are not open yet");
    if (_admitted.service == Service::receive_pack) return receive();
    if (_admitted.version == 2) return v2();
    load([self = shared_from_this()] { self->v0_advertise(); });
  }

 private:
  const SessionOptions& options() const { return _shared->options; }
  const dannan::status::ScopedLogger& log() const { return _shared->log; }
  std::string name() const { return std::string(_admitted.service == Service::receive_pack ? "receive-pack" : "upload-pack") + " of " + _admitted.target.name; }

  // --- the stream ------------------------------------------------------------------------------

  // Tells the pipe the exit status, then the session's owner. Once. An
  // answer under way is cut first, and the session ends once its last write
  // has completed (exit() follows every write, pipe.h).
  void end(uint8_t status, std::string why) {
    if (_answer) {
      if (_unfinished.empty()) _unfinished = why.empty() ? "the session ended under an answer" : why;
      auto cut = _answer;
      return cut->abort();
    }
    if (_ending) return;
    _ending = true;
    if (status != served) log().info(name() + " ended " + std::to_string(status) + ": " + why);
    _pipe->exit(status, _strand, [self = shared_from_this(), status, why = std::move(why)](bool) mutable {
      auto done = std::move(self->_done);
      done(Ended{status, std::move(why)});
    });
  }

  // `bytes` to stdout, then `then`.
  void say(std::string bytes, std::function<void()> then) {
    _pipe->write(std::move(bytes), _strand, [self = shared_from_this(), then = std::move(then)](bool ok) {
      if (!ok) return self->end(died, "stdout was not taken");
      then();
    });
  }

  // Ends a session no answer is under way in: upload-pack's client reads an
  // ERR packet, receive-pack's "fatal:" on stderr. `told` is what the client
  // reads, `why` what the log does.
  void fail(const std::string& told, std::string why = {}) {
    if (why.empty()) why = told;
    if (_admitted.service == Service::upload_pack) return say(repo::error_packet(told), [self = shared_from_this(), why] { self->end(died, why); });
    _pipe->error("fatal: " + told + "\n", _strand, [self = shared_from_this(), why = std::move(why)](bool) mutable { self->end(died, std::move(why)); });
  }

  // stdin's next packet, posted; none at its end between packets.
  void packet(std::function<void(std::optional<protocol::Packet>)> then) {
    if (auto ready = _reader.next())
      return boost::asio::post(_strand, [then = std::move(then), ready = std::move(*ready)]() mutable { then(std::move(ready)); });
    _pipe->read(options().read_bytes, _strand, [self = shared_from_this(), then = std::move(then)](PipeRead got) mutable {
      if (!got.finished) return self->end(died, "stdin: " + got.why);
      if (got.bytes.empty()) {
        if (self->_reader.pending() > 0) return self->fail("the stream ended inside a packet");
        return then(std::nullopt);
      }
      try {
        self->_reader.feed(span_of(got.bytes));
      } catch (const std::exception& error) {
        return self->fail(error.what());
      }
      self->packet(std::move(then));
    });
  }

  // --- answers ---------------------------------------------------------------------------------

  // An answer streamed to stdout; `ended` once it has ended whole and been
  // written. One that could not finish ends the session.
  std::shared_ptr<repo::Outbox> answer(std::function<void()> ended) {
    auto writer = std::make_shared<StreamWriter>(_pipe, _strand, [self = shared_from_this(), ended = std::move(ended)](StreamWriter::Outcome outcome) {
      self->_answer.reset();
      if (outcome == StreamWriter::Outcome::ended && self->_unfinished.empty()) return ended();
      if (outcome == StreamWriter::Outcome::broken) return self->end(died, "stdout was not taken");
      self->end(died, self->_unfinished);
    });
    _answer = std::make_shared<repo::Outbox>(std::move(writer), options().outbox_bytes);
    return _answer;
  }

  static repo::ResponseSink sink(const std::shared_ptr<repo::Outbox>& outbox) {
    return [outbox](std::string_view bytes) { outbox->append(bytes); };
  }

  // Ends an answer that could not finish, as repo::unfinished says.
  void end_unfinished(const std::shared_ptr<repo::Outbox>& outbox, bool pack_started, bool side_band, const std::string& why) {
    _unfinished = why.empty() ? "the answer did not finish" : why;
    auto ending = repo::unfinished(pack_started, side_band, _unfinished);
    if (ending.cut) return outbox->abort();
    outbox->append(ending.bytes);
    outbox->end();
  }

  // What is left of the session's bound, or none once it has passed.
  std::optional<std::chrono::milliseconds> remaining() const {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(_until - _shared->time.now());
    if (left.count() <= 0) return std::nullopt;
    return left;
  }

  // Runs `command` over the snapshot's packs into `outbox`: `then` once it
  // has finished, `failed` with why otherwise.
  void serve(repo::Commanded command, const std::shared_ptr<repo::Outbox>& outbox, std::function<void()> then, std::function<void(const std::string&)> failed) {
    const auto left = remaining();
    if (!left) return failed("the session ran past its bound");
    repo::serve(repo::Outbox::gated(repo::stored_ranges(_shared->packs, _snapshot), outbox), std::move(command), *left, _strand,
                [self = shared_from_this(), then = std::move(then), failed = std::move(failed)](repo::Served got) {
                  if (got.finished) return then();
                  self->log().warn(self->name() + " did not finish: " + got.why);
                  failed(got.why);
                });
  }

  // The repository's snapshot, loaded once for the whole session.
  void load(std::function<void()> then) {
    if (_snapshot) return then();
    repo::load_snapshot(
        _repositories, _shared->packs, _admitted.target.id, true, options().lookup, _strand,
        [self = shared_from_this(), then = std::move(then)](repo::SnapshotLoaded loaded) {
          if (!loaded.finished) return self->fail(unavailable, loaded.why);
          if (!loaded.snapshot) return self->fail("repository not found");
          self->_snapshot = std::move(loaded.snapshot);
          then();
        },
        options().snapshot);
  }

  // A fetch that finds the indexes behind the packs asks for their build:
  // speculative work, never waited for (law 2).
  void index_if_behind() {
    if (_snapshot->indexes_behind() && _shared->maintenance) _shared->maintenance->after_fetch(_repositories, _admitted.target.id);
  }

  // --- upload-pack over v2 ---------------------------------------------------------------------

  void v2() {
    protocol::V2Capabilities capabilities{_admitted.target.format, options().agent};
    say(protocol::encode_v2_advertisement(capabilities), [self = shared_from_this()] { self->v2_request(); });
  }

  void v2_request() { v2_read(std::make_shared<protocol::RequestReader>(options().v2_request), true); }

  void v2_read(std::shared_ptr<protocol::RequestReader> reader, bool first) {
    packet([self = shared_from_this(), reader, first](std::optional<protocol::Packet> packet) {
      if (!packet) {
        if (first) return self->end(served, {});
        return self->fail("the request ended before its flush");
      }
      try {
        auto got = reader->add(*packet);
        if (!got) return self->v2_read(reader, false);
        if (std::holds_alternative<protocol::EndOfSession>(*got)) return self->end(served, {});
        self->v2_command(std::get<protocol::CommandRequest>(std::move(*got)));
      } catch (const std::exception& error) {
        self->fail(error.what());
      }
    });
  }

  void v2_command(const protocol::CommandRequest& request) {
    const auto& format = _admitted.target.format;
    if (const auto asked = request.capability("object-format"); asked && *asked != git::format_name(format))
      throw protocol::ProtocolError("the repository's object format is " + std::string(git::format_name(format)));
    if (request.command == "ls-refs") {
      auto arguments = protocol::parse_ls_refs(request.arguments, options().ls_refs_limits);
      return load([self = shared_from_this(), arguments = std::move(arguments)] { self->ls_refs(arguments); });
    }
    if (request.command == "fetch") {
      auto arguments = protocol::parse_fetch(format, request.arguments, options().fetch_limits);
      return load([self = shared_from_this(), arguments = std::move(arguments)] { self->fetch_v2(arguments); });
    }
    throw protocol::ProtocolError("unknown command '" + request.command + "'");
  }

  void ls_refs(const protocol::LsRefsArguments& arguments) {
    auto outbox = answer([self = shared_from_this()] { self->v2_request(); });
    std::shared_ptr<repo::LsRefsCommand> command;
    try {
      command = repo::ls_refs_command(_snapshot, arguments, sink(outbox), options().fetch_command.reader);
    } catch (const std::exception& error) {
      return end_unfinished(outbox, false, false, error.what());
    }
    serve(
        repo::commanded(command), outbox, [outbox] { outbox->end(); },
        [self = shared_from_this(), outbox](const std::string& why) { self->end_unfinished(outbox, false, false, why); });
  }

  void fetch_v2(const protocol::FetchArguments& arguments) {
    index_if_behind();
    auto outbox = answer([self = shared_from_this()] { self->v2_request(); });
    std::shared_ptr<repo::FetchCommand> command;
    try {
      command = repo::fetch_command(_snapshot, arguments, sink(outbox), options().fetch_command);
    } catch (const std::exception& error) {
      return end_unfinished(outbox, false, true, error.what());
    }
    serve(
        repo::commanded(command), outbox, [outbox] { outbox->end(); },
        [self = shared_from_this(), outbox, command](const std::string& why) { self->end_unfinished(outbox, command->pack_started(), true, why); });
  }

  // --- upload-pack over v0 and v1 --------------------------------------------------------------

  protocol::V0Capabilities v0_capabilities() const { return {_admitted.target.format, options().agent, false}; }

  void v0_advertise() {
    auto outbox = answer([self = shared_from_this()] { self->v0_request(); });
    std::shared_ptr<repo::LsRefsCommand> command;
    try {
      command = repo::advertisement_command(_snapshot, v0_capabilities(), _admitted.version == 1, sink(outbox), options().fetch_command.reader);
    } catch (const std::exception& error) {
      return end_unfinished(outbox, false, false, error.what());
    }
    serve(
        repo::commanded(command), outbox, [outbox] { outbox->end(); },
        [self = shared_from_this(), outbox](const std::string& why) { self->end_unfinished(outbox, false, false, why); });
  }

  void v0_request() { v0_read(std::make_shared<protocol::UploadRequestReader>(v0_capabilities(), options().fetch_limits), true); }

  void v0_read(std::shared_ptr<protocol::UploadRequestReader> reader, bool first) {
    packet([self = shared_from_this(), reader, first](std::optional<protocol::Packet> packet) {
      if (!packet) {
        if (first) return self->end(served, {});
        return self->fail("the request ended before its flush");
      }
      std::optional<protocol::UploadRequest> request;
      try {
        request = reader->add(*packet);
      } catch (const std::exception& error) {
        return self->fail(error.what());
      }
      if (!request) return self->v0_read(reader, false);
      // A client wanting nothing (git ls-remote) ends at its flush.
      if (request->arguments.wants.empty()) return self->end(served, {});
      self->v0_fetch(*request);
    });
  }

  void v0_fetch(const protocol::UploadRequest& request) {
    index_if_behind();
    auto outbox = answer([self = shared_from_this()] { self->end(served, {}); });
    const bool side_band = request.side_band_64k;
    std::shared_ptr<repo::V0FetchCommand> command;
    try {
      command = repo::v0_fetch_command(_snapshot, request, sink(outbox), options().fetch_command);
    } catch (const std::exception& error) {
      return end_unfinished(outbox, false, side_band, error.what());
    }
    v0_serve(command, outbox, std::make_shared<protocol::HavesReader>(_admitted.target.format, options().fetch_limits), side_band);
  }

  // Serves the command until it has finished, or awaits a round of haves.
  void v0_serve(std::shared_ptr<repo::V0FetchCommand> command, std::shared_ptr<repo::Outbox> outbox, std::shared_ptr<protocol::HavesReader> haves,
                bool side_band) {
    auto served_until = repo::commanded(command);
    served_until.finished = [command] { return command->finished() || command->awaiting_haves(); };
    serve(
        std::move(served_until), outbox,
        [self = shared_from_this(), command, outbox, haves, side_band] {
          if (command->finished()) return outbox->end();
          self->v0_round(command, outbox, haves, side_band);
        },
        [self = shared_from_this(), command, outbox, side_band](const std::string& why) {
          self->end_unfinished(outbox, command->pack_started(), side_band, why);
        });
  }

  void v0_round(std::shared_ptr<repo::V0FetchCommand> command, std::shared_ptr<repo::Outbox> outbox, std::shared_ptr<protocol::HavesReader> haves,
                bool side_band) {
    packet([self = shared_from_this(), command, outbox, haves, side_band](std::optional<protocol::Packet> packet) {
      if (!packet) return self->end_unfinished(outbox, command->pack_started(), side_band, "the client ended its haves");
      try {
        auto round = haves->add(*packet);
        if (!round) return self->v0_round(command, outbox, haves, side_band);
        command->round(std::move(*round));
      } catch (const std::exception& error) {
        return self->end_unfinished(outbox, command->pack_started(), side_band, error.what());
      }
      self->v0_serve(command, outbox, haves, side_band);
    });
  }

  // --- receive-pack ----------------------------------------------------------------------------

  void receive() {
    auto push_options = options().push_options;
    push_options.capabilities.agent = options().agent;
    auto capabilities = push_options.capabilities;
    repo::Push::start(_repositories, _shared->packs, _shared->blocking, _admitted.target.id, options().spool, _admitted.may_force, std::move(push_options),
                      options().lookup, _strand, [self = shared_from_this(), capabilities](repo::PushStarted started) {
                        if (!started.finished) return self->fail(unavailable, started.why);
                        if (!started.push) return self->fail("repository not found");
                        auto push = std::move(started.push);
                        self->say(repo::receive_pack_advertisement(*push->snapshot(), capabilities, self->_admitted.version == 1),
                                  [self, push] { self->receive_body(push, false); });
                      });
  }

  // Feeds stdin to the push until its body is whole or stdin ends.
  void receive_body(std::shared_ptr<repo::Push> push, bool fed) {
    _pipe->read(options().read_bytes, _strand, [self = shared_from_this(), push, fed](PipeRead got) {
      if (!got.finished) return self->end(died, "stdin: " + got.why);
      if (got.bytes.empty()) {
        if (!fed) return self->end(served, {});
        return self->receive_finish(push);
      }
      push->feed(std::vector<uint8_t>(got.bytes.begin(), got.bytes.end()), self->_strand, [self, push](std::optional<std::string> refused) {
        if (refused) return self->fail(*refused);
        if (push->whole()) return self->receive_finish(push);
        self->receive_body(push, true);
      });
    });
  }

  void receive_finish(std::shared_ptr<repo::Push> push) {
    push->finish(options().push, _strand, [self = shared_from_this(), push](repo::Pushed pushed) {
      if (!pushed.finished) return self->fail("the push could not be answered", pushed.why);
      if (!pushed.pack_refused.empty()) self->log().info(self->name() + " had its pack refused: " + pushed.pack_refused);
      if (pushed.committed && !pushed.committed->done()) self->log().info(self->name() + " was not committed: " + pushed.committed->why);
      // Speculative work, never waited for (law 2).
      if (pushed.committed && pushed.committed->done() && self->_shared->maintenance)
        self->_shared->maintenance->after_push(self->_repositories, self->_admitted.target.id);
      if (pushed.report.empty()) return self->end(served, {});
      self->say(std::move(pushed.report), [self] { self->end(served, {}); });
    });
  }

  std::shared_ptr<const Sessions::Shared> _shared;
  boost::asio::any_io_executor _strand;
  std::shared_ptr<const repo::Repositories> _repositories;
  Admitted _admitted;
  std::shared_ptr<Pipe> _pipe;
  std::function<void(Ended)> _done;
  dannan::contract::TimePoint _until{};
  protocol::PktLineReader _reader;
  std::shared_ptr<const repo::Snapshot> _snapshot;
  // The answer under way, until its writer has told how it ended.
  std::shared_ptr<repo::Outbox> _answer;
  // Why the answer under way could not finish, once it could not.
  std::string _unfinished;
  bool _ending = false;
};

}  // namespace

Sessions::Sessions(std::shared_ptr<repo::PackStore> packs, boost::asio::any_io_executor executor, boost::asio::any_io_executor blocking, SessionOptions options,
                   dannan::status::ScopedLogger log, const dannan::contract::TimeSource& time, std::shared_ptr<repo::Maintenance> maintenance)
    : _shared(std::make_shared<const Shared>(
          Shared{std::move(packs), std::move(executor), std::move(blocking), std::move(options), std::move(log), time, std::move(maintenance)})) {
  if (_shared->options.read_bytes == 0) throw std::invalid_argument("ssh sessions: read_bytes of 0");
}

void Sessions::start(std::shared_ptr<const repo::Repositories> repositories, Admitted admitted, std::shared_ptr<Pipe> pipe,
                     std::function<void(Ended)> done) const {
  auto session = std::make_shared<Session>(_shared, std::move(repositories), std::move(admitted), std::move(pipe), std::move(done));
  boost::asio::post(session->strand(), [session] { session->run(); });
}

}  // namespace ilmarinen::ssh
