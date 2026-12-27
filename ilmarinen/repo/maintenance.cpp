//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/maintenance.h"

#include <algorithm>
#include <atomic>
#include <boost/asio/execution/outstanding_work.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/prefer.hpp>
#include <cstdint>
#include <exception>
#include <map>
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

using dagda::lease::Acquisition;

// The bytes one read of a source moves into the spool: a buffer's bound, not
// a limit on any pack.
constexpr uint64_t copy_chunk = uint64_t{8} << 20;

constexpr const char* stopped_why = "maintenance stopped";

// `<repo hex>`, as the repack's spool names and log lines give it.
std::string repo_hex(const RepoId& repo) {
  auto prefix = repo_prefix(repo);
  if (!prefix.empty() && prefix.back() == '/') prefix.pop_back();
  return prefix;
}

// The packs a repack of the snapshot rolls up now, as places in its `packs`,
// smallest first: none when none is due.
struct RollChoice {
  std::vector<size_t> packs;
  // `max_bytes` left some that are out of progression.
  bool remainder = false;
  // Why none could be chosen, when that is a fault.
  std::string why;
};

RollChoice due_repack(const Snapshot& snapshot, const RepackOptions& options) {
  RollChoice out;
  if (snapshot.packs.size() <= options.auto_packs) return out;
  std::vector<PackWeight> weights;
  std::map<PackId, size_t> at;
  for (size_t i = 0; i < snapshot.packs.size(); ++i) {
    const auto& pack = snapshot.packs[i];
    if (!pack.index) return out;
    weights.push_back({object_of(pack.name), pack.index->size()});
    at[weights.back().pack] = i;
  }
  std::vector<PackId> chosen;
  try {
    chosen = geometric_roll_up(std::move(weights), options.geometric_factor);
  } catch (const std::exception& error) {
    out.why = error.what();
    return out;
  }
  // To the bytes one run may roll: the rest is rolled by the next run.
  uint64_t bytes = 0;
  for (const auto& id : chosen) {
    const auto i = at.at(id);
    const auto length = snapshot.packs[i].index->pack_bytes().length;
    if (options.max_bytes && (length > *options.max_bytes || bytes > *options.max_bytes - length)) break;
    bytes += length;
    out.packs.push_back(i);
  }
  out.remainder = out.packs.size() < chosen.size();
  // One pack rolls into nothing smaller.
  if (out.packs.size() < 2) out.packs.clear();
  return out;
}

}  // namespace

// One call of maintain(): every step on `strand`, one at a time; named in
// the header so that Maintenance can reach the runs it drains. It is counted
// as work on the pool under `strand` from its making to its end, so joining
// the pool waits for it while the store has yet to answer.
struct MaintenanceRun : std::enable_shared_from_this<MaintenanceRun> {
  enum class Phase : uint8_t { holding, released };

  MaintenanceRun(dagda::Context& context, std::shared_ptr<PackStore> packs, Spool& spool, dannan::status::ScopedLogger log,
                 std::shared_ptr<const Repositories> repositories, RepoId repo, const MaintenanceOptions& options, size_t index_holders,
                 boost::asio::any_io_executor strand, boost::asio::any_io_executor executor, Maintenance::Done done, std::stop_token stopping)
      : _context(context),
        _packs(std::move(packs)),
        _spool(spool),
        _log(std::move(log)),
        _repositories(std::move(repositories)),
        _repo(repo),
        _name(maintenance_lease(repo)),
        _options(options),
        _index_holders(index_holders),
        _stopping(std::move(stopping)),
        _strand(std::move(strand)),
        _work(boost::asio::prefer(_strand, boost::asio::execution::outstanding_work.tracked)),
        _executor(std::move(executor)),
        _done(std::move(done)) {}

  // Maintenance was stopped: the store under it is about to stop, or has, so
  // this run calls it no more and ends here. Its lease, if held, is left for
  // drain() to release, or to lapse by the absence window. Checked first by
  // every step that calls the store.
  bool halted() {
    if (!_stopping.stop_requested()) return false;
    give_up(stopped_why);
    return true;
  }

  // Ends short, a repack's copy in progress removed.
  void give_up(std::string why) {
    _roll.reset();
    _file.reset();
    remove_spool();
    end_short(std::move(why));
  }

