//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/snapshot.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

#include "dannan/contract/thread_safety.h"
#include "ilmarinen/repo/advertisement.h"

namespace ilmarinen::repo {
namespace {

// Lost packs a message names before it counts the rest.
constexpr size_t lost_named = 3;

// The stamp of the newest write naming the pack present.
int64_t newest_present(const PackSlot& slot) {
  int64_t out = INT64_MIN;
  for (const auto& candidate : slot.candidates)
    if (candidate.value) out = std::max(out, candidate.stamp_ns);
  return out;
}

// One load, step by step on the caller's executor: caught up, meta, refs,
// packs, the multi-pack index, the reachability index's register, the
// indexes, then the reachability index.
class Loader : public std::enable_shared_from_this<Loader> {
 public:
  Loader(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs, RepoId repo, std::chrono::milliseconds deadline,
         boost::asio::any_io_executor executor, std::function<void(SnapshotLoaded)> done, SnapshotLimits limits)
      : _repositories(std::move(repositories)),
        _packs(std::move(packs)),
        _repo(repo),
        _time(_packs->time()),
        _until(_time.now() + deadline),
        _executor(std::move(executor)),
        _done(std::move(done)),
        _limits(limits) {}

  void start(bool fresh) {
    if (!fresh) return read_meta();
    const auto wait = catch_up_wait();
    if (!wait) return fail("loading the repository: past its deadline");
    _repositories->caught_up(_repo, *wait, _executor, [self = shared_from_this()](dagda::CaughtUp answer) {
      if (answer.finished && answer.caught_up) {
        // The head the answer compared, which covers every peer it heard; the
        // current view may not have reached it yet.
        self->_caught_up = true;
        return self->read_meta(answer.at);
      }
      // A peer it hears holds a head it lacks: take the peers' heads first.
      if (answer.finished && !answer.behind.empty()) return self->catch_up();
      // Alone, unheard or out of time: it serves its own view (design 4.5).
      self->read_meta();
    });
  }

 private:
  // The caught-up question and the catch-up are each bounded by the shorter
  // of the limit's wait and what is left.
  std::optional<std::chrono::milliseconds> catch_up_wait() const {
    const auto left = remaining();
    if (!left) return std::nullopt;
    return std::min(*left, _limits.catch_up);
  }

  void catch_up() {
    _converged = true;
    const auto wait = catch_up_wait();
    if (!wait) return fail("loading the repository: past its deadline");
    _repositories->converge(_repo, *wait, _executor, [self = shared_from_this()](Found<bool> found) {
      if (found.finished && found.value) return self->read_meta(found.at);
      self->read_meta();
    });
  }

  std::optional<std::chrono::milliseconds> remaining() const {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(_until - _time.now());
    if (left.count() <= 0) return std::nullopt;
    return left;
  }

  void end(SnapshotLoaded out) {
    out.caught_up = _caught_up;
    // Every step completes on the executor already; posting keeps a load that
    // ends before any call from answering inline.
    boost::asio::post(_executor, [done = std::move(_done), out = std::move(out)]() mutable { done(std::move(out)); });
  }
  void fail(std::string why) {
    SnapshotLoaded out;
    out.why = std::move(why);
    end(std::move(out));
  }

  void read_meta(std::optional<dagda::heads::HeadIdentity> at = std::nullopt) {
    const auto left = remaining();
    if (!left) return fail("loading the repository: past its deadline");
    _repositories->meta(_repo, at, *left, _executor, [self = shared_from_this(), at](Found<MetaSlot> found) {
      // Caught up at a head committed here but not yet decoded (a node
      // that has just taken its peers' heads): take them, decoded, once.
      if (!found.finished && at && !self->_converged) return self->catch_up();
      if (!found.finished) return self->fail("the repository's meta could not be read: " + found.why);
      if (!found.value) {
        SnapshotLoaded out;
        out.finished = true;
        return self->end(std::move(out));
      }
      self->_at = found.at;
      self->_meta = values(*found.value).front();
      self->read_refs(std::nullopt);
    });
  }

  void read_refs(std::optional<std::string> from) {
    const auto left = remaining();
    if (!left) return fail("loading the repository: past its deadline");
    _repositories->refs(_repo, std::move(from), _limits.page, _at, *left, _executor,
                        [self = shared_from_this()](Listing<std::pair<std::string, RefSlot>> page) {
                          if (!page.finished) return self->fail("the repository's refs could not be read: " + page.why);
                          for (auto& item : page.items) self->_refs.push_back(std::move(item));
                          if (self->_refs.size() > self->_limits.max_refs)
                            return self->fail("the repository has more than " + std::to_string(self->_limits.max_refs) + " refs");
                          if (!page.complete) return self->read_refs(page.next);
                          self->read_packs(std::nullopt);
                        });
  }

