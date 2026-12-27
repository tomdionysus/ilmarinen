//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/maintenance.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <cstdint>
#include <exception>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/reach_index.h"
#include "ilmarinen/repo/serve.h"

namespace ilmarinen::repo {

std::string maintenance_lease(const RepoId& repo) { return "repo/" + repo_prefix(repo) + "maint"; }

namespace {

// The bytes one read of a source moves into the spool: a buffer's bound, not
// a limit on any pack.
constexpr uint64_t copy_chunk = uint64_t{8} << 20;

// `<repo hex>`, as the repack's spool names and log lines give it.
std::string repo_hex(const RepoId& repo) {
  auto prefix = repo_prefix(repo);
  if (!prefix.empty() && prefix.back() == '/') prefix.pop_back();
  return prefix;
}

// Whether a multi-pack index the snapshot holds names every present pack,
// with a reachability index named beside it. Both are named in one commit,
// so while that multi-pack index is a candidate, the index built over it is
// one too.
bool covered(const Snapshot& snapshot, bool has_reach) {
  if (snapshot.packs.empty()) return true;
  if (!has_reach) return false;
  for (const auto* multi : snapshot.multis) {
    const std::set<git::PackName> named(multi->pack_names().begin(), multi->pack_names().end());
    if (std::all_of(snapshot.packs.begin(), snapshot.packs.end(), [&](const git::IndexedPack& pack) { return named.count(pack.name) > 0; })) return true;
  }
  return false;
}

}  // namespace

// One call of maintain(): every step on `strand`, one at a time; named in
// the header so that Maintenance can reach the runs it drains.
struct MaintenanceRun : std::enable_shared_from_this<MaintenanceRun> {
  enum class Phase : uint8_t { holding, released };

  MaintenanceRun(std::shared_ptr<WorkLeases> leases, std::shared_ptr<PackStore> packs, Spool& spool, dannan::status::ScopedLogger log,
                 std::shared_ptr<const Repositories> repositories, RepoId repo, const MaintenanceOptions& options, size_t index_holders,
                 boost::asio::any_io_executor strand, boost::asio::any_io_executor executor, Maintenance::Done done,
                 std::shared_ptr<const std::atomic<bool>> stopped)
      : _leases(std::move(leases)),
        _packs(std::move(packs)),
        _spool(spool),
        _log(std::move(log)),
        _repositories(std::move(repositories)),
        _repo(repo),
        _name(maintenance_lease(repo)),
        _options(options),
        _index_holders(index_holders),
        _strand(std::move(strand)),
        _executor(std::move(executor)),
        _done(std::move(done)),
        _stopped(std::move(stopped)) {}

  // Maintenance was stopped: the store under it is about to stop, or has, so
  // this run calls it no more and ends here. Its lease, if held, is left for
  // drain() to release, or to end by itself. Checked first by
  // every step that calls the store.
  bool halted() {
    if (!_stopped->load(std::memory_order_acquire)) return false;
    _roll.reset();
    _file.reset();
    remove_spool();
    end_short("maintenance stopped");
    return true;
  }

  // The node drains, its store still running: the lease, held and not being
  // released already, is released within `within`, the run's last call to
  // the store; then `done`. On the strand.
  void drain(std::chrono::milliseconds within, std::function<void()> done) {
    if (!_lease || _releasing) return done();
    _releasing = true;
    _draining = std::move(_lease);
    _lease.reset();
    _draining->give_up(std::min(within, _options.lease), _strand, [self = shared_from_this(), done = std::move(done)](LeaseGivenUp released) {
      if (!released.given_up) self->_log.warn("the lease " + self->_name + " was not released as the node drains; it ends by itself: " + released.why);
      self->_draining.reset();
      done();
    });
  }

  void acquire() {
    if (halted()) return;
    if (++_acquisitions > _options.rounds)
      return end_short("the lease " + _name + " was asked for " + std::to_string(_options.rounds) + " times, the work still not done");
    _leases->take(_name, _options.lease, _strand, [self = shared_from_this()](LeaseTaken got) { self->acquired(std::move(got)); });
  }

