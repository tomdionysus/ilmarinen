# The clone walk stops at the indexes

Draft 2, 2026-12-27: the three checks in the code are done (below). Not reviewed. Code
on feature/clone-walk, not yet run. Ships with the new line's release (LDC's word:
"the git-style walk-to-indexed-commits mend goes in the next release, with a figure on a
larger history").

## What is wrong

`ReachSelect` (`repo/reach_select.cpp:42-53`) answers a fetch from the bitmaps only when
every want and every have is in the index pair. One push outside it, which every push is
until its build ends, and which the index rule leaves outside for up to 16 packs, sends each
clone down the whole history object by object: 520 to 1480 ms of CPU measured for 0.1.3.
The cost grows with the history, not with what is outside.

## What git does

pack-bitmap.c, `find_objects`: the commits outside are walked until a bitmapped one, whose
bitmap is joined; the trees and blobs met on the way are read only where the bitmap does not
already give them. Objects outside the bitmapped packs are kept in an extended index.

## The mend

`ReachSelect` answers with one set of positions, as now, and a list of the objects outside.

1. Haves first, then wants, as git: what the client has is never read for a want.
2. An id with no position is read. A commit gives its parents and its tree, a tag its
   object, a tree its entries. Each of those with a position goes to today's way
   (`add_have`: its bitmap, or the commit-graph down to the bitmapped ones); each without is
   read in its turn, once.
3. A want inside without a bitmap goes the same way in place of standing aside.
4. A tree inside is not read when the set of haves, or of wants, already holds it.
5. `blob:none` leaves out blobs outside as it does those inside. A want itself is sent.
6. A have whose object is missing is dropped, as the walk drops it; a want whose object, or
   anything below it, is missing fails the fetch, as the walk does.

Deepening, shallow clients and other filters stay with the walk, as today.

What is outside is remembered per request: an id and a type each, bounded by the
`max_objects` that already bounds the walk. No new limit.

## Checked in the code (feature/live-fixes, 65d5826)

- **The seam holds.** Both commands put `requests()` to the same object reader the walk uses
  (`repo/fetch_command.cpp:129-139`, and the v0 command's own loop), and that reader looks in
  every pack, not only the indexed. The pack sender takes a plain list of ids and types and a
  `client_has` (:159-179), no positions. So only `ReachSelect` and `ReachSelection` change:
  `ReachSelection` gains the set of ids outside that the client has, which `client_has` asks
  after the position.
- **The order.** Today's selection is listed by position, the order the packs store
  (`repo/reach_select.cpp:145`); the walk lists commits newest first, then tags and trees.
  The sender takes either. What is outside goes first, in the order it was met (commits, then
  the rest), then the positions: the newest commits lead, as git writes them.
- **A missing want fails** by `WalkError`, as does an object below it that is missing, is not
  of the type its referrer says, or does not parse (`repo/walk.cpp:254`, `:267`, `:658-669`).
  **A missing have is passed over** (`:255`), and one that does not parse gives only itself
  (`:266-268`). The selection does the same.
- **A blob met in a tree is looked up** by the walk before it is listed, for its type and size
  and not its content (`repo/walk.cpp:646-661`), so a lost blob fails the fetch before the
  pack begins. The selection looks up each blob outside in the same way; a blob inside is
  vouched for by the index, as today.
- **An indexed object can name one outside.** A commit's parent may be `reach_outside`
  (`repo/reach_select.cpp:101`), and an indexed tree's entry may have no position (:127-128).
  For a have both are skipped today, which errs on the side of sending. For a want that would
  leave out an object the client lacks: there each is read or listed by its id. Such a commit
  is read whole, since the graph does not say which parent it is.

## As built

- Two passes, haves then wants, one set of rules. In each, commits and tags are read before
  any tree, so a bitmap reached by a commit saves the reading of its trees. The cost is one
  round trip for each generation of commits outside, which the index rule keeps few.
- A have tag with no bitmap is now read for what it tags, where it gave only itself.
- Two tests changed with the design: a have the repository lacks was left to the walk and is
  now passed over; a want with no bitmap was left to the walk and is now answered.

## Tests, each red first

1. A clone with one pack outside sends the same set of objects as the walk; the count of
   objects read is what is outside, not the history.
2. The same for a fetch with a have outside, one inside, and both.
3. A want outside whose tree is mostly inside reads only the trees that changed.
4. A tag outside on a commit inside; a branch outside merged from two lines inside.
5. `blob:none` with a blob outside; a blob outside that is itself wanted.
6. A missing want fails, and a missing tree or blob outside below one; a missing have is dropped.
7. An index pair naming a commit with no bitmap, wanted; and one whose
   parent, and one whose tree's entry, is outside: nothing the client lacks is left out.
8. The figure: a history of at least 100,000 commits with one push outside, before and
   after, CPU on a build node, one run each.
