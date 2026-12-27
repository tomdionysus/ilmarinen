//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A repository at one head of its shard (design, sections 4.1 and 4.5): its
// meta, its refs, the packs its record names with their indexes, and the
// multi-pack indexes, all read at the head the meta was read at, so an
// advertisement and the fetch after it see one state. What a fetch, ls-refs
// or a push's checks read objects through.
//
// Loading asks first, when told, whether this node is caught up with the
// peers it hears in the repository's shard (Dagda's fresh query), bounded by
// `catch_up`: caught up, it reads at the head the answer covered; behind a
// peer it hears, it takes the peers' heads first (a converged read, bounded
// the same); alone, unheard or out of time, it reads its own current view.
// No node is special, and none refuses for being alone (design 4.5). Then
// the meta, every page of refs and packs,
// and the multi-pack index, at one head; then each pack's own index and each
// multi-pack index through the pack store's bounded cache, at most
// `indexes_in_flight` at once. Every pack's own index is held, since the
// object reader maps an entry's length from it (repo/object_reader.h). A
// multi-pack index is only made from those, so one that cannot be read within
// `multi_load`, or is of the wrong kind or format, is left out and the load
// goes on. The next build makes it again (repo/maintenance.h), unless it was
// only out of reach or not read in time: `multis_unread` then says so, since
// it stands and is read once its holder is back.
//
// A pack whose own index is lost (repo/control_reads.h, is_lost: the store
// says it is gone, or is not there) does not take the others with it: it is
// left out of `packs` and named in `lost`, the record keeping it, and the load
// goes on. A multi-pack index that names a lost pack is left out too, since the
// Locator never searches a covered pack by its own index and an object also
// held by a present pack would be missed. A pack only out of reach still ends
// the load unfinished: it may be back at the next.
//
// Packs are ordered newest first, by the stamp of the newest write that
// names each present, then by id, as the Locator searches them.
//
// The reachability index (design 4.5) is read at the same head: its
// candidates in the cluster's order, at most `reach_candidates`, the first
// that loads, binds to a multi-pack index the snapshot holds and covers only
// present packs is the snapshot's `reach`. The index only speeds the walk,
// so one that cannot be read, is refused or covers a pack no longer present
// leaves `reach` empty, `reach_why` saying why, and the load goes on. One
// that is used but does not cover a pack pushed since leaves the snapshot's
// indexes behind its packs, as having none does.
//
// Contract: as Repositories' and PackStore's calls, completing on the
// caller's executor exactly once, never inline, by the deadline. A
// repository that is not there is a finished load with no snapshot. A
// repository past the bounds, a pack's own index of the wrong kind or format,
// or any other read that could not happen (a lost pack's apart), is unfinished,
// saying why. Thread-safe; a
// Snapshot is immutable once made.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/locator.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/reach_view.h"
#include "ilmarinen/repo/records.h"
#include "ilmarinen/repo/repositories.h"

namespace ilmarinen::repo {

struct SnapshotLimits {
  // Refs one repository may hold before a load refuses it. Packs have no
  // count bound: git bounds none, and nothing here is sized by one.
  size_t max_refs = size_t{1} << 20;
  // Entries read per page of refs or packs.
  size_t page = 1024;
  size_t indexes_in_flight = 8;
  // How long the caught-up question, and the catch-up after it, may each take.
  std::chrono::milliseconds catch_up{5000};
  // How long reading each multi-pack index may take: past it the load goes on
  // without it.
  std::chrono::milliseconds multi_load{10000};
  // Reachability index candidates tried, at most, and how long reading each
  // may take: past it the walk runs without the index, and the read, going
  // on, fills the pack store's cache for the next load.
  size_t reach_candidates = 4;
  std::chrono::milliseconds reach_load{10000};
};

// A pack the record names whose own index the store no longer holds.
struct LostPack {
  PackId id;
  std::string why;
};

class Snapshot {
 public:
  RepoId repo;
  dagda::heads::HeadIdentity at;
  // The meta's first value in the cluster's order.
  Meta meta;
  // By full name, in name order, deleted refs included (advertisement.h
  // leaves them out).
  std::vector<std::pair<std::string, RefSlot>> refs;
  // The present packs, newest first, each with its own index, the lost apart.
  std::vector<git::IndexedPack> packs;
  // The packs the record names that are lost, newest first.
  std::vector<LostPack> lost;
  // The multi-pack indexes the record names, those that could be used.
  std::vector<const git::PackIndex*> multis;
  // Why a multi-pack index the record names was not read, when it is not known
  // to be lost: the last of them.
  std::string multis_unread;
  // The reachability index, bound to one of `multis`, every pack it covers
  // present; none when the record names none or none could be used.
  std::shared_ptr<const ReachView> reach;
  // Why none was used, when the record names one.
  std::string reach_why;
  // Whether `reach`'s multi-pack index names every present pack.
  bool reach_covers_all = false;

  // Whether the indexes are behind the packs: packs are present and no
  // usable reachability index covers them all. A fetch that finds them so
  // asks for their build (repo/maintenance.h).
  bool indexes_behind() const noexcept { return !packs.empty() && !reach_covers_all; }

  // `lost` in words, for the message of work that ended for want of an object:
  // the first few by id and how many more; empty when none is lost.
  std::string lost_text() const;

  const Locator& locator() const { return *_locator; }
  // Where a pack's bytes are, from its index. Throws std::out_of_range for a
  // pack not among `packs`.
  const git::PackBytes& bytes_of(const git::PackName& pack) const;
  // The id a ref resolves to: its first candidate's value, none for a ref not
  // there or deleted.
  std::optional<git::ObjectId> resolve(const std::string& name) const;
  // Every advertised ref's id and the ids of the refs under refs/tags/, as
  // the fetch commands take them.
  std::vector<git::ObjectId> advertised() const;
  std::vector<git::ObjectId> tags() const;

  // Made by load_snapshot once its indexes are held.
  Snapshot(RepoId repo, dagda::heads::HeadIdentity at, Meta meta, std::vector<std::pair<std::string, RefSlot>> refs,
           std::vector<std::shared_ptr<const git::PackIndex>> pack_indexes, std::vector<git::PackName> pack_names,
           std::vector<std::shared_ptr<const git::PackIndex>> multi_indexes, std::shared_ptr<const ReachView> reach = nullptr, std::string reach_why = {},
           bool reach_covers_all = false, std::string multis_unread = {}, std::vector<LostPack> lost = {});
  Snapshot(const Snapshot&) = delete;
  Snapshot& operator=(const Snapshot&) = delete;

 private:
  std::vector<std::shared_ptr<const git::PackIndex>> _held;
  std::map<git::PackName, const git::PackIndex*> _by_name;
  std::unique_ptr<Locator> _locator;
};

struct SnapshotLoaded {
  bool finished = false;
  // Read at a head the fresh caught-up answer said covers every peer heard;
  // false when the node read its own view (alone, unheard or out of time).
  bool caught_up = false;
  // None for a repository that is not there.
  std::shared_ptr<const Snapshot> snapshot;
  std::string why;
};

// Loads `repo` at this node's current head of its shard, first asking whether
// the node is caught up when `fresh`.
void load_snapshot(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs, const RepoId& repo, bool fresh,
                   std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(SnapshotLoaded)> done,
                   SnapshotLimits limits = {});

}  // namespace ilmarinen::repo