  void acquired(LeaseTaken got) {
    switch (got.outcome) {
      case LeaseTaken::Outcome::held:
        _lease = std::move(got.lease);
        return load(Phase::holding);
      case LeaseTaken::Outcome::held_elsewhere:
        return held_elsewhere(got.why);
      // Counted against `rounds` (discipline 2: the retry follows the
      // evidence, never a timer).
      case LeaseTaken::Outcome::ask_again:
        return acquire();
      case LeaseTaken::Outcome::unavailable:
        break;
    }
    end_short("the lease " + _name + " could not be taken: " + got.why);
  }

  void held_elsewhere(const std::string& why) {
    _out.held_elsewhere = true;
    _out.finished = true;
    _out.why = "left to the lease's holder: " + why;
    end();
  }

  // A fresh load, then the reachability index's register at its head.
  void load(Phase phase) {
    if (halted()) return;
    load_snapshot(
        _repositories, _packs, _repo, true, _options.load, _strand,
        [self = shared_from_this(), phase](SnapshotLoaded loaded) {
          if (!loaded.finished) return self->failed(phase, "the repository could not be loaded: " + loaded.why);
          if (!loaded.snapshot) {
            self->_out.why = "the repository is not there";
            return self->settled(phase);
          }
          auto snapshot = loaded.snapshot;
          if (phase == Phase::holding && !self->_repack_tried) {
            self->_repack_tried = true;
            if (self->repack(snapshot)) return;
          }
          self->_repositories->reach_index(self->_repo, snapshot->at, self->_options.load, self->_strand, [self, phase, snapshot](Found<ReachSlot> found) {
            if (!found.finished) return self->failed(phase, "the reachability index's record could not be read: " + found.why);
            if (covered(*snapshot, found.value.has_value())) return self->settled(phase);
            self->uncovered(phase, snapshot);
          });
        },
        _options.snapshot);
  }

  // The indexes cover the packs, or there is nothing to cover.
  void settled(Phase phase) {
    if (phase == Phase::holding) return release();
    _out.finished = true;
    end();
  }

  void uncovered(Phase phase, std::shared_ptr<const Snapshot> snapshot) {
    // One out of reach may cover them: it is waited for, not made again.
    if (!snapshot->multis_unread.empty()) return failed(phase, "the indexes were not rebuilt, a multi-pack index may still stand: " + snapshot->multis_unread);
    if (_builds >= _options.rounds) {
      const auto why = "packs still uncovered after " + std::to_string(_builds) + " builds";
      return phase == Phase::holding ? failed(phase, why) : end_short(why);
    }
    if (phase == Phase::released) return acquire();
    build(std::move(snapshot));
  }

  // The packs are read before either index is written: a control object
  // nothing comes to name stays in every node's store until it is collected.
  void build(std::shared_ptr<const Snapshot> snapshot) {
    if (halted()) return;
    ++_builds;
    std::shared_ptr<const git::PackIndex> midx;
    auto bytes = std::make_shared<std::vector<uint8_t>>();
    try {
      *bytes = git::multi_pack_index_of(snapshot->meta.format, snapshot->packs);
      midx = std::make_shared<const git::PackIndex>(git::PackIndex::parse(*bytes));
    } catch (const std::exception& error) {
      return failed(Phase::holding, std::string("the multi-pack index could not be made: ") + error.what());
    }
    // Said before the packs are read, which may take hours, not after.
    if (const auto most = _packs->options().max_index_bytes; bytes->size() > most)
      return failed(Phase::holding, "the multi-pack index could not be written: it is " + std::to_string(bytes->size()) + " bytes, past the " +
                                        std::to_string(most) + " another node takes in one object");
    read_packs(std::move(snapshot), std::move(midx), std::move(bytes));
  }

