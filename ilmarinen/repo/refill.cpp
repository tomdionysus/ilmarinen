//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/refill.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <iterator>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

#include "ilmarinen/repo/lfs_store.h"

namespace ilmarinen::repo {

using dagda::store::ObjectId;

ShardData shard_data(const dagda::heads::Tree<Entry>& tree, const ShardHead& head, const dagda::heads::TreeNodeStore& nodes,
                     const dagda::heads::TreePause& pause) {
  if (!head.root) return {};
  std::set<PackId> packs;
  std::set<ObjectId> pieces;
  std::vector<LfsValue> manifests;
  tree.walk(
      *head.root, nodes,
      [&](const std::string& key, const Entry& entry) {
        if (const auto* pack = std::get_if<PackSlot>(&entry.slot)) {
          const auto id = pack_of_key(key);
          if (!id) throw MalformedEntry("a pack under a key that names none");
          if (present(*pack)) packs.insert(*id);
        } else if (const auto* lfs = std::get_if<LfsSlot>(&entry.slot)) {
          for (const auto& candidate : lfs->candidates) {
            if (candidate.value == deleted_lfs()) continue;
            for (const auto& piece : candidate.value.pieces) pieces.insert(object_of(piece));
            if (candidate.value.manifest) manifests.push_back(candidate.value);
          }
        }
      },
      pause);
  return {{packs.begin(), packs.end()}, {pieces.begin(), pieces.end()}, std::move(manifests)};
}

// One run: the walk, then the CONTROL objects, the packs' indexes read for
// their pieces, then the DATA objects. One step is under way at a time, each
// starting the next, so the run's state needs no lock.
struct Refill::Run : std::enable_shared_from_this<Refill::Run> {
  std::shared_ptr<const Refill> refill;
  dagda::heads::SpaceId space;
  dannan::contract::TimePoint end;
  boost::asio::any_io_executor strand;
  boost::asio::any_io_executor caller;
  Done done;

  RefillReport out;
  std::vector<ObjectId> control;
  std::vector<PackId> packs;
  // How many of `packs` have had their indexes read, or tried.
  size_t listed = 0;
  std::vector<LfsValue> manifests;
  // How many of `manifests` have had their name lists read, or tried, and
  // how many names of the one being read.
  size_t lists_read = 0;
  uint64_t names_read = 0;
  std::set<ObjectId> pieces;

  // What is left of the deadline; none once it has passed or stop() was called.
  std::optional<std::chrono::milliseconds> remaining() const {
    if (refill->_stopping) return std::nullopt;
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - refill->_time.now());
    if (left.count() <= 0) return std::nullopt;
    return left;
  }

