//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A repository's indexes brought up to its packs after a push (design,
// section 4.5, "The reachability index"): the multi-pack index and the
// reachability index over every present pack, built under the repository's
// lease (Dagda's leases, scope `ilmarinen`, name `repo/<id>/maint`) and
// named in one commit.
//
// The node that took a push asks for the lease. Held elsewhere, it leaves the
// work to the holder; a claim lost to a record this node had not yet heard
// is read by what stands: another's claim is held elsewhere, a release is
// asked for again. Holding it, it loads the repository fresh (the bounded
// caught-up question, as a fetch does) and, when a build is due
// (`Snapshot::build_due`: none is usable, or the packs it leaves out are more
// than `IndexRule` allows), writes a multi-pack
// index over them, builds the reachability index from every ref's tip by
// reading the stored packs (repo/reach_command.h), writes it, and, if the
// lease still stands, commits both. Each index it writes, a rolled pack's
// too, is held by a majority of the agreed roster before a commit names it:
// a node cut off from the others names nothing and loses nothing, and the
// next push or fetch asks again. It loads again after its commit and
// builds again while one is due, at most `rounds` builds, and
// takes the lease at most `rounds` times. It
// then releases the lease and loads once more: a pack whose push found the
// lease held while this node held it is built for here, by taking the lease
// again, within the same `rounds`. So the last push of a burst is indexed by
// whichever node held the lease when it landed, every push heard (design
// 4.5).
//
// At its first load under the lease, a call also repacks, once
// (TODO/2026-12-13-repack.md): past `repack.auto_packs` packs, the ones
// `geometric_roll_up` finds out of progression, smallest first up to
// `repack.max_bytes` and 2^32 - 1 entries (the rest left to the next call),
// are copied oldest first into one spool file under `repack.spool` (one
// header, each source's bytes whole, the checksum over all), written as
// pieces, indexed from the sources' indexes (repo/repack.h), and, if the lease
// still stands, named with every source withdrawn in one atomic commit; the
// build then covers the new set. A spool directory short of the copy and
// `repack.spool_reserve` skips the repack with a log line, and the build goes
// on. A repack spool a stopped node left behind is removed before this
// node's first run.
//
// This is speculative work (docs/principles-and-laws.md, "The classes of
// work"): nobody waits for it, and law 2 says it may not delay a client. It
// runs on a strand of `blocking`, never the io threads the clients are
// served on. When a repository is maintained, and again after a run that
// ended short, is repo/maintenance_schedule.h's: owed() says from the
// repository's own records whether anything is, by the rule a run builds by; a
// fetch asks by it too, both reading maintenance.index.* as the cluster's settings now are. Until the index is built a
// fetch walks without it; the index only speeds the walk.
//
// Contract. maintain() and owed() complete on the caller's executor exactly
// once, never inline; each step they take has its deadline (`lease`, `load`,
// `build`). Thread-safe; kept alive by the work it starts.
//
// A run counts as work on `blocking` until it has ended, so a pool joined
// after stop() is joined with no run left on it. After stop() a run waits for
// what the store still owes it at most `stop`, for a stop never waits out a
// peer (law 4), and ends short. An answer later than that starts nothing, but
// is still posted: the pool must outlive the store's own stop.

#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/strand.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

#include "dagda/context.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/status/log.h"
#include "ilmarinen/directory/cluster_settings.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/reach_command.h"
#include "ilmarinen/repo/records.h"
#include "ilmarinen/repo/repack.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/repo/snapshot.h"
#include "ilmarinen/repo/spool.h"

