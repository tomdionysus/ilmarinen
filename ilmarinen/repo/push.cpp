//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/push.h"

#include <algorithm>
#include <array>
#include <boost/asio/post.hpp>
#include <stdexcept>
#include <utility>

#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/response.h"
#include "ilmarinen/repo/serve.h"
#include "ilmarinen/repo/step_budget.h"

namespace ilmarinen::repo {
namespace {

constexpr const char* unstored = "cluster could not store the pack";

std::string spool_name(const Entropy& entropy) {
  std::array<uint8_t, 8> drawn{};
  entropy(drawn);
  uint64_t n = 0;
  for (const auto byte : drawn) n = (n << 8) | byte;
  static const char* digits = "0123456789abcdef";
  std::string out = "push-";
  for (int shift = 60; shift >= 0; shift -= 4) out += digits[(n >> shift) & 0xf];
  return out;
}

// The length of the packet that `bytes` begins with, its four digits
// included; none until four bytes are there. Throws MalformedPacket as the
// reader does.
std::optional<size_t> packet_length(const std::vector<uint8_t>& bytes) {
  if (bytes.size() < 4) return std::nullopt;
  size_t length = 0;
  for (size_t i = 0; i < 4; ++i) {
    const auto c = bytes[i];
    length <<= 4;
    if (c >= '0' && c <= '9')
      length |= static_cast<size_t>(c - '0');
    else if (c >= 'a' && c <= 'f')
      length |= static_cast<size_t>(c - 'a' + 10);
    else
      throw protocol::MalformedPacket("pkt-line: a length that is not four hex digits");
  }
  if (length < 4) return 4;  // flush, delim and response-end are their digits alone; the reader refuses 0003
  if (length > protocol::max_packet) throw protocol::MalformedPacket("pkt-line: a packet past its largest");
  return length;
}

}  // namespace

struct Push::State : std::enable_shared_from_this<Push::State> {
  std::shared_ptr<const Repositories> repositories;
  std::shared_ptr<PackStore> packs;
  Spool& files;
  boost::asio::any_io_executor blocking;
  std::shared_ptr<const Snapshot> snapshot;
  bool may_force = false;
  PushOptions options;
  git::ObjectFormat format = git::ObjectFormat::sha1;

  // The body.
  protocol::PushReader reader;
  std::vector<uint8_t> head;  // bytes towards the next packet of the commands
  std::optional<protocol::PushRequest> request;
  std::optional<std::string> refused;
  ReceivedPack received;
  std::optional<std::string> unpack_error;
  std::string unstored_why;  // what the store said, when it refused the pack
  std::string refused_in;    // the stage the pack was refused in, and its time
  std::filesystem::path spool_path;
  std::unique_ptr<SpoolFile> spool_out;
  uint64_t spooled = 0;

  // The end.
  // Each step's budget, set as the finish starts (no total: git has none on
  // a push). A step that reads from the store is given it whole from the
  // moment it asks; a step of local work without reads has none, bounded by
  // its counts alone.
  std::chrono::milliseconds each_step{};
  boost::asio::any_io_executor executor;
  std::function<void(Pushed)> done;
  std::shared_ptr<SpoolInput> spool_in;
  std::filesystem::path stored_path;
  // Shared with the pack store while it reads the pieces.
  std::shared_ptr<SpoolInput> stored_in;
  std::optional<AddPack> add_pack;
  std::shared_ptr<const git::PackIndex> new_index;
  std::unique_ptr<Locator> locator;
  std::unique_ptr<PackLayouts> layouts;
  Presence present_before;
  Presence present_after;
  std::shared_ptr<PushCommand> command;
  bool finishing = false;
  bool ended = false;
  // The stage under way since the finish began, and when it began on the
  // pack store's time source: the push's answer says which stage it ended in
  // and how long that had run (every answer carries evidence).
  std::string stage = "the finish's start";
  std::optional<dannan::contract::TimePoint> stage_began;

