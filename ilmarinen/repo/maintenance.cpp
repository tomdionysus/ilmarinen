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
#include <stdexcept>
#include <utility>
#include <vector>

#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/reach_index.h"
#include "ilmarinen/repo/serve.h"

namespace ilmarinen::repo {

std::string maintenance_lease(const RepoId& repo) { return "repo/" + repo_prefix(repo) + "maint"; }

namespace {

using dagda::lease::Acquisition;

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

// One call of maintain(): every step on `strand`, one at a time.
struct Run : std::enable_shared_from_this<Run> {
  enum class Phase : uint8_t { holding, released };

  Run(dagda::Context& context, std::shared_ptr<PackStore> packs, std::shared_ptr<const Repositories> repositories, RepoId repo,
      const MaintenanceOptions& options, boost::asio::any_io_executor strand, boost::asio::any_io_executor executor, Maintenance::Done done)
      : _context(context),
        _packs(std::move(packs)),
        _repositories(std::move(repositories)),
        _repo(repo),
        _name(maintenance_lease(repo)),
        _options(options),
        _strand(std::move(strand)),
        _executor(std::move(executor)),
        _done(std::move(done)) {}

  void acquire() {
    if (++_acquisitions > _options.rounds)
      return end_short("the lease " + _name + " was taken " + std::to_string(_options.rounds) + " times, packs still arriving");
    _context.leases().acquire(maintenance_scope, _name, _options.lease, _strand,
                              [self = shared_from_this()](Acquisition got) { self->acquired(std::move(got)); });
  }

  void acquired(Acquisition got) {
    switch (got.outcome) {
      case Acquisition::Outcome::held:
      case Acquisition::Outcome::taken:
        if (!got.lease) return end_short("the lease " + _name + " was taken with no record");
        _lease = *got.lease;
        return load(Phase::holding);
      case Acquisition::Outcome::held_elsewhere:
        return held_elsewhere(got.why);
      // The claim was decided on this node's copy of the record, which had
      // not heard the record that stands. Another's claim: held elsewhere.
      // A release this node had not heard: the lease is takeable now, so it
      // is asked for again, a taking counted against `rounds` (discipline 2:
      // the retry follows the evidence, never a timer).
      case Acquisition::Outcome::lost:
        if (!got.lease) break;
        if (!dagda::lease::released(*got.lease)) return held_elsewhere(got.why);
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
    load_snapshot(
        _repositories, _packs, _repo, true, _options.load, _strand,
        [self = shared_from_this(), phase](SnapshotLoaded loaded) {
          if (!loaded.finished) return self->failed(phase, "the repository could not be loaded: " + loaded.why);
          if (!loaded.snapshot) {
            self->_out.why = "the repository is not there";
            return self->settled(phase);
          }
          auto snapshot = loaded.snapshot;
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
    if (_builds >= _options.rounds) {
      const auto why = "packs still uncovered after " + std::to_string(_builds) + " builds";
      return phase == Phase::holding ? failed(phase, why) : end_short(why);
    }
    if (phase == Phase::released) return acquire();
    build(std::move(snapshot));
  }

  void build(std::shared_ptr<const Snapshot> snapshot) {
    ++_builds;
    std::shared_ptr<const git::PackIndex> midx;
    std::vector<uint8_t> bytes;
    try {
      bytes = git::multi_pack_index_of(snapshot->meta.format, snapshot->packs);
      midx = std::make_shared<const git::PackIndex>(git::PackIndex::parse(bytes));
    } catch (const std::exception& error) {
      return failed(Phase::holding, std::string("the multi-pack index could not be made: ") + error.what());
    }
    _packs->write_index(std::move(bytes), _options.build, _strand, [self = shared_from_this(), snapshot, midx](IndexWritten written) {
      if (!written.finished) return self->failed(Phase::holding, "the multi-pack index could not be written: " + written.why);
      self->read_packs(snapshot, midx, written.id);
    });
  }

  void read_packs(std::shared_ptr<const Snapshot> snapshot, std::shared_ptr<const git::PackIndex> midx, const PackId& midx_id) {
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
    serve(stored_ranges(_packs, snapshot), commanded(command), _packs->time(), _options.build, _strand,
          [self = shared_from_this(), snapshot, midx, midx_id, command](Served served) {
            if (!served.finished) return self->failed(Phase::holding, "the reachability index could not be built: " + served.why);
            std::vector<uint8_t> bytes;
            try {
              bytes = encode_reach_index(command->index());
            } catch (const std::exception& error) {
              return self->failed(Phase::holding, std::string("the reachability index could not be encoded: ") + error.what());
            }
            self->_packs->write_index(std::move(bytes), self->_options.build, self->_strand, [self, midx_id](IndexWritten written) {
              if (!written.finished) return self->failed(Phase::holding, "the reachability index could not be written: " + written.why);
              self->commit(midx_id, written.id);
            });
          });
  }

  // Both named in one commit, if this node still holds the lease: a holder
  // that has stood down names nothing.
  void commit(const PackId& midx_id, const PackId& reach_id) {
    const auto standing = _context.leases().standing(maintenance_scope, _name, *_lease);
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
    _context.leases().release(maintenance_scope, _name, *_lease, _options.lease, _strand, [self = shared_from_this()](dagda::lease::Release released) {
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

  void end() {
    boost::asio::post(_executor, [done = std::move(_done), out = std::move(_out)]() mutable { done(std::move(out)); });
  }

  dagda::Context& _context;
  const std::shared_ptr<PackStore> _packs;
  const std::shared_ptr<const Repositories> _repositories;
  const RepoId _repo;
  const std::string _name;
  const MaintenanceOptions _options;
  const boost::asio::any_io_executor _strand;
  const boost::asio::any_io_executor _executor;
  Maintenance::Done _done;

  std::optional<dagda::lease::Lease> _lease;
  size_t _builds = 0;
  size_t _acquisitions = 0;
  // A step failed: release, then end without loading again.
  bool _broken = false;
  Maintained _out;
};

}  // namespace

std::shared_ptr<Maintenance> Maintenance::make(dagda::Context& context, std::shared_ptr<PackStore> packs, boost::asio::any_io_executor blocking,
                                               dannan::status::ScopedLogger log, MaintenanceOptions options) {
  return std::make_shared<Maintenance>(context, std::move(packs), std::move(blocking), std::move(log), std::move(options));
}

Maintenance::Maintenance(dagda::Context& context, std::shared_ptr<PackStore> packs, boost::asio::any_io_executor blocking, dannan::status::ScopedLogger log,
                         MaintenanceOptions options)
    : _context(context), _packs(std::move(packs)), _blocking(std::move(blocking)), _log(std::move(log)), _options(std::move(options)) {
  if (_options.rounds == 0) throw std::invalid_argument("maintenance: no rounds");
  if (_options.waiting == 0) throw std::invalid_argument("maintenance: no room to wait");
  if (_options.lease.count() <= 0 || _options.load.count() <= 0 || _options.build.count() <= 0)
    throw std::invalid_argument("maintenance: a deadline that is not positive");
}

void Maintenance::maintain(std::shared_ptr<const Repositories> repositories, const RepoId& repo, boost::asio::any_io_executor executor, Done done) {
  auto strand = boost::asio::make_strand(_blocking);
  auto run = std::make_shared<Run>(_context, _packs, std::move(repositories), repo, _options, strand, std::move(executor), std::move(done));
  boost::asio::post(strand, [run] { run->acquire(); });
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

void Maintenance::next() {
  RepoId repo;
  Queued queued;
  {
    dannan::contract::Lock lock(_mutex);
    if (_running || _order.empty()) return;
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
