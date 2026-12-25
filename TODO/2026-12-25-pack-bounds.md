# The fixed bounds on a pushed pack

Draft 1, 2026-12-25, for the coordinator's review. First part of the index
move (`2026-12-24-pack-indexes.md`), for 0.2.0. File references are develop at
fb3a947. Nothing here is built or measured yet: what is said of memory is
worked from the sizes of the types, and the first test measures it.

## What is wrong

`git/pack.h:102` fixes four numbers that git does not have. A push past any of
them is refused, and no setting moves them (`docs/install.md`, "Limits"):

| Bound | Ours | git's |
|---|---|---|
| Objects in a pack | 1,048,576 | 2^32 - 1, the header's field |
| Bytes in a pack | 4 GiB | `receive.maxInputSize`, none unless set |
| One object, inflated | 256 MiB | none; past `core.bigFileThreshold`, 512 MiB, git makes no deltas and streams |
| Deltas in a chain | 50 | none when reading; `pack-objects` writes 50 unless told, at most 4,095 |

A fifth is beside them: a thin pack's outside bases, 256 MiB in all
(`repo/received_pack.h:75`). git has none.

**The count cannot just be raised.** For each object a push holds a scanned
entry (120 bytes), a resolved one twice (72 and 64), and nodes of up to four
maps and sets (about 80 to 110 each): about 500 bytes at the peak. The bound's
million objects are then about 0.5 GB, and a history of ten million about
5 GB, more than a small node has. An entry can be about ten bytes on the wire,
so without the count any one who may push could exhaust a node's memory with a
small upload. The bound hides that; the design has to remove it.

## The design

**1. What is kept for each object goes in flat tables on the spool.** One
fixed-size record an object in place of the entries, the resolved list and the
maps: offset, size, length, base, type, depth and id. Lookups by offset are a
binary search, since entries come in that order; lookups by id go through a
table of positions sorted by id. The links the fsck finds go in a table of
their own, sorted and made unique as it fills.

A table is a file in the node's spool, mapped into memory, behind a new
operation of the `Spool` port with its fake. The system keeps in memory what
fits and writes back the rest, so a small pack costs no disk reads, and a large
one costs time, not memory. Room is reserved as a table grows, so a full disk is
an error the push reports and not a fault in the process.

**2. The four numbers.**
- *Objects*: 2^32 - 1. No setting: it is the format's.
- *Pack bytes*: `push.max_pack_bytes`, none by default, as
  `receive.maxInputSize`. The spool's free room still refuses a push that
  cannot fit, with that reason.
- *One object*: a whole object of any size is taken. The scanner already
  streams it, and a blob that is no delta's base is never held. An object that
  has to be held (a delta, its base or its result, a commit, a tree, a tag) is
  bounded by `pack.max_held_object_bytes`, 512 MiB by default: past that git
  makes no deltas.
- *Chain*: 4,095. `descend` (`git/pack.cpp:319`) recurses once a delta and
  holds every content of the chain; it becomes a loop over a bounded cache of
  contents, as git's `core.deltaBaseCacheLimit`, and makes a dropped one again.

**3. Outside bases** go to the spool as they are read, not into memory, and
their bound goes.

**4. Whoever reads the pack later takes the same numbers.** The object reader
(`repo/object_reader.h:90`), the fetch (`repo/fetch_pack.h:74`) and repack each
have 256 MiB, and the first two a chain bound, of their own. A push must never
store what a clone then refuses, so they change in the same commit as the
push's, from one definition.

## What still refuses a large push after this

- The index of a pack past about 3.27 million objects is over the 128 MiB one
  node can send another. f4889a7's check then refuses it with that reason. The
  check cannot be reached today, because the count refuses first. The index
  move removes it, by step 6.
- The walk's 2^24 objects (`repo/walk.h:120`): item E of the 0.2.0 list.
- An hour from the end of the upload to the answer: item G.
- 65,536 pieces, 1 TiB: the index move's step 7.

## Limits

| Limit | Value | git's equivalent |
|---|---|---|
| Objects in a pack | 2^32 - 1 | the same |
| Bytes in a pack | a setting, none by default; then the spool's room | the same |
| A whole blob | none here; then the pack's 1 TiB | none |
| An object that must be held | a setting, 512 MiB by default | none; it makes no deltas past 512 MiB, and is held to memory |
| Deltas in a chain | 4,095 | the most it writes |
| Memory for a push's tables | what the system can spare | git holds them all |

## Tests, each red first

1. A push of 1,048,577 small blobs is taken, and a clone gives them back.
2. With the count gone, a push whose index passes the most one node can send
   is refused with f4889a7's reason, and nothing of it is kept. Run once at the
   real 128 MiB, by a pack of over 3.27 million objects.
3. The memory a push keeps for each object, measured over a pack of a million:
   the heap does not grow with the count.
4. A pack over 4 GiB is taken with no setting, over a fake spool that stores no
   zeros; with `push.max_pack_bytes` set, one byte past it is refused.
5. A whole blob over 512 MiB is pushed and cloned.
6. A delta whose result is past `pack.max_held_object_bytes` is refused with
   that reason, before its content is made.
7. A chain of 4,095 deltas is pushed, read and cloned; 4,096 is refused. The
   contents held stay within the cache's bound.
8. A thin pack whose bases pass 256 MiB in all is completed.
9. A table that cannot grow because the disk is full refuses the push with that
   reason; the node serves on and the spool is left empty.
10. The existing tests of `git_pack_test`, `repo_received_pack_test` and
    `repo_push_test` hold, and both pack fuzz targets run over the tables.

## Order of the work

1. The table and its port, with 9.
2. The scanner, resolver and received pack over tables, with 3 and 10.
3. The count, with 1 and 2.
4. The loop and the chain, with 7.
5. Object size for the push and every reader, with 5 and 6.
6. Pack bytes and outside bases, with 4 and 8; `install.md`'s table.

Steps 1 to 3 are what the index move waits for. Steps 4 to 6 touch nothing it
touches and may follow it, inside 0.2.0.

## Open, for the coordinator

1. **Mapped files, or files read and written by call?** Recommended: mapped. It
   is far less code, and sorting and searching are the standard library's. Its
   cost: a disk that fails while a table is read stops the process, where a
   read call would fail that one push.
2. **Steps 4 to 6 after the index move?** Recommended: yes. SSH and the index
   move are on the way to 0.2.0; these are not in their way.