  State(std::shared_ptr<const Repositories> repositories_, std::shared_ptr<PackStore> packs_, boost::asio::any_io_executor blocking_,
        std::shared_ptr<const Snapshot> snapshot_, std::filesystem::path spool, Spool& files_, const Entropy& entropy, bool may_force_, PushOptions options_)
      : repositories(std::move(repositories_)),
        packs(std::move(packs_)),
        files(files_),
        blocking(std::move(blocking_)),
        snapshot(std::move(snapshot_)),
        may_force(may_force_),
        options(std::move(options_)),
        format(snapshot->meta.format),
        reader(advertised(options, format), options.request),
        received(format, options.receive) {
    const auto name = spool_name(entropy);
    spool_path = spool / (name + ".pack");
    stored_path = spool / (name + ".stored");
    present_before = [snapshot = snapshot](const git::ObjectId& id) -> std::optional<git::ObjectType> {
      if (const auto found = snapshot->locator().find(id)) return found->type;
      return std::nullopt;
    };
  }
  ~State() {
    spool_out.reset();
    files.remove(spool_path);
    files.remove(stored_path);
  }

  static protocol::ReceivePackCapabilities advertised(const PushOptions& options, git::ObjectFormat format) {
    auto out = options.capabilities;
    out.format = format;
    return out;
  }

  // `name` begins now.
  void begin(std::string name) {
    stage = std::move(name);
    stage_began = packs->time().now();
  }
  // `next`, a step that reads from the store, begins now: its budget, which
  // starts at its ask.
  std::chrono::milliseconds budget_for(std::string next) {
    begin(std::move(next));
    return each_step;
  }

  // The stage under way and how long it has run.
  std::string stage_now() const {
    if (!stage_began) return stage;
    return stage + " (" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(packs->time().now() - *stage_began).count()) + " ms)";
  }
  // The pack is refused, `why` the store's words when it refused it: the
  // push goes on to its commands, so the stage it was refused in is kept.
  void refuse(std::string error, std::string why = {}) {
    unpack_error = std::move(error);
    unstored_why = std::move(why);
    refused_in = stage_now();
  }

  void end(Pushed out) {
    if (ended) return;  // answered once, even when a fault follows the answer
    ended = true;
    out.stage = stage_now();
    spool_out.reset();
    spool_in.reset();
    stored_in.reset();
    files.remove(spool_path);
    files.remove(stored_path);
    boost::asio::post(executor, [finish = std::move(done), out = std::move(out)]() mutable { finish(std::move(out)); });
  }
  void fail(std::string why) {
    Pushed out;
    out.why = std::move(why);
    out.report = failure_report(out.why);
    end(std::move(out));
  }
  // What a step threw: a defect, never the client's bytes, which every
  // reader refuses by its answer. It ends this push alone (law 1), told
  // apart from a refusal so the node reports it.
  void fault(std::string what) {
    Pushed out;
    out.why = what;
    out.fault = std::move(what);
    end(std::move(out));
  }
  // The repository's stored objects found damaged: this push ends alone
  // (law 1), told apart from a fault, since no code of ours is at fault.
  void damaged(std::string what) {
    Pushed out;
    out.why = "the repository's objects could not be read: " + what;
    out.damage = std::move(what);
    end(std::move(out));
  }

  // `step` as a completion that no exception leaves: one the step throws
  // becomes the push's fault, so none reaches the event loop.
  template <class Step>
  auto guarded(Step step) {
    return [self = shared_from_this(), step = std::move(step)](auto&&... args) mutable {
      try {
        step(std::forward<decltype(args)>(args)...);
      } catch (const StoredPackError& error) {
        self->damaged(error.what());
      } catch (const DamagedObject& error) {
        self->damaged(error.what());
      } catch (const std::exception& error) {
        self->fault(error.what());
      }
    };
  }

  // What tells git's client that nothing of the push was done.
  std::string failure_report(const std::string& why) const {
    if (!request) return {};
    const bool v2 = request->uses("report-status-v2");
    if (!v2 && !request->uses("report-status")) return {};
    std::vector<protocol::RefResult> results;
    for (const auto& asked : request->commands) {
      protocol::RefResult result;
      result.ref = asked.ref;
      result.error = why;
      results.push_back(std::move(result));
    }
    const auto inner = protocol::encode_report_status(why, results, v2);
    if (!request->uses("side-band-64k")) return inner;
    return protocol::encode_sideband(protocol::Band::data, std::span(reinterpret_cast<const uint8_t*>(inner.data()), inner.size())) + protocol::encode_flush();
  }

