# Indexes are not rewritten after every push: draft 2, not built

## The fault

The maintenance that follows a push rebuilds a repository's multi-pack index
and reachability index whenever any present pack is not named by the multi-pack
index (`covered`, repo/maintenance.cpp:44 on feature/cluster-model, the same in
0.1.x). A push always brings such a pack. So each push, or each group of pushes
that arrives during one build, writes both indexes of the whole repository
again. For a repository that grows by small pushes, what is written grows with
the square of its size. Nothing collects the old pair, and every node holds
every copy.

This filled a live node's 4 GiB control store on 2026-12-26: 1760 builds in
its log for two busy days and most of a third, about 1.6 GB of control files
in the same days.

`2026-12-13-repack.md` ("Storage until C") saw the growth and judged it against
the free disk. It did not see the store's own 4 GiB limit. That was the miss.

## Every reader of the pair, and what it does with a pack the pair does not name

LDC's condition: no reader may give a wrong answer from a pair that is behind,
only a slower one. Read in the live line's code (22644a2); feature/cluster-model
has the same readers. "The pair" is the multi-pack index and the reachability
index built over it.

| Reader | How it reads | With unnamed packs |
|---|---|---|
| Object lookup, `Locator::find` (repo/locator.cpp) | the multi-pack indexes, then the own index of every present pack none of them names; it refuses to be built if one of those indexes is not given | complete: never a partial answer |
| Snapshot load (repo/snapshot.cpp) | already reads every present pack's own index, named or not | the load costs no more than today |
| A push's presence and connectivity (repo/push.cpp) | `Locator` over the new pack and all present packs | complete |
| Fast-forward and force-push (`PushCommand`, repo/push_command.cpp) | commits read by that `Locator`; never the reachability index | complete |
| Permission to write or force (http/git_service.cpp) | the access level in the directory; no index | not concerned |
| Negotiation: common haves, `ReadyCheck` | `Locator` and the object reader | complete |
| v0's check of a want that is no tip, and every walk (`Walk`) | the graph answers only a commit whose parents it holds; any other is read as an object | complete |
| Selection by bitmaps (`ReachSelect`, repo/reach_select.cpp) | answers only when every want is in the pair and has a bitmap, else the walk is used | **right, but see below** |
| The pack sent, maintenance, the API's readers | each pack's own index, or the `Locator` | complete |

A bitmap is a whole closure: the builder refuses an object the multi-pack index
lacks. So a selection by bitmaps never leaves out an object that is needed.

### Two faults the new rule would make common

1. **`ReachSelect` drops a have it has no position for.** git's client, holding
   a tip the server advertises, sends that tip as its have and none of its
   ancestors. If the tip is in an unnamed pack and the want is an older branch in
   the pair, no have is left and the whole history is sent again: a right answer
   at the cost of a clone. Today it happens only between a push and the end of
   its build. **The mend:** `ReachSelect` does not answer when a have the
   repository holds has no position in the pair. The walk is then used, which
   follows that commit down into the graph. Its callers pass only haves the
   repository holds (v0 does; v2's passes all of them today and will pass the
   common ones).
2. **A fetch asks for maintenance whenever the pair is behind**
   (`index_if_behind`, http/git_service.cpp). Left so, every fetch between two
   builds would take the lease and load the repository for nothing. **The
   mend:** the fetch and the maintenance run ask one function whether a build is
   due.

## The rule

A run builds the pair when one of these holds, and otherwise leaves it:
1. packs are present and no usable pair is: none is named, or a pack its
   multi-pack index names is gone (after a repack, say);
2. the packs it does not name hold more objects than 1/4 of those it does;
3. it leaves more than 16 packs unnamed.

Rule 2 bounds what a growing repository writes: a build comes after a quarter's
growth, so all builds together write about five times the final pair, not a
pair for each push. Rule 3 bounds what a reader does besides: at most 16 more
indexes to look in. For small pushes to a large repository it is rule 3 that
acts, so the saving there is about sixteen times and no more.

Laws: a run is still started by the push's event, never by a timer; what is
left unbuilt is bounded by rules 2 and 3.

A pair that is named, with all its packs present, but whose view would not load
is not by itself a reason to build: readers go on without it, and the next due
build replaces it.

`covered()` (repo/maintenance.cpp) becomes this rule, one function over the pack
records, used by the run and by the fetch. A run that ends looks again and
builds again only if a build is due.

## Settings, with git's equivalent

| Setting | Default | git |
|---|---|---|
| `maintenance.index.max_unnamed_packs` | 16 | `maintenance.commit-graph.auto`: a rewrite after 100 commits not in it |
| `maintenance.index.growth_divisor` | 4 | none; git writes a bitmap only when it repacks |

Neither limits what a user may do. The names are to be fitted to the existing
settings. Tom took both
defaults on 2026-12-26 ("16 packs, a quarter"); they come from reasoning, not
from a measurement.

## What it costs

A clone or fetch straight after a push looks in up to 16 more small indexes and
walks the objects that came since the last build, where today it finds them in a
bitmap once the build has ended. If a want has no bitmap in the pair, or a held
have is outside it, the whole selection falls to the walk: for a clone of a
large repository whose main has moved since the last build, that is a walk of
all its objects. That is the figure to know, so it is measured once, before the
install: a clone, and a fetch of one new commit, of a large repository with 16
unnamed packs, against the same with none. The figures go to LDC.

## Tests, red first

A stale pair gives no wrong answer. Each starts from a repository with a pair and
one more pack that it does not name:
- lookup: an object only in the unnamed pack is found, one in neither is not;
- a push whose objects stand on one only in the unnamed pack is taken; one that
  stands on an object nobody holds is refused;
- a push from a tip in the unnamed pack: a fast-forward is taken, and what is no
  fast-forward is refused without force;
- negotiation: a have only in the unnamed pack is common, and counts to ready;
- v0: a want that is no tip, reachable only through the unnamed pack, is served;
  one that is reachable from nothing is refused;
- a clone and a fetch give the same objects as with every pack named;
- a held have outside the pair, a want inside it: only what the client lacks is
  sent (red today).

Those that pass on today's code are guards; each is seen red by a deliberate
break.

When a build comes:
- 16 small pushes to a repository with a pair: no build; the 17th: one.
- One push of more than a quarter of the objects: a build.
- A named pack withdrawn: a build.
- A fetch with unnamed packs asks for no maintenance until a build is due, and
  then for one.
- N equal pushes: the bytes written for the pairs stay under six times the last
  pair's, rule 3 set out of the way.

## What it does not do

It does not remove anything already stored; that is collection (`ACTIVE.md`,
"Collection"). It changes no stored form, so nodes with and without it can run
together: one without it rebuilds more often, and that is all.

## Where it goes

"Live line and develop" (Tom, 2026-12-26, through LDC). On the live line it is
0.1.3, after 0.1.2, installed node by node with armed reverts; no package is made
from it. The live line has no repack, so there its packs are never rolled up and
rule 3 comes round every 17 pushes. On develop a repack withdraws named packs, so
rule 1 builds after each one, as today.