  // `why`, with the packs `snapshot` has lost named when there are any: what
  // the build lacked may be in one of them.
  static std::string naming_lost(const Snapshot& snapshot, const std::string& why) {
    const auto lost = snapshot.lost_text();
    return lost.empty() ? why : why + "; " + lost;
  }

  void read_packs(std::shared_ptr<const Snapshot> snapshot, std::shared_ptr<const git::PackIndex> midx, std::shared_ptr<std::vector<uint8_t>> midx_bytes) {
    if (halted()) return;
    auto tips = snapshot->advertised();
    std::sort(tips.begin(), tips.end());
    tips.erase(std::unique(tips.begin(), tips.end()), tips.end());
    std::shared_ptr<ReachCommand> command;
    try {
      command = std::make_shared<ReachCommand>(snapshot->meta.format, snapshot->locator(), snapshot->packs, midx.get(),
                                               name_of(dagda::store::object_id(*midx_bytes)), std::move(tips), _options.reach);
    } catch (const std::exception& error) {
      return failed(Phase::holding, naming_lost(*snapshot, std::string("the reachability index could not be started: ") + error.what()));
    }
    serve(stored_ranges(_packs, snapshot), commanded(command), _packs->time(), _options.build, _strand,
          [self = shared_from_this(), snapshot, midx, midx_bytes, command](Served served) {
            if (!served.finished) {
              return self->failed(Phase::holding, naming_lost(*snapshot, "the reachability index could not be built: " + served.why));
            }
            std::vector<uint8_t> bytes;
            try {
              bytes = encode_reach_index(command->index());
            } catch (const std::exception& error) {
              return self->failed(Phase::holding, std::string("the reachability index could not be encoded: ") + error.what());
            }
            self->write_both(std::move(*midx_bytes), std::move(bytes));
          });
  }

  void write_both(std::vector<uint8_t> midx, std::vector<uint8_t> reach) {
    if (halted()) return;
    _packs->write_index(std::move(midx), _index_holders, _options.build, _strand,
                        [self = shared_from_this(), reach = std::move(reach)](IndexWritten first) mutable {
                          if (!first.finished) return self->failed(Phase::holding, "the multi-pack index could not be written: " + first.why);
                          if (self->halted()) return;
                          self->_packs->write_index(std::move(reach), self->_index_holders, self->_options.build, self->_strand,
                                                    [self, midx_id = first.id](IndexWritten second) {
                                                      if (!second.finished)
                                                        return self->failed(Phase::holding, "the reachability index could not be written: " + second.why);
                                                      self->commit(midx_id, second.id);
                                                    });
                        });
  }

  // ---- The geometric repack (TODO/2026-12-13-repack.md, "The roll-up") ------

  struct Source {
    git::PackName name;
    const git::PackIndex* index = nullptr;
    uint64_t length = 0;
    uint32_t header_count = 0;
  };

  // Starts a repack of `snapshot`'s packs when they are past `auto_packs`
  // and out of progression; false when there is none to do, the build going
  // on as before.
  bool repack(std::shared_ptr<const Snapshot> snapshot) {
    const auto& options = _options.repack;
    if (snapshot->packs.size() - _lost.size() <= options.auto_packs) return false;
    std::vector<PackWeight> weights;
    std::map<PackId, size_t> at;
    for (size_t i = 0; i < snapshot->packs.size(); ++i) {
      const auto& pack = snapshot->packs[i];
      if (!pack.index) return false;
      if (_lost.contains(object_of(pack.name))) continue;
      weights.push_back({object_of(pack.name), pack.index->size()});
      at[weights.back().pack] = i;
    }
    std::vector<PackId> chosen;
    try {
      chosen = geometric_roll_up(std::move(weights), options.geometric_factor);
    } catch (const std::exception& error) {
      _log.warn("repack of " + repo_hex(_repo) + " not chosen: " + error.what());
      return false;
    }
    // Smallest first, as chosen, to the bytes one run may roll: the rest is
    // rolled by the next run.
    std::vector<size_t> taken;
    uint64_t bytes = 0;
    for (const auto& id : chosen) {
      const auto i = at.at(id);
      const auto length = snapshot->packs[i].index->pack_bytes().length;
      if (options.max_bytes && (length > *options.max_bytes || bytes > *options.max_bytes - length)) break;
      bytes += length;
      taken.push_back(i);
    }
    if (taken.size() < 2) return false;
    // Oldest first: `packs` is newest first.
    std::sort(taken.begin(), taken.end(), std::greater<>());
    _sources.clear();
    for (const auto i : taken) {
      const auto& pack = snapshot->packs[i];
      _sources.push_back({pack.name, pack.index, pack.index->pack_bytes().length, 0});
    }
    _roll_snapshot = std::move(snapshot);
    read_header(0);
    return true;
  }

