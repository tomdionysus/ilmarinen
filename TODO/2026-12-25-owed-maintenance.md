# Owed maintenance is never lost: design for 0.2.0, accepted, not built

2026-12-25. LDC placed it in 0.2.0 that day (law 2's gap 3): "the queue
re-derived from the repositories at start, or made durable; never only
memory", designed first, each test red first. Every statement about the code
is from reading develop at fb3a947; nothing was run or measured. LDC accepted it the same day, on its summary.

**The design in one line**: the repositories' own records already say what is
owed, so each node reads them at its start, when its queue overflowed, and once
a day, and what it finds behind it maintains. No record changes, no
whole-cluster stop, nothing needed from Dagda or Dannan.

## How it is lost today

Maintenance is asked for by a push (`Maintenance::after_push`) or by a fetch
that finds the indexes behind (`after_fetch`). It is then lost in five ways:

1. 1024 repositories wait already: the ask is dropped (`maintenance.cpp:656`).
2. The node stops: the queue is in memory only.
3. The build fails: a fetch no longer asks on that node, only a push (`:641`).
4. The lease is held elsewhere: the run counts as finished and is left to the
   holder (`held_elsewhere`). If the holder then fails or dies, nobody has it.
5. A repack is owed but the run ends well: the spool was short, or
   `repack.max_bytes` left a remainder. The indexes cover the packs, so no
   fetch asks either.

A repository that is fetched or pushed heals some of these. A quiet one does
not: "not yet" becomes "forever" (discipline 2).

## What is owed, read from the records

A repository is owed maintenance when either holds:

- **Its indexes are behind**: it has a present pack that no named multi-pack
  index names, or no reachability index is named. This is `covered()`, which
  the run already uses.
- **A repack is due**: more than `auto_packs` packs, and `geometric_roll_up`
  chooses some. This too is the run's own test.

Both tests move into one function that the walk and the run share, so they
cannot disagree.

A separate durable queue is refused: it would be a second record of what the
packs and indexes already say, one more write on every push, and able to be
wrong (discipline 1).

## The walk

`Maintenance::start(repositories)` begins it once the node has its peers' heads,
where the directory's index walk begins (`node/caught_up_gate.h`).

- It pages through `Directory::repos` and tests each repository. One page is
  held at a time, so its memory does not grow with the forge.
- It takes turns with the queue: one repository asked for, then one from the
  walk. Neither starves the other, and still one run at a time on a node (gaps
  1 and 2 change that, with Dannan's shares).
- Each node starts at its own node id's place in the id order and wraps round,
  so nodes started together do not all contend for the same leases. No node has
  a role in this.
- A page that cannot be read is tried again after a wait that doubles from 1 s
  to 60 s, from that page, as the index walk does.

It runs:

- **at start**: covers 2, and what other nodes lost;
- **after an overflow**, once the queue has drained: covers 1. The ask past
  1024 sets a flag instead of being dropped, as `Purge` does;
- **a day after the last walk ended**: covers a node that died with work owed,
  which no other node was told of, and every failure below. git's own
  scheduled maintenance has a daily run. I found no event in Dannan's headers
  for a member that left; with one, a walk could follow it at once.

## A run that ends short

- **It failed**: tried again after 1 minute, doubling, 5 tries in all. Then it
  is parked: the log and the node's status name it with its reason, and the
  next daily walk tries it again. git waits the same day after a failed
  automatic gc (`gc.logExpiry`). A push asks at once, as now; a fetch does not
  jump the wait.
- **The lease is held elsewhere**: not finished. It is tested again after the
  same waits, and is done only when the records show it covered.
- **A repack is still due**: a remainder goes to the back of the queue; a spool
  too short counts as a failure. A remainder is asked for again only if the run
  rolled something, so a `max_bytes` too small for any roll cannot loop.

Waiting and parked repositories are held in memory, at most 1024 of each. Past
that the overflow flag is set, and the daily walk finds the rest. An overflow of
parked ones does not start a walk at once, or a forge where everything fails
would walk without end.

## Limits

| Limit | Default | git's |
|---|---|---|
| Repositories waiting, then a walk instead | 1024 | none; no longer drops anything |
| Tries before parking; first wait | 5; 1 minute | none |
| Walk again after | 1 day | daily maintenance; `gc.logExpiry` 1 day |

All three are options with these defaults. None refuses a user anything.

## What it costs

A walk reads each repository's pack list and two index records, and one
multi-pack index where one is named, on every node. Not measured; the first
build measures it on a forge of many repositories. When indexes become pieces
of DATA (`2026-12-24-pack-indexes.md`), only the piece holding the pack names
need be read.

## Structure

Settled 2026-12-25 from reading develop at fb3a947; not built. It replaces "all
of it inside `Maintenance`": when to maintain needs no store, so it is tested
with a fake run and a stepped timer.

- **`Maintenance` keeps the runs**: `maintain`, `drain`, `stop`. It loses
  `after_push`, `after_fetch`, `ask`, `next`, the queue and `_short`, and gains
  `owed(repositories, repo, executor, done)`: no lease, `load_snapshot` with
  `fresh` false, then `covered()` or a roll-up of two packs or more. The choice
  of packs in `MaintenanceRun::repack` becomes one function both call.
- `Maintained` says what a repack left: nothing, a remainder (`max_bytes`, or
  `trim_count`), or all of it for want of spool space.
- **`repo/maintenance_schedule.{h,cpp}`, new, holds when**: the queue, the walk
  and the tries, all on one strand behind a `StopBarrier`, as `Purge` is. Its
  constructor takes: the run and the owed test (`Maintenance` bound to the
  repositories), a page of repository ids (`Directory::repos`), the one-shot
  timer, its place in the id order (the node id's first 16 bytes), executor,
  log, options.
  - `start()`, `after_push(repo)`, `after_fetch(repo)`, `stop()`, and what is
    parked with its reason. The asks return nothing: none is dropped now.
  - A push clears the repository's tries and asks at once; a fetch does nothing
    for one waiting or parked. Only an ask runs with no owed test first.
  - The walk skips what is queued or waiting, not what is parked. Its second
    half, from the start of the order, ends at its own place.
  - An overflow begins a walk as soon as none is under way, not once the queue
    has drained: a steady stream would never let it drain, and the turns
    already keep either from starving the other.
  - Failing ones past the bound are logged and left to the daily walk.
  - A try again and a remainder join the queue even when it is full: they are
    bounded by what may wait to be tried again, and an overflow made by failures
    alone would walk without end.
  - A repository asked for again while its run was failing counts no failure:
    that ask is its next try.
  - One daily timer is ever armed, so many walks cannot pile timers up.
- **The root** builds it where it builds the purge, once the shard spaces are
  open, starts it where the index walk starts, and stops it before
  `maintenance->drain` and before `maintenance->stop`: a run ended by a drain
  must not be counted as a failure and tried again. `GitService` is given it
  by `serve_repositories`, no longer at `make`.
- **The purge** keeps `_short`: a reading that fell short is made again whole
  after the same waits, then daily.
- The API's node checks show the parked repositories and their reasons.

## Tests, each seen red first

1. More repositories asked for than may wait: every one is indexed.
2. Repositories behind, nobody asking: a node's start indexes them.
3. A build that fails twice, then can succeed: indexed with no push and no fetch.
4. A build that always fails: 5 tries at doubling waits, then parked, named in
   the status, tried again by the next daily walk.
5. The lease's holder stops for good mid-build: the node that found it held
   indexes the repository.
6. A node stops for good with work queued: another's daily walk indexes it.
7. A covered repository with a repack due is repacked by the walk.
8. A steady stream of asks: the walk still advances; and the reverse.
9. A deleted repository met by the walk or a retry is left alone, with no error.
10. `stop()` during a walk or a wait: no further call to the store.

Time is stepped, never waited for.

## Found beside it: the purge

`Purge` keeps nothing in memory only: it reads every marker at start and after
an overflow. But one that falls short is tried again only at the next deletion
or start (`_short`), so on a quiet forge that never restarts it waits for ever.
It gets the same waits and the same daily run, in the same step (LDC,
2026-12-25).

As written: a failure is a reading's, not a repository's, since any marker may
be what stops it, so nothing is parked by name: after five readings that fell
short the log says so, and the daily reading is the next try. The daily one is
made though nothing failed, which also forgets a marker past its window and
finds what a split brought back late. One timer at most for each.

## To settle

- Dannan: whether there is, or will be, an event for a member that left.