namespace ilmarinen::repo {

inline constexpr const char* maintenance_scope = "ilmarinen";

// The lease a repository's maintenance runs under: `repo/<id>/maint`.
std::string maintenance_lease(const RepoId& repo);

// The geometric repack (TODO/2026-12-13-repack.md, "Settings and limits"),
// each beside git's equivalent.
struct RepackOptions {
  // git's `repack --geometric=2`, as `git maintenance` runs it. At least 2.
  uint32_t geometric_factor = default_geometric_factor;
  // git's gc.autoPackLimit: a run repacks only past this many packs.
  size_t auto_packs = 50;
  // git's pack.packSizeLimit, unlimited by default: the most bytes one run
  // rolls; the rest is rolled by the next.
  std::optional<uint64_t> max_bytes;
  // Free bytes the spool directory keeps beyond a run's copy, a check git
  // lacks: short of it, the run does not repack.
  uint64_t spool_reserve = uint64_t{1} << 30;
  // The spool directory a run copies into.
  std::filesystem::path spool;
  // Nodes that must hold each index a run writes (the rolled pack's, the
  // multi-pack and the reachability index) before the commit names it, a
  // check git lacks: by default a majority of the agreed roster at the
  // run's start, as the commit itself needs; a number here raises that, never
  // lowers it. 0 is refused.
  std::optional<size_t> index_holders;
};

// The nodes a run needs to hold each index it writes: a majority of the
// `members` of the agreed roster, or `asked` where that is more.
size_t repack_index_holders(size_t members, std::optional<size_t> asked);
// The calls to the store a run waits on, each named as it goes out.
enum class MaintenanceStep : uint8_t { acquire, load, build, commit, release };

struct MaintenanceOptions {
  // Acquiring and releasing the lease, each.
  std::chrono::milliseconds lease{30000};
  // Loading the repository, each time.
  std::chrono::milliseconds load{60000};
  // Each step of a build: writing either index, reading the packs, the
  // commit. A bound, not an expectation.
  std::chrono::milliseconds build{std::chrono::hours(1)};
  // How long a run may outlast stop(), by the pack store's time source.
  std::chrono::milliseconds stop{10000};
  // Told each step as it goes out, on `blocking`; empty tells nobody.
  std::function<void(MaintenanceStep)> stepped;
  // Builds, and takings of the lease, at most for one call.
  size_t rounds = 4;
  // The cluster's settings as they now are: what a build may leave out
  // before the next is due (maintenance.index.*), read at each decision.
  directory::CurrentValues settings = directory::default_values();
  ReachCommandLimits reach;
  SnapshotLimits snapshot;
  RepackOptions repack;
};

// What a run's repack left undone.
enum class RepackLeft : uint8_t {
  nothing,
  // Packs past `max_bytes`, or past what one pack may hold.
  remainder,
  // All of it: the spool was short of the copy.
  no_space,
};

// What one call came to.
struct Maintained {
  // It ran to its end: built, already covered, or left to the lease's holder.
  bool finished = false;
  // Builds committed.
  size_t built = 0;
  // Repacks committed.
  size_t repacked = 0;
  // The lease was held by another node when last asked for.
  bool held_elsewhere = false;
  RepackLeft left = RepackLeft::nothing;
  // Why it ended short, or what it left to another node or undone.
  std::string why;
};

// Whether a repository's records say that maintenance is owed: a build of its
// indexes is due, or a repack is.
struct MaintenanceOwed {
  bool finished = false;
  bool owed = false;
  std::string why;
};

struct MaintenanceRun;

class Maintenance : public std::enable_shared_from_this<Maintenance> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  using Done = std::function<void(Maintained)>;
  // How many nodes the agreed roster holds now (Dannan's members()); waits on
  // nothing.
  using Roster = std::function<size_t()>;

  // `context`, `packs`' store and `spool` outlive this; `blocking`'s threads
  // may block. Throws std::invalid_argument for no roster, no rounds,
  // a deadline that is not positive, a geometric factor below 2, or
  // an index no node need hold.
  static std::shared_ptr<Maintenance> make(dagda::Context& context, Roster roster, std::shared_ptr<PackStore> packs, Spool& spool,
                                           boost::asio::any_io_executor blocking, dannan::status::ScopedLogger log, MaintenanceOptions options = {});

  // Brings `repo`'s indexes up to its packs, as the header says.
  void maintain(std::shared_ptr<const Repositories> repositories, const RepoId& repo, boost::asio::any_io_executor executor, Done done);

  // Whether `repo` is owed maintenance, read as this node holds it and with no
  // lease: the tests a run makes. One that is not there is owed nothing.
  void owed(std::shared_ptr<const Repositories> repositories, const RepoId& repo, boost::asio::any_io_executor executor,
            std::function<void(MaintenanceOwed)> done);

  // The node is draining, its store still running: no run makes another
  // call to the store but one, each run holding its lease releases it, within
  // `within`, so that another node may take it at once; then `done`, on
  // `blocking`. A release that fails or times out is logged, and the lease
  // lapses by the absence window. A run in flight ends at its next step,
  // short, "maintenance stopped", its spool removed; a
  // later call ends the same way. Waits on the releases, bounded by `within`.
  void drain(std::chrono::milliseconds within, std::function<void()> done);

  // Before the store under it stops, drained or not (the composition root's
  // order): no run makes another call to the store; a lease still held lapses
  // by the absence window. Waits on nothing.
  void stop();

  Maintenance(dagda::Context& context, Roster roster, std::shared_ptr<PackStore> packs, Spool& spool, boost::asio::any_io_executor blocking,
              dannan::status::ScopedLogger log, MaintenanceOptions options);

 private:
  // Removes leftover repack spools, once, before the first run.
  void sweep();

  dagda::Context& _context;
  const Roster _roster;
  const std::shared_ptr<PackStore> _packs;
  Spool& _spool;
  const boost::asio::any_io_executor _blocking;
  const dannan::status::ScopedLogger _log;
  const MaintenanceOptions _options;
  // The runs started, for drain(); those ended are pruned as each starts.
  std::vector<std::weak_ptr<MaintenanceRun>> _runs DANNAN_GUARDED_BY(_mutex);

  // Asked once, by stop(); every run holds its token.
  std::stop_source _stopping;

  mutable dannan::contract::Mutex _mutex;
  bool _swept DANNAN_GUARDED_BY(_mutex) = false;
};

}  // namespace ilmarinen::repo
