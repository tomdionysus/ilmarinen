//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/copy_census.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

#include "dannan/contract/time_wait.h"
#include "ilmarinen/limit/call_limit.h"
#include "ilmarinen/repo/lfs_store.h"

namespace ilmarinen::repo {

std::string_view kind_name(StoredKind kind) noexcept {
  switch (kind) {
    case StoredKind::pack_index:
      return "pack_index";
    case StoredKind::pack_piece:
      return "pack_piece";
    case StoredKind::multi_pack_index:
      return "multi_pack_index";
    case StoredKind::reach_index:
      return "reach_index";
    case StoredKind::lfs_piece:
      return "lfs_piece";
  }
  return "unknown";
}

bool counted(StoredKind kind) noexcept { return kind == StoredKind::pack_piece || kind == StoredKind::lfs_piece; }

// One census, on a strand of its own: the record listed, the indexes read,
// then the copy counts asked.
struct CopyCensus::Walk : std::enable_shared_from_this<CopyCensus::Walk> {
  std::shared_ptr<const CopyCensus> census;
  RepoId repo;
  // The whole census's, set as it starts.
  std::optional<limit::CallLimit> whole;
  boost::asio::any_io_executor strand;
  boost::asio::any_io_executor caller;
  std::function<void(Census)> done;

  Census out;
  std::set<dagda::store::ObjectId> listed;
  std::optional<dagda::heads::HeadIdentity> at;
  std::vector<PackId> packs;
  // The LFS manifests of the page being walked.
  std::vector<LfsValue> manifests;
  size_t asked = 0;
  size_t answered = 0;
  bool over = false;
  bool ended = false;
  // The deadline's wait: it holds the walk until it fires or the census ends.
  std::shared_ptr<dannan::contract::TimeWait> wait;

  void add(const dagda::store::ObjectId& id, StoredKind kind) {
    if (listed.contains(id)) return;
    if (listed.size() >= census->_limits.max_objects) {
      over = true;
      return;
    }
    listed.insert(id);
    if (!counted(kind)) {
      out.uncounted.push_back({id, kind});
      return;
    }
    StoredCopies copies;
    copies.id = id;
    copies.kind = kind;
    copies.count.id = id;
    out.objects.push_back(std::move(copies));
  }

  void finish(bool finished, std::string why = {}) {
    if (ended) return;
    ended = true;
    if (wait) wait->cancel();
    out.finished = finished;
    out.complete = finished && !over;
    out.why = std::move(why);
    boost::asio::post(caller, [done = std::move(done), out = std::move(out)]() mutable { done(std::move(out)); });
  }

  void list(std::optional<std::string> from) {
    const auto left = whole->left();
    if (!left) return finish(false, "the deadline passed listing the packs");
    census->_repositories->packs(repo, std::move(from), census->_limits.page, at, *left, strand,
                                 [self = shared_from_this()](Listing<std::pair<PackId, PackSlot>> page) {
                                   // Discipline, not a fault's guard: on the one clock, a stage answered
                                   // after the census ended finds `whole` run out at its next step, so no read
                                   // follows. This keeps its answer out of `out`, which has gone to the caller.
                                   if (self->ended) return;
                                   if (!page.finished) return self->finish(false, "the packs could not be listed: " + page.why);
                                   self->at = page.at;
                                   for (const auto& [id, slot] : page.items)
                                     if (present(slot)) {
                                       self->packs.push_back(id);
                                       self->add(id, StoredKind::pack_index);
                                     }
                                   if (!page.complete && page.next) return self->list(page.next);
                                   self->multi();
                                 });
  }

  void multi() {
    const auto left = whole->left();
    if (!left) return finish(false, "the deadline passed reading the multi-pack index");
    census->_repositories->multi_pack_index(repo, at, *left, strand, [self = shared_from_this()](Found<MidxSlot> found) {
      if (self->ended) return;
      if (!found.finished) return self->finish(false, "the multi-pack index could not be read: " + found.why);
      if (found.value)
        for (const auto& candidate : found.value->candidates) self->add(candidate.value, StoredKind::multi_pack_index);
      self->reach();
    });
  }

  void reach() {
    const auto left = whole->left();
    if (!left) return finish(false, "the deadline passed reading the reachability index");
    census->_repositories->reach_index(repo, at, *left, strand, [self = shared_from_this()](Found<ReachSlot> found) {
      if (self->ended) return;
      if (!found.finished) return self->finish(false, "the reachability index could not be read: " + found.why);
      if (found.value)
        for (const auto& candidate : found.value->candidates) self->add(candidate.value.index, StoredKind::reach_index);
      self->load(0);
    });
  }

  // The pieces each pack's index names, one index at a time.
  void load(size_t next) {
    if (over) return ask();
    if (next == packs.size()) return lfs(std::nullopt);
    const auto left = whole->left();
    if (!left) return finish(false, "the deadline passed reading the pack indexes");
    census->_packs->index(packs[next], *left, strand, [self = shared_from_this(), next](IndexRead read) {
      if (self->ended) return;
      if (!read.finished) return self->finish(false, "the pack index " + dagda::store::to_string(self->packs[next]) + " could not be read: " + read.why);
      for (const auto& piece : read.index->pack_bytes().pieces) self->add(object_of(piece), StoredKind::pack_piece);
      self->load(next + 1);
    });
  }