  void read_header(size_t source) {
    if (halted()) return;
    if (source == _sources.size()) return trim_count();
    _packs->read(_roll_snapshot->bytes_of(_sources[source].name), 0, 12, _options.build, _strand, [self = shared_from_this(), source](RangeRead read) {
      if (!read.finished) return self->source_unread(source, read);
      const auto& b = read.bytes;
      if (b.size() != 12 || b[0] != 'P' || b[1] != 'A' || b[2] != 'C' || b[3] != 'K' || b[4] != 0 || b[5] != 0 || b[6] != 0 || (b[7] != 2 && b[7] != 3))
        return self->failed(Phase::holding, "a stored pack of " + repo_hex(self->_repo) + " has no pack header");
      self->_sources[source].header_count = (uint32_t{b[8]} << 24) | (uint32_t{b[9]} << 16) | (uint32_t{b[10]} << 8) | b[11];
      self->read_header(source + 1);
    });
  }

  // The header counts 32 bits of objects, and the new pack's index must be one
  // another node takes: past either, the newest sources are left to the next
  // run (a roll-up of fewer, never a refusal).
  void trim_count() {
    std::vector<uint64_t> kept;
    try {
      kept = kept_by_source(roll_sources());
    } catch (const std::exception& error) {
      return failed(Phase::holding, std::string("the repack could not be counted: ") + error.what());
    }
    const auto& store = _packs->options();
    uint64_t count = 0;
    uint64_t length = 0;
    size_t keep = 0;
    // Oldest first: the newest past the count or the index are dropped.
    for (; keep < _sources.size(); ++keep) {
      count += kept[keep];
      length += _sources[keep].length;
      if (count > UINT32_MAX || git::pack_index_size(_roll_snapshot->meta.format, count, length, store.piece_bytes) > store.max_index_bytes) break;
    }
    _sources.resize(keep);
    if (_sources.size() < 2) return skip_repack();
    check_space();
  }

  void check_space() {
    const auto& options = _options.repack;
    uint64_t needed = options.spool_reserve;
    for (const auto& source : _sources) needed = needed > UINT64_MAX - source.length ? UINT64_MAX : needed + source.length;
    uint64_t free = 0;
    try {
      free = _spool.space(options.spool);
    } catch (const std::exception& error) {
      _log.warn("repack of " + repo_hex(_repo) + " not run: the spool " + options.spool.string() + "'s free space could not be read: " + error.what());
      return skip_repack();
    }
    if (free < needed) {
      _log.warn("repack of " + repo_hex(_repo) + " needs " + std::to_string(needed) + " spool bytes, " + std::to_string(free) + " free in " +
                options.spool.string() + "; not repacked");
      return skip_repack();
    }
    start_copy();
  }

  // No repack this run: the build goes on over the packs as they are.
  void skip_repack() {
    if (halted()) return;
    _sources.clear();
    auto snapshot = std::move(_roll_snapshot);
    _repositories->reach_index(_repo, snapshot->at, _options.load, _strand, [self = shared_from_this(), snapshot](Found<ReachSlot> found) {
      if (!found.finished) return self->failed(Phase::holding, "the reachability index's record could not be read: " + found.why);
      if (covered(*snapshot, found.value.has_value())) return self->settled(Phase::holding);
      self->uncovered(Phase::holding, snapshot);
    });
  }