  // Runs `work` on the blocking executor, then `next` on the caller's; what
  // `work` throws fails the push, an UnpackError the pack alone.
  template <class Work, class Next>
  void off_thread(Work work, Next next) {
    boost::asio::post(blocking, [self = shared_from_this(), work = std::move(work), next = std::move(next)]() mutable {
      std::optional<std::string> failed;
      try {
        work();
      } catch (const UnpackError& error) {
        if (!self->unpack_error) self->refuse(error.what());
      } catch (const std::exception& error) {
        failed = error.what();
      }
      boost::asio::post(self->executor, self->guarded([self, failed = std::move(failed), next = std::move(next)]() mutable {
        if (failed) return self->fail(*failed);
        next();
      }));
    });
  }

  SpoolReader spool_reader() {
    return [this](uint64_t offset, size_t length) { return spool_in->read(offset, length); };
  }

  // The new pack's ranges from its local file, which each read holds until it
  // is done, the rest from the store. The local reads ignore the deadline,
  // as every disk step of a push does: a disk that never answers holds the
  // push.
  RangeSource sources() {
    auto stored = stored_ranges(packs, snapshot);
    if (!add_pack) return stored;
    const auto name = name_of(add_pack->pack);
    return [self = shared_from_this(), file = stored_in, stored, name](const Range& range, std::chrono::milliseconds deadline, boost::asio::any_io_executor on,
                                                                       std::function<void(RangeRead)> finish) {
      if (range.pack != name) return stored(range, deadline, std::move(on), std::move(finish));
      if (range.offset > self->new_index->pack_bytes().length || range.length > self->new_index->pack_bytes().length - range.offset)
        throw std::invalid_argument("a range past the new pack");
      boost::asio::post(self->blocking, [file, range, on = std::move(on), finish = std::move(finish)]() mutable {
        RangeRead out;
        try {
          out.bytes = file->read(range.offset, static_cast<size_t>(range.length));
          out.finished = true;
        } catch (const std::exception& error) {
          out.why = error.what();
        }
        boost::asio::post(on, [finish = std::move(finish), out = std::move(out)]() mutable { finish(std::move(out)); });
      });
    };
  }

  std::shared_ptr<ObjectReader> reader_over_snapshot() {
    if (!layouts) layouts = std::make_unique<PackLayouts>(format, snapshot->packs);
    return std::make_shared<ObjectReader>(format, snapshot->locator(), *layouts, options.reader);
  }

  // ---- The body -------------------------------------------------------------

  void take(std::vector<uint8_t> bytes, std::function<void(std::optional<std::string>)> taken) {
    std::vector<uint8_t> rest;
    try {
      if (refused) throw protocol::ProtocolError(*refused);
      size_t at = 0;
      while (!request && at < bytes.size()) {
        // A packet at a time, so the pack's bytes after the commands' last
        // flush are never read as packets.
        while (at < bytes.size() && (head.size() < 4 || head.size() < *packet_length(head))) head.push_back(bytes[at++]);
        const auto length = packet_length(head);
        if (!length || head.size() < *length) break;
        protocol::PktLineReader one;
        one.feed(head);
        head.clear();
        const auto packet = one.next();
        if (!packet) throw protocol::MalformedPacket("pkt-line: a packet not whole");
        request = reader.add(*packet);
      }
      rest.assign(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.end());
      if (!rest.empty() && (!request || !request->expects_pack())) throw protocol::ProtocolError("receive-pack: bytes after a request that sends no pack");
    } catch (const std::exception& error) {
      refused = error.what();
      boost::asio::post(executor, [taken = std::move(taken), why = *refused] { taken(why); });
      return;
    }
    if (rest.empty()) {
      boost::asio::post(executor, [taken = std::move(taken)] { taken(std::nullopt); });
      return;
    }
    boost::asio::post(blocking, [self = shared_from_this(), rest = std::move(rest), taken = std::move(taken)]() mutable {
      std::optional<std::string> failed;
      try {
        if (!self->spool_out) self->spool_out = self->files.create(self->spool_path);
        self->spool_out->write(rest);
        self->spooled += rest.size();
        if (!self->unpack_error) {
          try {
            self->received.feed(rest);
          } catch (const UnpackError& error) {
            self->refuse(error.what());
          }
        }
      } catch (const std::exception& error) {
        failed = error.what();
        self->refused = failed;
      }
      boost::asio::post(self->executor, [taken = std::move(taken), failed = std::move(failed)] { taken(failed); });
    });
  }

