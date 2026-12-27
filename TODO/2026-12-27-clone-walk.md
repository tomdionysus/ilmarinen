# The clone walk stops at the indexes

Draft 1, 2026-12-27. Not reviewed; no code. Ships with the new line's release (LDC's word:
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

## To check in the code before the tests

- whether `requests()`/`supply()` give the callers what they need for objects outside, and
  how `fetch_pack` takes a selection with objects that have no position;
- the order of what is sent: commits first, newest first, as now;
- the walk's own rule for a missing have and a missing want, quoted by line.

## Tests, each red first

1. A clone with one pack outside sends the same set of objects as the walk; the count of
   objects read is what is outside, not the history.
2. The same for a fetch with a have outside, one inside, and both.
3. A want outside whose tree is mostly inside reads only the trees that changed.
4. A tag outside on a commit inside; a branch outside merged from two lines inside.
5. `blob:none` with a blob outside; a blob outside that is itself wanted.
6. A missing want fails; a missing have is dropped.
7. An index pair naming a commit with no bitmap.
8. The figure: a history of at least 100,000 commits with one push outside, before and
   after, CPU on a build node, one run each.