  void read_packs(std::optional<std::string> from) {
    const auto left = remaining();
    if (!left) return fail("loading the repository: past its deadline");
    _repositories->packs(_repo, std::move(from), _limits.page, _at, *left, _executor, [self = shared_from_this()](Listing<std::pair<PackId, PackSlot>> page) {
      if (!page.finished) return self->fail("the repository's packs could not be read: " + page.why);
      for (const auto& [id, slot] : page.items)
        if (present(slot)) self->_pack_order.emplace_back(newest_present(slot), id);
      if (!page.complete) return self->read_packs(page.next);
      self->read_midx();
    });
  }

  void read_midx() {
    const auto left = remaining();
    if (!left) return fail("loading the repository: past its deadline");
    _repositories->multi_pack_index(_repo, _at, *left, _executor, [self = shared_from_this()](Found<MidxSlot> found) {
      if (!found.finished) return self->fail("the repository's multi-pack index could not be read: " + found.why);
      std::sort(self->_pack_order.begin(), self->_pack_order.end(),
                [](const auto& a, const auto& b) { return std::tie(a.first, a.second) > std::tie(b.first, b.second); });
      for (const auto& [stamp, id] : self->_pack_order) self->_wanted.emplace_back(id, false);
      if (found.value)
        for (const auto& id : values(*found.value)) self->_wanted.emplace_back(id, true);
      self->_pack_indexes.resize(self->_pack_order.size());
      self->read_reach();
    });
  }

  // Not reading it leaves the walk without it, never the load unfinished.
  void read_reach() {
    const auto left = remaining();
    if (!left) return fail("loading the repository: past its deadline");
    _repositories->reach_index(_repo, _at, *left, _executor, [self = shared_from_this()](Found<ReachSlot> found) {
      if (!found.finished) {
        self->_reach_why = "the reachability index's register could not be read: " + found.why;
      } else if (found.value) {
        for (const auto& value : values(*found.value)) self->_reach_ids.push_back(value.index);
      }
      self->load_indexes();
    });
  }

  // Starts loads until indexes_in_flight are under way or none is left.
  void load_indexes() {
    if (_wanted.empty()) return bind_reach(0);
    dannan::contract::Lock lock(_mutex);
    while (_failed.empty() && _next < _wanted.size() && _next - _loaded < _limits.indexes_in_flight) {
      const size_t at = _next++;
      const bool multi = _wanted[at].second;
      auto left = remaining();
      if (!left && !multi) {
        --_next;
        _failed = "loading the repository's indexes: past its deadline";
        break;
      }
      // Out of time, a multi-pack index is still asked for, for a moment: it
      // comes from the cache or is skipped, never failing the load.
      if (multi) left = std::min(left.value_or(std::chrono::milliseconds(1)), _limits.multi_load);
      _packs->index(_wanted[at].first, *left, _executor, [self = shared_from_this(), at](IndexRead got) { self->loaded(at, std::move(got)); });
    }
    if (!_failed.empty() && _next == _loaded) fail(_failed);
  }

  void loaded(size_t at, IndexRead got) {
    bool all = false;
    bool ended_failing = false;
    std::string failed;
    {
      dannan::contract::Lock lock(_mutex);
      ++_loaded;
      const auto& [id, multi] = _wanted[at];
      if (_failed.empty()) {
        std::string why;
        if (!got.finished) {
          why = got.why;
        } else if (got.index->multi() != multi) {
          why = "the index " + dagda::store::to_string(id) + (multi ? " is not a multi-pack index" : " is a multi-pack index, named as a pack");
        } else if (got.index->format() != _meta.format) {
          why = "the index " + dagda::store::to_string(id) + " is of another object format than the repository";
        }
        const bool gone = !got.finished && is_lost(got.answer);
        if (!why.empty() && !multi && gone) {
          _lost_why.emplace(at, std::move(why));
        } else if (!why.empty()) {
          // The packs' own indexes say all a multi-pack index does.
          if (multi && !got.finished && got.answer != ObjectAnswer::found && !gone) _multis_unread = why;
          (multi ? _multi_why : _failed) = std::move(why);
        } else if (multi) {
          _multi_by_name[name_of(id)] = got.index;
          _multi_indexes.push_back(std::move(got.index));
        } else {
          _pack_indexes[at] = std::move(got.index);
        }
      }
      all = _loaded == _wanted.size();
      ended_failing = !_failed.empty() && _loaded == _next;
      if (ended_failing) failed = _failed;
    }
    if (ended_failing) return fail(std::move(failed));
    if (all) {
      leave_out_lost();
      return bind_reach(0);
    }
    load_indexes();
  }