  std::vector<RollSource> roll_sources() const {
    std::vector<RollSource> out;
    for (const auto& source : _sources) out.push_back({source.index, source.header_count});
    return out;
  }

  void start_copy() {
    _spool_path = _options.repack.spool / ("repack-" + repo_hex(_repo) + "-" + std::to_string(_out.repacked));
    try {
      _file = _spool.create(*_spool_path);
      // The writer lives in this run, beside the file it writes to.
      _roll.emplace(_roll_snapshot->meta.format, roll_sources(), [this](std::span<const uint8_t> bytes) { _file->write(bytes); });
    } catch (const std::exception& error) {
      return copy_failed(std::string("the repack could not be started: ") + error.what());
    }
    copy(0, 12);
  }

  // Source `source`'s bytes from `offset` up to its checksum, a chunk at a
  // time.
  void copy(size_t source, uint64_t offset) {
    if (halted()) return;
    const auto hash = git::raw_size(_roll_snapshot->meta.format);
    if (source == _sources.size()) return finish_copy();
    const auto end = _sources[source].length - hash;
    if (offset >= end) return copy(source + 1, 12);
    const auto length = std::min(copy_chunk, end - offset);
    _packs->read(_roll_snapshot->bytes_of(_sources[source].name), offset, length, _options.build, _strand,
                 [self = shared_from_this(), source, offset, length](RangeRead read) {
                   if (!read.finished) return self->source_unread(source, read);
                   if (read.bytes.size() != length) return self->copy_failed("a pack read for the repack came back short");
                   try {
                     self->_roll->feed(read.bytes);
                   } catch (const std::exception& error) {
                     return self->copy_failed(std::string("the repack's copy failed: ") + error.what());
                   }
                   self->copy(source, offset + length);
                 });
  }

  void finish_copy() {
    if (halted()) return;
    uint64_t length = 0;
    try {
      _roll->finish();
      length = _roll->written();
      _file->close();
    } catch (const std::exception& error) {
      return copy_failed(std::string("the repack's spool could not be finished: ") + error.what());
    }
    _file.reset();
    std::shared_ptr<SpoolInput> input;
    try {
      input = _spool.open(*_spool_path);
    } catch (const std::exception& error) {
      return copy_failed(std::string("the repack's spool could not be opened: ") + error.what());
    }
    // Replicated before anything names it: the commit withdraws sources every
    // replica holds, so the rolled pack must outlive this node (step 4).
    _packs->write_pieces(std::move(input), length, HeldOn::spread, _options.build, _strand, [self = shared_from_this()](PiecesWritten pieces) {
      self->remove_spool();
      if (!pieces.finished) return self->failed(Phase::holding, "the repacked pack could not be written: " + pieces.why);
      self->index_rolled(std::move(pieces.bytes));
    });
  }

  void index_rolled(git::PackBytes bytes) {
    if (halted()) return;
    std::vector<uint8_t> index;
    try {
      index = git::encode_pack_index(_roll_snapshot->meta.format, bytes, _roll->entries());
    } catch (const std::exception& error) {
      return failed(Phase::holding, std::string("the repacked pack's index could not be made: ") + error.what());
    }
    _packs->write_index(std::move(index), _index_holders, _options.build, _strand, [self = shared_from_this(), bytes](IndexWritten written) {
      if (!written.finished) return self->failed(Phase::holding, "the repacked pack's index could not be written: " + written.why);
      self->commit_repack(written.id, bytes);
    });
  }