  // The pieces each LFS object's live candidates name, at the packs' head: a
  // candidate written apart on two nodes is still to be held.
  void lfs(std::optional<std::string> from) {
    if (over) return ask();
    const auto left = whole->left();
    if (!left) return finish(false, "the deadline passed listing the LFS objects");
    census->_repositories->lfs_objects(repo, std::move(from), census->_limits.page, at, *left, strand,
                                       [self = shared_from_this()](Listing<std::pair<LfsOid, LfsSlot>> page) {
                                         if (self->ended) return;
                                         if (!page.finished) return self->finish(false, "the LFS objects could not be listed: " + page.why);
                                         for (const auto& [oid, slot] : page.items)
                                           for (const auto& candidate : slot.candidates) {
                                             if (candidate.value == deleted_lfs()) continue;
                                             for (const auto& piece : candidate.value.pieces) self->add(object_of(piece), StoredKind::lfs_piece);
                                             if (candidate.value.manifest) self->manifests.push_back(candidate.value);
                                           }
                                         std::optional<std::string> next;
                                         if (!page.complete && page.next) next = page.next;
                                         self->data(0, 0, std::move(next));
                                       });
  }

  // A page's manifests' data pieces, read from their name lists a run of
  // names at a time, before the next page: what is held is one page's.
  void data(size_t i, uint64_t first, std::optional<std::string> next) {
    if (over || i == manifests.size()) {
      manifests.clear();
      return next ? lfs(std::move(next)) : ask();
    }
    const uint64_t count = data_pieces(manifests[i]);
    if (first == count) return data(i + 1, 0, std::move(next));
    const auto left = whole->left();
    if (!left) return finish(false, "the deadline passed reading the LFS name lists");
    const uint64_t run = std::min<uint64_t>(count - first, lfs_pieces_max);
    lfs_names(census->_packs, manifests[i], first, run, *left, strand,
              [self = shared_from_this(), i, first, run, next = std::move(next)](LfsNames got) mutable {
                if (self->ended) return;
                if (!got.finished) return self->finish(false, "an LFS object's name list could not be read: " + got.why);
                for (const auto& piece : got.names) self->add(object_of(piece), StoredKind::lfs_piece);
                self->data(i, first + run, std::move(next));
              });
  }

  void ask() {
    if (ended) return;
    if (answered == out.objects.size()) return finish(true);
    while (asked < out.objects.size() && asked - answered < census->_limits.in_flight) {
      const auto left = whole->left();
      if (!left) return finish(false, "the deadline passed asking the copy counts");
      const size_t at_index = asked++;
      census->_counter(out.objects[at_index].id, *left, strand, [self = shared_from_this(), at_index](CopyCount count) {
        // The deadline ended the census with this count still being asked: `out` has gone to the caller.
        if (self->ended) return;
        // Answered after the deadline, though before its timer ran: never recorded.
        if (!self->whole->left()) return self->finish(false, "the deadline passed asking the copy counts");
        self->out.objects[at_index].count = std::move(count);
        ++self->answered;
        self->ask();
      });
    }
  }
};

CopyCensus::CopyCensus(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs, CopyCounter counter, CensusLimits limits)
    : _repositories(std::move(repositories)), _packs(std::move(packs)), _counter(std::move(counter)), _limits(limits) {
  if (!_repositories || !_packs || !_counter) throw std::invalid_argument("a copy census needs the repositories, the pack store and a copy counter");
  if (_limits.max_objects == 0 || _limits.in_flight == 0 || _limits.page == 0) throw std::invalid_argument("a copy census's limits are at least 1");
}

// The red's stubs: the paging is not written yet.
std::string to_string(const CensusCursor&) { return {}; }
std::optional<CensusCursor> parse_census_cursor(std::string_view) { return std::nullopt; }
dagda::store::ObjectId identity_of(const LfsValue&) { return {}; }

void CopyCensus::count(const RepoId& repo, const std::optional<CensusCursor>&, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor,
                       std::function<void(Census)> done) const {
  auto walk = std::make_shared<Walk>();
  walk->census = shared_from_this();
  walk->repo = repo;
  walk->whole.emplace(_packs->time(), deadline);
  walk->strand = boost::asio::make_strand(executor);
  walk->caller = std::move(executor);
  walk->done = std::move(done);
  // The deadline ends the census even while nothing answers: a wait on the
  // clock `whole` reads, started on the strand after it, so it fires only
  // once `whole` has run out. Started there because the strand alone touches
  // the walk.
  boost::asio::post(walk->strand, [walk, deadline] {
    const auto& time = walk->census->_packs->time();
    walk->wait = dannan::contract::TimeWait::start(walk->strand, time, time.now() + deadline,
                                                   [walk] { walk->finish(false, "the deadline passed before the census ended"); });
    walk->list(std::nullopt);
  });
}

}  // namespace ilmarinen::repo