  // ---- The end --------------------------------------------------------------

  void start_end() {
    if (refused) return fail(*refused);
    if (!request) return fail("the request ended before its commands' flush");
    if (request->commands.empty()) {
      Pushed out;
      out.finished = true;
      return end(std::move(out));
    }
    if (!request->expects_pack()) return run_command();
    begin("finishing the pack's scan");
    off_thread(
        [this] {
          if (spool_out) spool_out->close();
          spool_out.reset();
          if (spooled == 0) throw UnpackError("no pack was sent");
          spool_in = files.open(spool_path);
          received.finish();
        },
        [this] { read_bases(); });
  }

  void read_bases() {
    if (unpack_error) return run_command();
    auto wanted = received.outside_candidates();
    if (wanted.empty() || snapshot->packs.empty()) return check();
    const auto budget = budget_for("reading the delta bases the repository holds");
    std::vector<std::pair<git::ObjectId, bool>> asks;
    for (const auto& id : wanted) asks.emplace_back(id, true);
    read_objects(stored_ranges(packs, snapshot), reader_over_snapshot(), std::move(asks), packs->time(), budget, executor,
                 guarded([self = shared_from_this()](ObjectsRead read) {
                   if (read.damage) return self->damaged(read.why);
                   if (!read.finished) return self->fail("the repository's objects could not be read: " + read.why);
                   try {
                     for (auto& [id, looked] : read.objects)
                       if (looked) self->received.base(id, git::OutsideObject{looked->type, std::move(looked->content)});
                   } catch (const UnpackError& error) {
                     self->refuse(error.what());
                     return self->run_command();
                   }
                   self->check();
                 }));
  }

  void check() {
    begin("checking the pack");
    off_thread([this] { received.check(spool_reader(), present_before); }, [this] { read_gitmodules(); });
  }

  void read_gitmodules() {
    if (unpack_error) return run_command();
    const auto& wanted = received.outside_gitmodules();
    if (wanted.empty()) return write();
    const auto budget = budget_for("reading the .gitmodules blobs the repository holds");
    std::vector<std::pair<git::ObjectId, bool>> asks;
    for (const auto& id : wanted) asks.emplace_back(id, true);
    read_objects(stored_ranges(packs, snapshot), reader_over_snapshot(), std::move(asks), packs->time(), budget, executor,
                 guarded([self = shared_from_this()](ObjectsRead read) {
                   if (read.damage) return self->damaged(read.why);
                   if (!read.finished) return self->fail("the repository's objects could not be read: " + read.why);
                   try {
                     for (const auto& [id, looked] : read.objects) {
                       if (!looked) throw UnpackError(id.hex() + ": a .gitmodules blob the repository was found to hold is not there");
                       self->received.gitmodules(id, looked->content);
                     }
                   } catch (const UnpackError& error) {
                     self->refuse(error.what());
                     return self->run_command();
                   }
                   self->write();
                 }));
  }

  void write() {
    auto length = std::make_shared<uint64_t>(0);
    begin("writing the checked pack to the spool");
    off_thread(
        [this, length] {
          const auto out = files.create(stored_path);
          *length = received.write(spool_reader(), [&out](std::span<const uint8_t> bytes) { out->write(bytes); });
          out->close();
          spool_in.reset();
          stored_in = files.open(stored_path);
        },
        [this, length] {
          if (unpack_error) return run_command();
          if (received.object_count() == 0) return run_command();
          store(*length);
        });
  }