  // The rolled pack named and its sources withdrawn in one atomic commit, if
  // this node still holds the lease.
  void commit_repack(const PackId& id, const git::PackBytes& bytes) {
    if (halted()) return;
    const auto standing = _lease->standing();
    if (!standing.holds) {
      _lease.reset();
      return end_short("the lease " + _name + " no longer stands: " + standing.why);
    }
    AddPack added{_repo, id, {}};
    for (const auto& piece : bytes.pieces) added.extents.push_back(object_of(piece));
    std::vector<Operation> operations{std::move(added)};
    for (const auto& source : _sources) operations.push_back(RemovePack{_repo, object_of(source.name)});
    _repositories->commit(std::move(operations), true, _options.build, _strand, [self = shared_from_this()](Committed committed) {
      if (!committed.done()) return self->failed(Phase::holding, "the repack could not be committed: " + committed.why);
      ++self->_out.repacked;
      self->_sources.clear();
      self->_roll_snapshot.reset();
      self->load(Phase::holding);
    });
  }

  // A source's bytes did not come. A pack known lost can never be rolled: it
  // is left out, its record kept, and the choice made again without it, so
  // each time round has one pack fewer. One only out of reach ends the run.
  void source_unread(size_t source, const RangeRead& read) {
    const auto pack = object_of(_sources[source].name);
    const auto why = "the pack " + dagda::store::to_string(pack) + " could not be read: " + read.why;
    if (!is_lost(read.answer)) return copy_failed("the repack failed: " + why);
    _log.warn("repack of " + repo_hex(_repo) + " leaves out a lost pack: " + why);
    _lost.insert(pack);
    drop_copy();
    if (!repack(_roll_snapshot)) skip_repack();
  }

  void copy_failed(std::string why) {
    drop_copy();
    failed(Phase::holding, std::move(why));
  }

  void drop_copy() {
    _roll.reset();
    _file.reset();
    remove_spool();
  }

  void remove_spool() {
    if (_spool_path) _spool.remove(*_spool_path);
    _spool_path.reset();
  }

  // Both named in one commit, if this node still holds the lease: a holder
  // that has stood down names nothing.
  void commit(const PackId& midx_id, const PackId& reach_id) {
    if (halted()) return;
    const auto standing = _lease->standing();
    if (!standing.holds) {
      _lease.reset();
      return end_short("the lease " + _name + " no longer stands: " + standing.why);
    }
    std::vector<Operation> operations{SetMultiPackIndex{_repo, midx_id}, SetReachIndex{_repo, reach_id}};
    _repositories->commit(std::move(operations), true, _options.build, _strand, [self = shared_from_this()](Committed committed) {
      if (!committed.done()) return self->failed(Phase::holding, "the indexes could not be named: " + committed.why);
      ++self->_out.built;
      self->load(Phase::holding);
    });
  }

  void release() {
    if (halted()) return;
    _releasing = true;
    _lease->give_up(_options.lease, _strand, [self = shared_from_this()](LeaseGivenUp released) {
      self->_lease.reset();
      const auto unreleased = "the lease " + self->_name + " could not be released: " + released.why;
      if (self->_broken) {
        if (!released.given_up) self->_out.why += "; " + unreleased;
        return self->end();
      }
      if (!released.given_up) return self->end_short(unreleased);
      self->load(Phase::released);
    });
  }

  // A step could not happen: the lease, if held, is released, and the call
  // ends short.
  void failed(Phase phase, std::string why) {
    _out.finished = false;
    _out.why = std::move(why);
    _broken = true;
    if (phase == Phase::holding && _lease) return release();
    end();
  }

  void end_short(std::string why) {
    _out.finished = false;
    _out.why = std::move(why);
    end();
  }

  void end() {
    if (_ended) return;
    _ended = true;
    boost::asio::post(_executor, [done = std::move(_done), out = std::move(_out)]() mutable { done(std::move(out)); });
  }

  const std::shared_ptr<WorkLeases> _leases;
  const std::shared_ptr<PackStore> _packs;
  Spool& _spool;
  const dannan::status::ScopedLogger _log;
  const std::shared_ptr<const Repositories> _repositories;
  const RepoId _repo;
  const std::string _name;
  const MaintenanceOptions _options;
  // Read from the agreed roster when the run started.
  const size_t _index_holders;
  const boost::asio::any_io_executor _strand;
  const boost::asio::any_io_executor _executor;
  Maintenance::Done _done;
  const std::shared_ptr<const std::atomic<bool>> _stopped;