  // Every index has been answered: the lost packs leave the order, and the
  // multi-pack indexes that name one are not used.
  void leave_out_lost() {
    if (_lost_why.empty()) return;
    std::vector<std::pair<int64_t, PackId>> order;
    std::vector<std::shared_ptr<const git::PackIndex>> indexes;
    std::set<git::PackName> names;
    for (size_t i = 0; i < _pack_order.size(); ++i) {
      const auto lost = _lost_why.find(i);
      if (lost == _lost_why.end()) {
        order.push_back(_pack_order[i]);
        indexes.push_back(std::move(_pack_indexes[i]));
      } else {
        names.insert(name_of(_pack_order[i].second));
        _lost.push_back({_pack_order[i].second, std::move(lost->second)});
      }
    }
    _pack_order = std::move(order);
    _pack_indexes = std::move(indexes);
    const auto names_lost = [&names](const git::PackIndex& multi) {
      return std::any_of(multi.pack_names().begin(), multi.pack_names().end(), [&names](const auto& name) { return names.contains(name); });
    };
    if (std::erase_if(_multi_indexes, [&](const auto& multi) { return names_lost(*multi); }) == 0) return;
    std::erase_if(_multi_by_name, [&](const auto& entry) { return names_lost(*entry.second); });
    _multi_why = "it names a lost pack";
  }

  // Candidate `at` and on, one at a time: the first usable is the reach.
  void bind_reach(size_t at) {
    if (at >= _reach_ids.size() || at >= _limits.reach_candidates) {
      if (at < _reach_ids.size() && _reach_why.empty()) _reach_why = "no reachability index among the first " + std::to_string(at) + " could be used";
      return made();
    }
    if (_multi_by_name.empty()) {
      _reach_why = _multi_why.empty() ? "the reachability index is built with a multi-pack index the repository does not name"
                                      : "the reachability index is built with a multi-pack index that could not be used: " + _multi_why;
      return made();
    }
    const auto left = remaining();
    if (!left) {
      _reach_why = "the reachability index: past the load's deadline";
      return made();
    }
    _packs->reach(_reach_ids[at], _multi_by_name, std::min(*left, _limits.reach_load), _executor, [self = shared_from_this(), at](ReachRead got) {
      if (!got.finished) {
        self->_reach_why = got.why;
        return self->bind_reach(at + 1);
      }
      const auto& midx = *self->_multi_by_name.at(got.view->midx());
      std::set<git::PackName> present;
      for (const auto& [stamp, id] : self->_pack_order) present.insert(name_of(id));
      for (const auto& name : midx.pack_names())
        if (!present.contains(name)) {
          self->_reach_why = "the reachability index " + dagda::store::to_string(self->_reach_ids[at]) + " covers a pack no longer present";
          return self->bind_reach(at + 1);
        }
      self->_reach = std::move(got.view);
      self->_reach_why.clear();
      self->_reach_covers_all = midx.pack_names().size() == present.size();
      self->made();
    });
  }

  void made() {
    std::vector<git::PackName> names;
    for (const auto& [stamp, id] : _pack_order) names.push_back(name_of(id));
    try {
      SnapshotLoaded out;
      out.finished = true;
      out.snapshot =
          std::make_shared<const Snapshot>(_repo, _at, _meta, std::move(_refs), std::move(_pack_indexes), std::move(names), std::move(_multi_indexes),
                                           std::move(_reach), std::move(_reach_why), _reach_covers_all, std::move(_multis_unread), std::move(_lost));
      end(std::move(out));
    } catch (const std::invalid_argument& error) {
      fail(std::string("the repository's indexes do not agree: ") + error.what());
    }
  }

  const std::shared_ptr<const Repositories> _repositories;
  const std::shared_ptr<PackStore> _packs;
  const RepoId _repo;
  // The pack store's time source: the load's deadline is measured as its
  // reads' are.
  const dannan::contract::TimeSource& _time;
  const dannan::contract::TimePoint _until;
  const boost::asio::any_io_executor _executor;
  std::function<void(SnapshotLoaded)> _done;
  const SnapshotLimits _limits;

  // Each step runs after the last has completed: no lock until the indexes.
  bool _caught_up = false;
  // The peers' heads have been taken once: never twice in one load.
  bool _converged = false;
  dagda::heads::HeadIdentity _at;
  Meta _meta;
  std::vector<std::pair<std::string, RefSlot>> _refs;
  std::vector<std::pair<int64_t, PackId>> _pack_order;

  // The packs' indexes, then the multi-pack indexes: id, and whether multi.
  // Whole before the first is loaded.
  std::vector<std::pair<PackId, bool>> _wanted;