  // The node drains, its store still running: the lease, held and not being
  // released already, is released within `within`, the run's last call to
  // the store; then `done`. On the strand.
  void drain(std::chrono::milliseconds within, std::function<void()> done) {
    if (!_lease || _releasing) return done();
    _releasing = true;
    _draining = std::move(_lease);
    _lease.reset();
    _context.leases().release(
        maintenance_scope, _name, *_draining, std::min(within, _options.lease), _strand,
        [self = shared_from_this(), done = std::move(done)](dagda::lease::Release released) {
          if (!released.released)
            self->_log.warn("the lease " + self->_name + " was not released as the node drains; it lapses by the absence window: " + released.why);
          self->_draining.reset();
          done();
        });
  }

  void start() {
    _on_stop.emplace(_stopping, [weak = weak_from_this(), strand = _strand] {
      if (auto self = weak.lock()) boost::asio::post(strand, [self = std::move(self)] { self->halt(); });
    });
    acquire();
  }

  // The stop was asked for: whatever is out now is waited for no longer than
  // `stop`.
  void halt() {
    if (_ended) return;
    const auto& time = _packs->time();
    _halt = dannan::contract::TimeWait::start(_strand, time, time.now() + _options.stop, [weak = weak_from_this()] {
      if (const auto self = weak.lock()) self->give_up(std::string(stopped_why) + ", and the store had not answered");
    });
  }

  void step(MaintenanceStep step) const {
    if (_options.stepped) _options.stepped(step);
  }

  void acquire() {
    if (halted()) return;
    if (++_acquisitions > _options.rounds)
      return end_short("the lease " + _name + " was taken " + std::to_string(_options.rounds) + " times, packs still arriving");
    step(MaintenanceStep::acquire);
    _context.leases().acquire(maintenance_scope, _name, _options.lease, _strand,
                              [self = shared_from_this()](Acquisition got) { self->acquired(std::move(got)); });
  }

