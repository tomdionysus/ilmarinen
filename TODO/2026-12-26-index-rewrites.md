# Indexes are not rewritten after every push: draft 1, not reviewed, not built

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

## What the readers need, read in the code

They already work with indexes that cover a part:
- a lookup tries the multi-pack indexes, then the own index of each pack none
  of them names (`uncovered`, repo/locator.cpp:35);
- the reachability index is used while every pack its multi-pack index names is
  present, whatever else is present (repo/reach_view.h:20). An object it does
  not hold has no position there.
To confirm before building, by a test: a fetch whose tips are newer than the
index still uses the index's bitmaps for the older part.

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

## Settings, with git's equivalent

| Setting | Default | git |
|---|---|---|
| `maintenance.index.max_unnamed_packs` | 16 | `maintenance.commit-graph.auto`: a rewrite after 100 commits not in it |
| `maintenance.index.growth_divisor` | 4 | none; git writes a bitmap only when it repacks |

Neither limits what a user may do. The names are to be fitted to the existing
settings. Both defaults are chosen by reasoning, not measured.

## What it costs

A clone or fetch straight after a push reads up to 16 small indexes and walks
the objects that came since the last build, where today it finds them in a
bitmap once the build has ended. Measured once before acceptance: a clone of a
large repository with 16 unnamed packs against the same with none.

## Tests, red first

- 16 small pushes to a repository with a pair: no build; the 17th: one build.
- One push of more than a quarter of the objects: a build.
- A named pack withdrawn: a build.
- A clone and a fetch with unnamed packs give the same objects as with none.
- N equal pushes: the bytes written for the pairs stay under six times the last
  pair's, rule 3 set out of the way.

## What it does not do

It does not remove anything already stored; that is collection (`ACTIVE.md`,
"Collection"). It changes no stored form, so nodes with and without it can run
together: one without it rebuilds more often, and that is all.

## To ask

Whether it goes on the live line too. It is a change to the trigger only, but
the live line has no repack, so its packs are never rolled up there. The raised
limit gives the live nodes time either way.