  void store(uint64_t length) {
    // Each piece is a step of its own bytes at the floor rate: the next has
    // its budget from the last written.
    begin("writing the pack's pieces");
    const auto budget = step_budget(packs->options().piece_bytes);
    // Its index is one object every node must be able to take: past that, only
    // this node could ever serve the push.
    const uint64_t objects = received.object_count();
    const auto index_bytes = git::pack_index_size(format, objects, length, packs->options().piece_bytes);
    if (const auto most = packs->options().max_index_bytes; index_bytes > most) {
      refuse("the pack holds " + std::to_string(objects) + " objects, and their index of " + std::to_string(index_bytes) + " bytes is past the " +
             std::to_string(most) + " one node can send another; push it in parts");
      return run_command();
    }
    packs->write_pieces(stored_in, length, PackStore::EachPiece{budget}, executor, guarded([self = shared_from_this()](PiecesWritten pieces) {
                          if (!pieces.finished) {
                            self->refuse(unstored, "its pieces: " + pieces.why);
                            return self->run_command();
                          }
                          std::vector<uint8_t> index;
                          try {
                            index = self->received.index(pieces.bytes);
                            self->new_index = std::make_shared<const git::PackIndex>(git::PackIndex::parse(index));
                          } catch (const std::exception& error) {
                            return self->fail(std::string("the new pack's index: ") + error.what());
                          }
                          // The offer is a step of the index's bytes for each active node.
                          self->begin("writing the pack's index (put here, then offered to every node)");
                          const auto index_budget = self->packs->offer_budget(index.size());
                          self->packs->write_index(index, PackStore::FromOffer{index_budget}, self->executor,
                                                   self->guarded([self, pieces = std::move(pieces)](IndexWritten written) {
                                                     if (!written.finished) {
                                                       self->refuse(unstored, "its index: " + written.why);
                                                       return self->run_command();
                                                     }
                                                     AddPack add{self->snapshot->repo, written.id, {}};
                                                     for (const auto& piece : pieces.bytes.pieces) add.extents.push_back(object_of(piece));
                                                     self->add_pack = std::move(add);
                                                     self->run_command();
                                                   }));
                        }));
  }

  // The commands checked over the repository and the new pack.
  void run_command() {
    try {
      // A pack the repository already names, as a client's retry resends
      // it: its name is its index's hash, which holds the pack's length and
      // pieces' hashes, so the same name is the same bytes, cut the same
      // way. It is there; nothing is added, as git takes a pack it holds.
      if (add_pack) {
        const auto name = name_of(add_pack->pack);
        if (std::any_of(snapshot->packs.begin(), snapshot->packs.end(), [&](const git::IndexedPack& held) { return held.name == name; })) add_pack.reset();
      }
      std::vector<git::PackName> names;
      std::vector<git::IndexedPack> indexes;
      if (add_pack) {
        names.push_back(name_of(add_pack->pack));
        indexes.push_back({names.back(), new_index.get()});
      }
      for (const auto& pack : snapshot->packs) {
        names.push_back(pack.name);
        indexes.push_back(pack);
      }
      locator = std::make_unique<Locator>(format, names, snapshot->multis, indexes);
      layouts = std::make_unique<PackLayouts>(format, indexes);
      const bool checked = request->expects_pack() && !unpack_error;
      present_after = [this, checked](const git::ObjectId& id) -> std::optional<git::ObjectType> {
        if (checked)
          if (const auto type = received.type_of(id)) return type;
        if (const auto found = locator->find(id)) return found->type;
        return std::nullopt;
      };
      command = std::make_shared<PushCommand>(format, snapshot->repo, snapshot->meta.head, *request, unpack_error, add_pack, may_force, present_after,
                                              options.command);
    } catch (const std::exception& error) {
      return fail(std::string("the push's commands: ") + error.what());
    }
    auto reader_after = std::make_shared<ObjectReader>(format, *locator, *layouts, options.reader);
    auto pushing = command;
    Commanded commanded{[pushing, reader_after] {
                          for (;;) {
                            const auto ids = pushing->requests();
                            for (const auto& id : ids) reader_after->want(id);
                            auto taken = reader_after->take();
                            for (auto& [id, looked] : taken) pushing->supply(id, std::move(looked));
                            if (ids.empty() && taken.empty()) break;
                          }
                          return reader_after->requests();
                        },
                        [pushing, reader_after](const Range& range, std::span<const uint8_t> bytes) {
                          reader_after->supply(range, bytes);
                          for (auto& [id, looked] : reader_after->take()) pushing->supply(id, std::move(looked));
                        },
                        [pushing] { return pushing->idle(); }};
    const auto budget = budget_for("checking the commands (tips and fast-forwards)");
    serve(sources(), room_always, std::move(commanded), packs->time(), budget, executor, guarded([self = shared_from_this()](Served served) {
            if (!served.finished) return self->fail("the push's checks could not be made: " + served.why);
            self->commit();
          }));
  }