  void acquired(Acquisition got) {
    if (_ended) return;
    switch (got.outcome) {
      case Acquisition::Outcome::held:
      case Acquisition::Outcome::taken:
        if (!got.lease) return end_short("the lease " + _name + " was taken with no record");
        _lease = *got.lease;
        return load(Phase::holding);
      case Acquisition::Outcome::held_elsewhere:
        return held_elsewhere(got.why);
      // The claim was decided on this node's copy of the record, which had
      // not heard the record that stands. That record is now this node's
      // copy, so the lease is asked for again and decided on it: a member's
      // claim is held elsewhere, a release or a holder absent past the
      // window is taken. Counted against `rounds` (discipline 2: the retry
      // follows the evidence, never a timer).
      case Acquisition::Outcome::lost:
        if (!got.lease) break;
        return acquire();
      // Takeable, but this node's rank has not come: nobody else was asked to
      // do the work, so it is not left to anyone (rank 0 never waits).
      case Acquisition::Outcome::waiting:
      case Acquisition::Outcome::failed:
        break;
    }
    end_short("the lease " + _name + " could not be taken (" + dagda::lease::outcome_name(got.outcome) + "): " + got.why);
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
    step(MaintenanceStep::load);
    load_snapshot(
        _repositories, _packs, _repo, true, _options.load, _strand,
        [self = shared_from_this(), phase](SnapshotLoaded loaded) {
          if (self->_ended) return;
          if (!loaded.finished) return self->failed(phase, "the repository could not be loaded: " + loaded.why);
          self->_counts = loaded.snapshot ? loaded.snapshot->packs_indexed() : PacksIndexed{};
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
            if (self->_ended) return;
            if (!found.finished) return self->failed(phase, "the reachability index's record could not be read: " + found.why);
            if (!snapshot->build_due(self->_options.index, found.value.has_value())) return self->settled(phase);
            self->due(phase, snapshot);
          });
        },
        _options.snapshot);
  }

  // No build is due.
  void settled(Phase phase) {
    if (phase == Phase::holding) return release();
    _out.finished = true;
    end();
  }

  void due(Phase phase, std::shared_ptr<const Snapshot> snapshot) {
    if (_builds >= _options.rounds) {
      const auto why = "a build still due after " + std::to_string(_builds) + " builds";
      return phase == Phase::holding ? failed(phase, why) : end_short(why);
    }
    if (phase == Phase::released) return acquire();
    build(std::move(snapshot));
  }

  void build(std::shared_ptr<const Snapshot> snapshot) {
    if (halted()) return;
    step(MaintenanceStep::build);
    ++_builds;
    std::shared_ptr<const git::PackIndex> midx;
    std::vector<uint8_t> bytes;
    try {
      bytes = git::multi_pack_index_of(snapshot->meta.format, snapshot->packs);
      midx = std::make_shared<const git::PackIndex>(git::PackIndex::parse(bytes));
    } catch (const std::exception& error) {
      return failed(Phase::holding, std::string("the multi-pack index could not be made: ") + error.what());
    }
    _packs->write_index(std::move(bytes), _index_holders, _options.build, _strand, [self = shared_from_this(), snapshot, midx](IndexWritten written) {
      if (self->_ended) return;
      if (!written.finished) return self->failed(Phase::holding, "the multi-pack index could not be written: " + written.why);
      self->read_packs(snapshot, midx, written.id);
    });
  }

  void read_packs(std::shared_ptr<const Snapshot> snapshot, std::shared_ptr<const git::PackIndex> midx, const PackId& midx_id) {
    if (halted()) return;
    auto tips = snapshot->advertised();
    std::sort(tips.begin(), tips.end());
    tips.erase(std::unique(tips.begin(), tips.end()), tips.end());
    std::shared_ptr<ReachCommand> command;
    try {
      command = std::make_shared<ReachCommand>(snapshot->meta.format, snapshot->locator(), snapshot->packs, midx.get(), name_of(midx_id), std::move(tips),
                                               _options.reach);
    } catch (const std::exception& error) {
      return failed(Phase::holding, std::string("the reachability index could not be started: ") + error.what());
    }
    // Reading the packs may be long: a stop ends it at its next request.
    auto reading = commanded(command);
    reading.requests = [stopping = _stopping, requests = std::move(reading.requests)] {
      if (stopping.stop_requested()) throw std::runtime_error(std::string(stopped_why));
      return requests();
    };
    serve(stored_ranges(_packs, snapshot), std::move(reading), _packs->time(), _options.build, _strand,
          [self = shared_from_this(), snapshot, midx, midx_id, command](Served served) {
            if (self->_ended) return;
            if (!served.finished) return self->failed(Phase::holding, "the reachability index could not be built: " + served.why);
            std::vector<uint8_t> bytes;
            try {
              bytes = encode_reach_index(command->index());
            } catch (const std::exception& error) {
              return self->failed(Phase::holding, std::string("the reachability index could not be encoded: ") + error.what());
            }
            self->_packs->write_index(std::move(bytes), self->_index_holders, self->_options.build, self->_strand, [self, midx_id](IndexWritten written) {
              if (self->_ended) return;
              if (!written.finished) return self->failed(Phase::holding, "the reachability index could not be written: " + written.why);
              self->commit(midx_id, written.id);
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
    auto choice = due_repack(*snapshot, _options.repack);
    if (!choice.why.empty()) _log.warn("repack of " + repo_hex(_repo) + " not chosen: " + choice.why);
    if (choice.packs.empty()) return false;
    if (choice.remainder) _out.left = RepackLeft::remainder;
    auto& taken = choice.packs;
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
      if (self->_ended) return;
      if (!read.finished) return self->failed(Phase::holding, "a pack's header could not be read for the repack: " + read.why);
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
    if (keep < _sources.size()) _out.left = RepackLeft::remainder;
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
      const auto why = "the spool " + options.spool.string() + "'s free space could not be read: " + error.what();
      return no_space(why, "not run: " + why);
    }
    if (free < needed) {
      const auto short_of = "needs " + std::to_string(needed) + " spool bytes, " + std::to_string(free) + " free in " + options.spool.string();
      return no_space("it " + short_of, short_of);
    }
    start_copy();
  }

  void no_space(const std::string& why, const std::string& logged) {
    _out.left = RepackLeft::no_space;
    _out.why = "not repacked: " + why;
    _log.warn("repack of " + repo_hex(_repo) + " " + logged);
    skip_repack();
  }

  // No repack this run: the build goes on over the packs as they are.
  void skip_repack() {
    if (halted()) return;
    _sources.clear();
    auto snapshot = std::move(_roll_snapshot);
    _repositories->reach_index(_repo, snapshot->at, _options.load, _strand, [self = shared_from_this(), snapshot](Found<ReachSlot> found) {
      if (self->_ended) return;
      if (!found.finished) return self->failed(Phase::holding, "the reachability index's record could not be read: " + found.why);
      if (!snapshot->build_due(self->_options.index, found.value.has_value())) return self->settled(Phase::holding);
      self->due(Phase::holding, snapshot);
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
                   if (self->_ended) return;
                   if (!read.finished) return self->copy_failed("a pack could not be read for the repack: " + read.why);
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
    _packs->write_pieces(std::move(input), length, dagda::store::Durability::replicated, _options.build, _strand,
                         [self = shared_from_this()](PiecesWritten pieces) {
                           if (self->_ended) return;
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
      if (self->_ended) return;
      if (!written.finished) return self->failed(Phase::holding, "the repacked pack's index could not be written: " + written.why);
      self->commit_repack(written.id, bytes);
    });
  }

  // The rolled pack named and its sources withdrawn in one atomic commit, if
  // this node still holds the lease.
  void commit_repack(const PackId& id, const git::PackBytes& bytes) {
    if (halted()) return;
    const auto standing = _context.leases().standing(maintenance_scope, _name, *_lease);
    if (!standing.holds) {
      _lease.reset();
      return end_short("the lease " + _name + " no longer stands: " + standing.why);
    }
    AddPack added{_repo, id, {}};
    for (const auto& piece : bytes.pieces) added.extents.push_back(object_of(piece));
    std::vector<Operation> operations{std::move(added)};
    for (const auto& source : _sources) operations.push_back(RemovePack{_repo, object_of(source.name)});
    _repositories->commit(std::move(operations), true, _options.build, _strand, [self = shared_from_this()](Committed committed) {
      if (self->_ended) return;
      if (!committed.done()) return self->failed(Phase::holding, "the repack could not be committed: " + committed.why);
      ++self->_out.repacked;
      self->_sources.clear();
      self->_roll_snapshot.reset();
      self->load(Phase::holding);
    });
  }

  void copy_failed(std::string why) {
    _roll.reset();
    _file.reset();
    remove_spool();
    failed(Phase::holding, std::move(why));
  }

  void remove_spool() {
    if (_spool_path) _spool.remove(*_spool_path);
    _spool_path.reset();
  }

  // Both named in one commit, if this node still holds the lease: a holder
  // that has stood down names nothing.
  void commit(const PackId& midx_id, const PackId& reach_id) {
    if (halted()) return;
    const auto standing = _context.leases().standing(maintenance_scope, _name, *_lease);
    if (!standing.holds) {
      _lease.reset();
      return end_short("the lease " + _name + " no longer stands: " + standing.why);
    }
    std::vector<Operation> operations{SetMultiPackIndex{_repo, midx_id}, SetReachIndex{_repo, reach_id}};
    step(MaintenanceStep::commit);
    _repositories->commit(std::move(operations), true, _options.build, _strand, [self = shared_from_this()](Committed committed) {
      if (self->_ended) return;
      if (!committed.done()) return self->failed(Phase::holding, "the indexes could not be named: " + committed.why);
      ++self->_out.built;
      self->load(Phase::holding);
    });
  }

  void release() {
    if (halted()) return;
    _releasing = true;
    step(MaintenanceStep::release);
    _context.leases().release(maintenance_scope, _name, *_lease, _options.lease, _strand, [self = shared_from_this()](dagda::lease::Release released) {
      if (self->_ended) return;
      self->_lease.reset();
      const auto unreleased = "the lease " + self->_name + " could not be released: " + released.why;
      if (self->_broken) {
        if (!released.released) self->_out.why += "; " + unreleased;
        return self->end();
      }
      if (!released.released) return self->end_short(unreleased);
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

  // The end is posted before the run stops counting as work, so the pool is
  // never seen idle between the two.
  void end() {
    if (_ended) return;
    _ended = true;
    if (_halt) _halt->cancel();
    if (_counts && _options.looked) _options.looked(_repo, *_counts);
    boost::asio::post(_executor, [done = std::move(_done), out = std::move(_out)]() mutable { done(std::move(out)); });
    _work = nullptr;
  }

  dagda::Context& _context;
  const std::shared_ptr<PackStore> _packs;
  Spool& _spool;
  const dannan::status::ScopedLogger _log;
  const std::shared_ptr<const Repositories> _repositories;
  const RepoId _repo;
  const std::string _name;
  const MaintenanceOptions _options;
  // Read from the agreed roster when the run started.
  const size_t _index_holders;
  const std::stop_token _stopping;
  const boost::asio::any_io_executor _strand;
  boost::asio::any_io_executor _work;
  const boost::asio::any_io_executor _executor;
  Maintenance::Done _done;

  std::optional<dagda::lease::Lease> _lease;
  // The lease drain() is releasing.
  std::optional<dagda::lease::Lease> _draining;
  // A release of the lease has been asked for.
  bool _releasing = false;
  // done has been posted.
  bool _ended = false;
  size_t _builds = 0;
  size_t _acquisitions = 0;
  // A step failed: release, then end without loading again.
  bool _broken = false;
  // The packs as last loaded.
  std::optional<PacksIndexed> _counts;
  Maintained _out;

  // The repack: tried at most once a call.
  bool _repack_tried = false;
  std::shared_ptr<const Snapshot> _roll_snapshot;
  std::vector<Source> _sources;
  std::optional<std::filesystem::path> _spool_path;
  std::unique_ptr<SpoolFile> _file;
  std::optional<RollWriter> _roll;

  // The bound on what the store owes after a stop.
  std::shared_ptr<dannan::contract::TimeWait> _halt;
  // Last, so it is gone before anything its callback reaches.
  std::optional<std::stop_callback<std::function<void()>>> _on_stop;
};

size_t repack_index_holders(size_t members, std::optional<size_t> asked) { return std::max(members / 2 + 1, asked.value_or(0)); }

std::shared_ptr<Maintenance> Maintenance::make(dagda::Context& context, Roster roster, std::shared_ptr<PackStore> packs, Spool& spool,
                                               boost::asio::any_io_executor blocking, dannan::status::ScopedLogger log, MaintenanceOptions options) {
  return std::make_shared<Maintenance>(context, std::move(roster), std::move(packs), spool, std::move(blocking), std::move(log), std::move(options));
}

Maintenance::Maintenance(dagda::Context& context, Roster roster, std::shared_ptr<PackStore> packs, Spool& spool, boost::asio::any_io_executor blocking,
                         dannan::status::ScopedLogger log, MaintenanceOptions options)
    : _context(context),
      _roster(std::move(roster)),
      _packs(std::move(packs)),
      _spool(spool),
      _blocking(std::move(blocking)),
      _log(std::move(log)),
      _options(std::move(options)) {
  if (!_roster) throw std::invalid_argument("maintenance: no roster");
  if (_options.rounds == 0) throw std::invalid_argument("maintenance: no rounds");
  if (_options.lease.count() <= 0 || _options.load.count() <= 0 || _options.build.count() <= 0 || _options.stop.count() <= 0)
    throw std::invalid_argument("maintenance: a deadline that is not positive");
  if (_options.repack.geometric_factor < 2) throw std::invalid_argument("maintenance: a geometric factor below two");
  if (_options.repack.index_holders == size_t{0}) throw std::invalid_argument("maintenance: a rolled pack's index no node need hold");
}

void Maintenance::maintain(std::shared_ptr<const Repositories> repositories, const RepoId& repo, boost::asio::any_io_executor executor, Done done) {
  if (_stopping.stop_requested()) {
    Maintained out;
    out.why = stopped_why;
    boost::asio::post(executor, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
    return;
  }
  auto strand = boost::asio::make_strand(_blocking);
  // The roster as agreed when the run starts.
  const auto holders = repack_index_holders(_roster(), _options.repack.index_holders);
  auto run = std::make_shared<MaintenanceRun>(_context, _packs, _spool, _log, std::move(repositories), repo, _options, holders, strand, std::move(executor),
                                              std::move(done), _stopping.get_token());
  {
    dannan::contract::Lock lock(_mutex);
    std::erase_if(_runs, [](const auto& each) { return each.expired(); });
    _runs.push_back(run);
  }
  boost::asio::post(strand, [self = shared_from_this(), run] {
    self->sweep();
    run->start();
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

void Maintenance::owed(std::shared_ptr<const Repositories> repositories, const RepoId& repo, boost::asio::any_io_executor executor,
                       std::function<void(MaintenanceOwed)> done) {
  const auto answer = [executor, done = std::move(done)](MaintenanceOwed out) {
    boost::asio::post(executor, [done, out = std::move(out)]() mutable { done(std::move(out)); });
  };
  if (_stopping.stop_requested()) return answer({false, false, stopped_why});
  const auto strand = boost::asio::make_strand(_blocking);
  load_snapshot(
      repositories, _packs, repo, false, _options.load, strand,
      [self = shared_from_this(), repositories, repo, strand, answer](SnapshotLoaded loaded) {
        if (!loaded.finished) return answer({false, false, "the repository could not be loaded: " + loaded.why});
        const auto snapshot = loaded.snapshot;
        if (self->_options.looked) self->_options.looked(repo, snapshot ? snapshot->packs_indexed() : PacksIndexed{});
        if (!snapshot) return answer({true, false, {}});
        if (!due_repack(*snapshot, self->_options.repack).packs.empty()) return answer({true, true, {}});
        if (self->_stopping.stop_requested()) return answer({false, false, stopped_why});
        repositories->reach_index(repo, snapshot->at, self->_options.load, strand, [snapshot, answer, rule = self->_options.index](Found<ReachSlot> found) {
          if (!found.finished) return answer({false, false, "the reachability index's record could not be read: " + found.why});
          answer({true, snapshot->build_due(rule, found.value.has_value()), {}});
        });
      },
      _options.snapshot);
}

void Maintenance::stop() { _stopping.request_stop(); }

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

}  // namespace ilmarinen::repo