  std::shared_ptr<HeldLease> _lease;
  // The lease drain() is releasing.
  std::shared_ptr<HeldLease> _draining;
  // A release of the lease has been asked for.
  bool _releasing = false;
  // done has been posted.
  bool _ended = false;
  size_t _builds = 0;
  size_t _acquisitions = 0;
  // A step failed: release, then end without loading again.
  bool _broken = false;
  Maintained _out;

  // The repack: tried at most once a call.
  bool _repack_tried = false;
  std::shared_ptr<const Snapshot> _roll_snapshot;
  std::vector<Source> _sources;
  // The packs this run found lost, left out of its repack.
  std::set<PackId> _lost;
  std::optional<std::filesystem::path> _spool_path;
  std::unique_ptr<SpoolFile> _file;
  std::optional<RollWriter> _roll;
};

size_t repack_index_holders(size_t members, std::optional<size_t> asked) { return std::max(members / 2 + 1, asked.value_or(0)); }

std::shared_ptr<Maintenance> Maintenance::make(std::shared_ptr<WorkLeases> leases, Roster roster, std::shared_ptr<PackStore> packs, Spool& spool,
                                               boost::asio::any_io_executor blocking, dannan::status::ScopedLogger log, MaintenanceOptions options) {
  return std::make_shared<Maintenance>(std::move(leases), std::move(roster), std::move(packs), spool, std::move(blocking), std::move(log), std::move(options));
}

Maintenance::Maintenance(std::shared_ptr<WorkLeases> leases, Roster roster, std::shared_ptr<PackStore> packs, Spool& spool,
                         boost::asio::any_io_executor blocking, dannan::status::ScopedLogger log, MaintenanceOptions options)
    : _leases(std::move(leases)),
      _roster(std::move(roster)),
      _packs(std::move(packs)),
      _spool(spool),
      _blocking(std::move(blocking)),
      _log(std::move(log)),
      _options(std::move(options)) {
  if (!_leases) throw std::invalid_argument("maintenance: no leases");
  if (!_roster) throw std::invalid_argument("maintenance: no roster");
  if (_options.rounds == 0) throw std::invalid_argument("maintenance: no rounds");
  if (_options.waiting == 0) throw std::invalid_argument("maintenance: no room to wait");
  if (_options.lease.count() <= 0 || _options.load.count() <= 0 || _options.build.count() <= 0)
    throw std::invalid_argument("maintenance: a deadline that is not positive");
  if (_options.repack.geometric_factor < 2) throw std::invalid_argument("maintenance: a geometric factor below two");
  if (_options.repack.index_holders == size_t{0}) throw std::invalid_argument("maintenance: a rolled pack's index no node need hold");
}

void Maintenance::maintain(std::shared_ptr<const Repositories> repositories, const RepoId& repo, boost::asio::any_io_executor executor, Done done) {
  if (_stopped->load(std::memory_order_acquire)) {
    Maintained out;
    out.why = "maintenance stopped";
    boost::asio::post(executor, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
    return;
  }
  auto strand = boost::asio::make_strand(_blocking);
  // The roster as agreed when the run starts.
  const auto holders = repack_index_holders(_roster(), _options.repack.index_holders);
  auto run = std::make_shared<MaintenanceRun>(_leases, _packs, _spool, _log, std::move(repositories), repo, _options, holders, strand, std::move(executor),
                                              std::move(done), _stopped);
  {
    dannan::contract::Lock lock(_mutex);
    std::erase_if(_runs, [](const auto& each) { return each.expired(); });
    _runs.push_back(run);
  }
  boost::asio::post(strand, [self = shared_from_this(), run] {
    self->sweep();
    run->acquire();
  });
}

// A repack's spool left by a node that stopped mid-copy is removed before
// this node's first run; no other spool file is touched.
void Maintenance::sweep() {
  {
    dannan::contract::Lock lock(_mutex);
    if (_swept) return;
    _swept = true;
  }
  try {
    for (const auto& name : _spool.names(_options.repack.spool))
      if (name.starts_with("repack-")) _spool.remove(_options.repack.spool / name);
  } catch (const std::exception& error) {
    _log.warn("leftover repack spools in " + _options.repack.spool.string() + " could not be listed: " + error.what());
  }
}

bool Maintenance::after_push(std::shared_ptr<const Repositories> repositories, const RepoId& repo, Done done) {
  {
    dannan::contract::Lock lock(_mutex);
    if (_short.erase(repo)) std::erase(_short_order, repo);
  }
  return ask(std::move(repositories), repo, std::move(done));
}

bool Maintenance::after_fetch(std::shared_ptr<const Repositories> repositories, const RepoId& repo, Done done) {
  {
    dannan::contract::Lock lock(_mutex);
    if (_short.contains(repo)) return false;
  }
  return ask(std::move(repositories), repo, std::move(done));
}

bool Maintenance::ask(std::shared_ptr<const Repositories> repositories, const RepoId& repo, Done done) {
  {
    dannan::contract::Lock lock(_mutex);
    if (_stopped->load(std::memory_order_acquire)) return false;
    auto queued = _queued.find(repo);
    if (queued == _queued.end()) {
      if (_queued.size() >= _options.waiting) {
        _log.warn("maintenance of " + repo_prefix(repo) + " dropped: " + std::to_string(_options.waiting) + " repositories already wait");
        return false;
      }
      queued = _queued.emplace(repo, Queued{std::move(repositories), {}}).first;
      _order.push_back(repo);
    } else {
      queued->second.repositories = std::move(repositories);
    }
    if (done) queued->second.done.push_back(std::move(done));
  }
  next();
  return true;
}

void Maintenance::stop() { _stopped->store(true, std::memory_order_release); }

void Maintenance::drain(std::chrono::milliseconds within, std::function<void()> done) {
  stop();
  std::vector<std::shared_ptr<MaintenanceRun>> live;
  {
    dannan::contract::Lock lock(_mutex);
    for (const auto& each : _runs)
      if (auto run = each.lock()) live.push_back(std::move(run));
    _runs.clear();
  }
  if (live.empty()) return boost::asio::post(_blocking, std::move(done));
  auto left = std::make_shared<std::atomic<size_t>>(live.size());
  auto once = std::make_shared<std::function<void()>>(std::move(done));
  for (auto& run : live)
    boost::asio::post(run->_strand, [run, within, left, once, blocking = _blocking] {
      run->drain(within, [left, once, blocking] {
        if (left->fetch_sub(1) == 1) boost::asio::post(blocking, std::move(*once));
      });
    });
}

void Maintenance::next() {
  RepoId repo;
  Queued queued;
  {
    dannan::contract::Lock lock(_mutex);
    if (_running || _order.empty() || _stopped->load(std::memory_order_acquire)) return;
    repo = _order.front();
    _order.pop_front();
    auto at = _queued.find(repo);
    queued = std::move(at->second);
    _queued.erase(at);
    _running = true;
  }
  maintain(queued.repositories, repo, _blocking, [self = shared_from_this(), repo, waiting = std::move(queued.done)](Maintained maintained) {
    if (!maintained.finished)
      self->_log.warn("maintenance of " + repo_prefix(repo) + " ended short: " + maintained.why);
    else if (maintained.built > 0)
      self->_log.info("maintenance of " + repo_prefix(repo) + ": " + std::to_string(maintained.built) + " builds of its indexes");
    {
      dannan::contract::Lock lock(self->_mutex);
      self->_running = false;
      if (!maintained.finished && self->_short.insert(repo).second) {
        self->_short_order.push_back(repo);
        if (self->_short_order.size() > self->_options.waiting) {
          self->_short.erase(self->_short_order.front());
          self->_short_order.pop_front();
        }
      }
    }
    for (const auto& done : waiting) done(maintained);
    self->next();
  });
}

}  // namespace ilmarinen::repo