  void finish(bool finished, std::string why = {}) {
    out.finished = finished;
    if (!why.empty()) out.why = std::move(why);
    out.named = control.size() + pieces.size();
    out.unvisited = out.named - out.held - out.fetched - out.missing.size();
    out.unlisted.insert(out.unlisted.end(), packs.begin() + static_cast<std::ptrdiff_t>(listed), packs.end());
    out.unread += manifests.size() - lists_read;
    boost::asio::post(caller, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
  }

  // Why remaining() gave none.
  std::string ended(const std::string& doing) const { return (refill->_stopping ? "the node is stopping, " : "the deadline passed ") + doing; }

  // The first failure is the one `why` gives.
  void failed(const ObjectId& id, const std::string& why) {
    if (out.why.empty()) out.why = dagda::store::to_string(id) + ": " + why;
  }

  void walk() {
    const auto in_time = [this] {
      if (!remaining()) throw std::runtime_error(ended("reading the space's tree"));
    };
    try {
      in_time();
      auto* held = refill->_spaces.find(space);
      if (!held) return finish(false, "the space is not open here");
      const auto current = held->current();
      const auto view = current ? *current : held->local();
      out.at = {view.generation, view.hash};
      const auto nodes = held->reader();
      std::set<ObjectId> named;
      if (std::find(refill->_shards.begin(), refill->_shards.end(), space) != refill->_shards.end()) {
        const auto& head = ShardOwner::head_of(view.state);
        for (const auto& [dot, ids] : shard_names(refill->_owner->tree(), head, *nodes, in_time)) named.insert(ids.begin(), ids.end());
        auto data = shard_data(refill->_owner->tree(), head, *nodes, in_time);
        packs = std::move(data.packs);
        pieces.insert(data.lfs_pieces.begin(), data.lfs_pieces.end());
        manifests = std::move(data.manifests);
      } else if (held->spec().tree) {
        std::vector<ObjectId> read;
        if (const auto root = held->fields(view).root) held->spec().tree->collect_nodes(*root, *nodes, read, in_time);
        named.insert(read.begin(), read.end());
      }
      control.assign(named.begin(), named.end());
    } catch (const std::exception& error) {
      return finish(false, error.what());
    }
    bring_control(0);
  }

  void bring_control(size_t next) {
    if (next == control.size()) return list();
    boost::asio::post(refill->_blocking, [self = shared_from_this(), next] {
      if (self->bring(self->control[next], StoreClass::control)) self->bring_control(next + 1);
    });
  }

  // The pieces each pack's index lists, one index at a time.
  void list() {
    if (listed == packs.size()) return name();
    const auto left = remaining();
    if (!left) return finish(false, ended("reading the packs' indexes"));
    refill->_packs->index(packs[listed], *left, strand, [self = shared_from_this()](IndexRead read) {
      const auto& pack = self->packs[self->listed++];
      if (read.finished) {
        for (const auto& piece : read.index->pack_bytes().pieces) self->pieces.insert(object_of(piece));
      } else {
        self->out.unlisted.push_back(pack);
        self->failed(pack, read.why);
      }
      self->list();
    });
  }

  // The data pieces each LFS manifest's name list names, a run of names at
  // a time, one list at a time.
  void name() {
    if (lists_read == manifests.size()) return bring_data(pieces.begin());
    const auto& value = manifests[lists_read];
    const uint64_t count = data_pieces(value);
    if (names_read == count) {
      ++lists_read;
      names_read = 0;
      return name();
    }
    const auto left = remaining();
    if (!left) return finish(false, ended("reading the LFS objects' name lists"));
    const uint64_t run = std::min<uint64_t>(count - names_read, lfs_pieces_max);
    lfs_names(refill->_packs, value, names_read, run, *left, strand, [self = shared_from_this(), run](LfsNames got) {
      if (got.finished) {
        for (const auto& piece : got.names) self->pieces.insert(object_of(piece));
        self->names_read += run;
      } else {
        const auto& list = self->manifests[self->lists_read];
        self->failed(list.pieces.empty() ? ObjectId{} : object_of(list.pieces.front()), got.why);
        ++self->out.unread;
        ++self->lists_read;
        self->names_read = 0;
      }
      self->name();
    });
  }

  void bring_data(std::set<ObjectId>::const_iterator next) {
    if (next == pieces.end()) return finish(true);
    boost::asio::post(refill->_blocking, [self = shared_from_this(), next] {
      if (self->bring(*next, StoreClass::data)) self->bring_data(std::next(next));
    });
  }

  // One object made local; false when the deadline had passed and ended the run.
  bool bring(const ObjectId& id, StoreClass type) {
    if (!remaining()) {
      finish(false, ended("fetching the objects"));
      return false;
    }
    const auto& store = type == StoreClass::control ? refill->_control : refill->_data;
    try {
      if (store.has(id)) {
        ++out.held;
        return true;
      }
      (void)store.ensure(id);
      if (store.has(id)) {
        ++out.fetched;
        return true;
      }
      failed(id, "no node could supply it");
    } catch (const std::exception& error) {
      failed(id, error.what());
    }
    out.missing.push_back({id, type});
    return true;
  }
};

Refill::Refill(dagda::heads::Spaces& spaces, std::shared_ptr<const ShardOwner> owner, std::vector<dagda::heads::SpaceId> shards,
               std::shared_ptr<PackStore> packs, LocalStore control, LocalStore data, const dannan::contract::TimeSource& time,
               boost::asio::any_io_executor blocking)
    : _spaces(spaces),
      _owner(std::move(owner)),
      _shards(std::move(shards)),
      _packs(std::move(packs)),
      _control(std::move(control)),
      _data(std::move(data)),
      _time(time),
      _blocking(std::move(blocking)) {
  if (!_owner || !_packs || !_control.has || !_control.ensure || !_data.has || !_data.ensure)
    throw std::invalid_argument("a refill needs the shards' owner, the pack store and this node's two stores");
}

void Refill::fill(const dagda::heads::SpaceId& space, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, Done done) const {
  auto run = std::make_shared<Run>();
  run->refill = shared_from_this();
  run->space = space;
  run->end = _time.now() + deadline;
  run->strand = boost::asio::make_strand(executor);
  run->caller = std::move(executor);
  run->done = std::move(done);
  boost::asio::post(_blocking, [run] { run->walk(); });
}

}  // namespace ilmarinen::repo