  std::string pack_refused() const {
    if (!unpack_error) return {};
    return unstored_why.empty() ? *unpack_error : *unpack_error + " (" + unstored_why + ")";
  }

  void commit() {
    std::vector<Operation> operations;
    try {
      operations = command->operations();
    } catch (const std::exception& error) {
      return fail(std::string("the push's commands: ") + error.what());
    }
    if (operations.empty()) {
      Pushed out;
      out.finished = true;
      out.report = command->report(std::nullopt);
      out.pack_refused = pack_refused();
      out.refused_in = refused_in;
      return end(std::move(out));
    }
    // The commit is a step of its operations, not of bytes.
    begin("committing the refs on the repository's shard");
    const auto budget = commit_budget(operations.size());
    repositories->commit(std::move(operations), command->atomic(), budget, executor, guarded([self = shared_from_this()](Committed committed) {
                           Pushed out;
                           out.finished = true;
                           out.report = self->command->report(committed);
                           out.committed = std::move(committed);
                           self->end(std::move(out));
                         }));
  }
};

Push::Push(std::shared_ptr<State> state) : _state(std::move(state)) {}
Push::~Push() = default;

void Push::start(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs, boost::asio::any_io_executor blocking, const RepoId& repo,
                 std::filesystem::path spool, Spool& files, const Entropy& entropy, bool may_force, PushOptions options, std::chrono::milliseconds deadline,
                 boost::asio::any_io_executor executor, std::function<void(PushStarted)> done) {
  auto limits = options.snapshot;
  auto loading_packs = packs;
  auto loading_repositories = repositories;
  load_snapshot(
      std::move(loading_repositories), std::move(loading_packs), repo, true, deadline, executor,
      [repositories = std::move(repositories), packs = std::move(packs), blocking = std::move(blocking), spool = std::move(spool), &files, &entropy, may_force,
       options = std::move(options), done = std::move(done)](SnapshotLoaded loaded) mutable {
        PushStarted out;
        out.why = std::move(loaded.why);
        out.finished = loaded.finished;
        if (loaded.snapshot) {
          auto state = std::make_shared<State>(std::move(repositories), std::move(packs), std::move(blocking), std::move(loaded.snapshot), std::move(spool),
                                               files, entropy, may_force, std::move(options));
          out.push = std::make_shared<Push>(std::move(state));
        }
        done(std::move(out));
      },
      limits);
}

void Push::feed(std::vector<uint8_t> bytes, boost::asio::any_io_executor executor, std::function<void(std::optional<std::string>)> done) {
  _state->executor = std::move(executor);
  _state->take(std::move(bytes), std::move(done));
}

bool Push::whole() const {
  const auto& s = *_state;
  if (s.refused || s.unpack_error || !s.request) return false;  // a broken body is told by its end
  return s.request->commands.empty() || !s.request->expects_pack() || s.received.checksummed();
}

bool Push::side_band() const { return _state->request && _state->request->uses("side-band-64k"); }

void Push::finish(std::chrono::milliseconds step, boost::asio::any_io_executor executor, std::function<void(Pushed)> done) {
  if (step.count() <= 0) throw std::invalid_argument("push: a step's budget that is not positive");
  if (_state->finishing) throw std::logic_error("push: finished a second time");
  _state->finishing = true;
  _state->executor = std::move(executor);
  _state->done = std::move(done);
  _state->each_step = step;
  _state->guarded([state = _state.get()] { state->start_end(); })();
}

}  // namespace ilmarinen::repo
