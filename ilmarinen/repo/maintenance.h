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
// lease still stands, commits both. It loads again after its commit and
// builds again while one is due, at most `rounds` builds, and
// takes the lease at most `rounds` times. It
// then releases the lease and loads once more: a pack whose push found the
// lease held while this node held it is built for here, by taking the lease
// again, within the same `rounds`. So the last push of a burst is indexed by
// whichever node held the lease when it landed, every push heard (design
// 4.5).
//
// This is speculative work (docs/principles-and-laws.md, "The classes of
// work"): nobody waits for it, and law 2 says it may not delay a client. It
// runs on a strand of `blocking`, never the io threads the clients are
// served on, one repository at a time on each node; repositories asked for
// meanwhile wait in a set of at most `waiting`, one entry each however often
// they are asked for, and one past it is dropped with a log line, to be
// indexed when next asked for (discipline 5).
//
// A fetch that finds a build due (`due`) asks too, by the same rule, so that
// one that finds none due starts nothing: so a repository stored before its
// first build, or one whose build a lost node never finished, is indexed by
// its next fetch, not left to walk until its next push. A build that fails
// is not retried here: it logs, and the repository is not built again for a
// fetch until a push asks for it (discipline 2: a push or a fetch is the
// trigger, so nothing loops on a timer, and a build that cannot succeed is
// not repeated for every fetch; the repositories so set aside are at most
// `waiting`, the oldest forgotten first). Until the index is built a fetch
// walks without it; the index only speeds the walk.
//
// Contract. maintain() completes on the caller's executor exactly once,
// never inline; each step it takes has its deadline (`lease`, `load`,
// `build`). after_push() returns at once. Thread-safe; kept alive by the
// work it starts.
//
// A run counts as work on `blocking` until it has ended, so a pool joined
// after stop() is joined with no run left on it. stop() starts nothing more;
// the run in progress takes no further step but to release its lease, and
// ends short. It waits for what the store still owes it at most `stop`, for a
// stop never waits out a peer (law 4); the lease then lapses by Dagda's rule.
// An answer later than that starts nothing, but is still posted: the pool
// must outlive the store's own stop.

#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/strand.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

#include "dagda/context.h"
#include "dannan/contract/thread_safety.h"
#include "dannan/status/log.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/reach_command.h"
#include "ilmarinen/repo/records.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/repo/snapshot.h"

namespace ilmarinen::repo {

inline constexpr const char* maintenance_scope = "ilmarinen";

// The lease a repository's maintenance runs under: `repo/<id>/maint`.
std::string maintenance_lease(const RepoId& repo);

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
  // Repositories waiting on this node.
  size_t waiting = 1024;
  // What a build may leave out before the next is due.
  IndexRule index;
  ReachCommandLimits reach;
  SnapshotLimits snapshot;
};

// What one call came to.
struct Maintained {
  // It ran to its end: built, already covered, or left to the lease's holder.
  bool finished = false;
  // Builds committed.
  size_t built = 0;
  // The lease was held by another node when last asked for.
  bool held_elsewhere = false;
  // Why it ended short, or what it left to another node.
  std::string why;
};

class Maintenance : public std::enable_shared_from_this<Maintenance> {
 public:
  static constexpr dannan::sched::ThreadSafety safety = dannan::sched::ThreadSafety::thread_safe;

  using Done = std::function<void(Maintained)>;

  // `context` and `packs`' store outlive this; `blocking`'s threads may
  // block. Throws std::invalid_argument for no rounds, no room to wait, or a
  // deadline that is not positive.
  static std::shared_ptr<Maintenance> make(dagda::Context& context, std::shared_ptr<PackStore> packs, boost::asio::any_io_executor blocking,
                                           dannan::status::ScopedLogger log, MaintenanceOptions options = {});

  // Brings `repo`'s indexes up to its packs, as the header says.
  void maintain(std::shared_ptr<const Repositories> repositories, const RepoId& repo, boost::asio::any_io_executor executor, Done done);

  // Whether a fetch holding `snapshot` is to ask for a build.
  bool due(const Snapshot& snapshot) const;

  // A push to `repo` was committed: its maintenance is run when this node's
  // turn comes, its outcome logged. False when it was dropped, the wait
  // full or this stopped. `done`, when given, is told the outcome on `blocking`.
  bool after_push(std::shared_ptr<const Repositories> repositories, const RepoId& repo, Done done = {});

  // A fetch found a build of `repo`'s indexes due: as after_push, but
  // false, and nothing asked, when a build for a fetch ended short on this
  // node and no push has asked since.
  bool after_fetch(std::shared_ptr<const Repositories> repositories, const RepoId& repo, Done done = {});

  // Starts nothing from here on: what is asked for is refused, what waits is
  // told it ended short, and the runs in progress end, as the header says.
  // Returns at once; join `blocking` to wait for them. Idempotent.
  void stop();

  Maintenance(dagda::Context& context, std::shared_ptr<PackStore> packs, boost::asio::any_io_executor blocking, dannan::status::ScopedLogger log,
              MaintenanceOptions options);

 private:
  struct Queued {
    std::shared_ptr<const Repositories> repositories;
    std::vector<Done> done;
  };
  bool ask(std::shared_ptr<const Repositories> repositories, const RepoId& repo, Done done);
  // Starts the next repository waiting, if none is running.
  void next();

  dagda::Context& _context;
  const std::shared_ptr<PackStore> _packs;
  const boost::asio::any_io_executor _blocking;
  const dannan::status::ScopedLogger _log;
  const MaintenanceOptions _options;

  // Asked once, by stop(); every run holds its token.
  std::stop_source _stopping;

  mutable dannan::contract::Mutex _mutex;
  // In the order asked for; `_queued` holds each once.
  std::deque<RepoId> _order DANNAN_GUARDED_BY(_mutex);
  std::map<RepoId, Queued> _queued DANNAN_GUARDED_BY(_mutex);
  bool _running DANNAN_GUARDED_BY(_mutex) = false;
  // Repositories whose last build ended short, not built again for a fetch
  // until a push asks; the oldest first, at most `waiting`.
  std::deque<RepoId> _short_order DANNAN_GUARDED_BY(_mutex);
  std::set<RepoId> _short DANNAN_GUARDED_BY(_mutex);
};

}  // namespace ilmarinen::repo