  dannan::contract::Mutex _mutex;
  size_t _next DANNAN_GUARDED_BY(_mutex) = 0;
  size_t _loaded DANNAN_GUARDED_BY(_mutex) = 0;
  std::string _failed DANNAN_GUARDED_BY(_mutex);
  // Written under the lock while the indexes load; only the steps before the
  // first and after the last touch them without it.
  // Why a multi-pack index was skipped, the last of them.
  std::string _multi_why;
  std::string _multis_unread;
  // Why each lost pack's index was not read, by its place in _pack_order.
  std::map<size_t, std::string> _lost_why;
  std::vector<std::shared_ptr<const git::PackIndex>> _pack_indexes;
  std::vector<std::shared_ptr<const git::PackIndex>> _multi_indexes;
  // Once every index is loaded, no lock: the reachability index's steps.
  std::vector<LostPack> _lost;
  PackStore::Multis _multi_by_name;
  std::vector<PackId> _reach_ids;
  std::shared_ptr<const ReachView> _reach;
  std::string _reach_why;
  bool _reach_covers_all = false;
};

}  // namespace

Snapshot::Snapshot(RepoId repo_, dagda::heads::HeadIdentity at_, Meta meta_, std::vector<std::pair<std::string, RefSlot>> refs_,
                   std::vector<std::shared_ptr<const git::PackIndex>> pack_indexes, std::vector<git::PackName> pack_names,
                   std::vector<std::shared_ptr<const git::PackIndex>> multi_indexes, std::shared_ptr<const ReachView> reach_, std::string reach_why_,
                   bool reach_covers_all_, std::string multis_unread_, std::vector<LostPack> lost_)
    : repo(repo_),
      at(at_),
      meta(std::move(meta_)),
      refs(std::move(refs_)),
      lost(std::move(lost_)),
      multis_unread(std::move(multis_unread_)),
      reach(std::move(reach_)),
      reach_why(std::move(reach_why_)),
      reach_covers_all(reach && reach_covers_all_) {
  if (pack_indexes.size() != pack_names.size()) throw std::invalid_argument("snapshot: packs and indexes of different counts");
  std::vector<git::IndexedPack> indexed;
  for (size_t i = 0; i < pack_names.size(); ++i) {
    if (!pack_indexes[i]) throw std::invalid_argument("snapshot: a pack without its index");
    packs.push_back({pack_names[i], pack_indexes[i].get()});
    _by_name[pack_names[i]] = pack_indexes[i].get();
    _held.push_back(std::move(pack_indexes[i]));
  }
  for (auto& multi : multi_indexes) {
    multis.push_back(multi.get());
    _held.push_back(std::move(multi));
  }
  _locator = std::make_unique<Locator>(meta.format, pack_names, multis, packs);
}

const git::PackBytes& Snapshot::bytes_of(const git::PackName& pack) const { return _by_name.at(pack)->pack_bytes(); }

std::string Snapshot::lost_text() const {
  if (lost.empty()) return {};
  std::string out = lost.size() == 1 ? "the repository has lost pack " : "the repository has lost packs ";
  for (size_t i = 0; i < std::min(lost.size(), lost_named); ++i) out += (i ? ", " : "") + dagda::store::to_string(lost[i].id);
  if (lost.size() > lost_named) out += " and " + std::to_string(lost.size() - lost_named) + " more";
  return out;
}

std::optional<git::ObjectId> Snapshot::resolve(const std::string& name) const {
  for (const auto& entry : advertised_refs(meta, refs))
    if (entry.name == name) return entry.id;
  return std::nullopt;
}

std::vector<git::ObjectId> Snapshot::advertised() const {
  std::vector<git::ObjectId> out;
  for (const auto& entry : advertised_refs(meta, refs))
    if (entry.id) out.push_back(*entry.id);
  return out;
}

std::vector<git::ObjectId> Snapshot::tags() const {
  std::vector<git::ObjectId> out;
  for (const auto& entry : advertised_refs(meta, refs))
    if (entry.id && entry.name.starts_with("refs/tags/")) out.push_back(*entry.id);
  return out;
}

void load_snapshot(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs, const RepoId& repo, bool fresh,
                   std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(SnapshotLoaded)> done, SnapshotLimits limits) {
  if (deadline.count() <= 0) throw std::invalid_argument("snapshot: a deadline that is not positive");
  if (limits.page == 0 || limits.indexes_in_flight == 0) throw std::invalid_argument("snapshot: a page or flight of none");
  if (!packs) throw std::invalid_argument("snapshot: no pack store");
  if (limits.reach_load.count() <= 0) throw std::invalid_argument("snapshot: a reachability index wait that is not positive");
  auto loader = std::make_shared<Loader>(std::move(repositories), std::move(packs), repo, deadline, std::move(executor), std::move(done), limits);
  loader->start(fresh);
}

}  // namespace ilmarinen::repo
