# The fixed bounds on a pushed pack

Draft 2, 2026-12-25: draft 1 accepted in shape by the coordinator, with the
changes under "Decided". First part of the index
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
maps: offset, size, length, base, type, depth and id. The links the fsck finds
go in a table of their own.

A table is a spool file of fixed-width records, written and read by call at an
offset, through the `Spool` port and its fake, with one small bounded buffer. It
is never mapped: a failing disk or a file cut short under it fails that one push
with the path and the reason, not the process.

One read of the disk for each lookup would be slow, so the work is put in order
instead. Entries arrive by offset, so an ofs-delta's base is found by a binary
search. Everything asked by id is a sort and then one pass over two sorted
tables: ref-deltas against ids, links against ids, an id twice. A sort fills the
buffer, writes it as a sorted run, and merges the runs. A pack whose records fit
the buffer is sorted there, so a small push writes no table at all.

**The spool keeps a reserve.** `spool.reserve_bytes`, 1 GiB by default, is room
on the spool's filesystem that no push may take. The room left is asked for as
the pack arrives and as a table grows (`Spool::space`), at most every 16 MiB
written, since a pack's length is not known before its end. A push that would
go below it is refused with that reason. The pack, its stored copy and every
table are removed however the push ends: taken, refused, failed, past its
deadline, or its client gone; what a crash leaves goes at the next start, by
`sweep_request_spools`, so tables take the names it sweeps.

**2. The four numbers.**
- *Objects*: 2^32 - 1. No setting: it is the format's.
- *Pack bytes*: `push.max_pack_bytes`, none by default, as
  `receive.maxInputSize`. The spool's reserve still refuses a push that cannot
  fit.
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
| Memory for a push's tables | a fixed buffer for each | git holds them all |
| Room left on the spool's filesystem | a setting, 1 GiB by default | none; git fails when the disk is full |

## Tests, each red first

1. A push of 1,048,577 small blobs is taken, and a clone gives them back.
2. With the count gone, a push whose index passes the most one node can send
   is refused with f4889a7's reason, and nothing of it is kept. Run once at the
   real 128 MiB, by a pack of over 3.27 million objects.
3. The memory a push keeps for its objects, counted by what is allocated (the
   tables' own buffers, or a counting allocator), never by the process's size
   sampled in time: the same for a hundred thousand objects as for a million.
4. A pack over 4 GiB is taken with no setting, over a fake spool that stores no
   zeros; with `push.max_pack_bytes` set, one byte past it is refused.
5. A whole blob over 512 MiB is pushed and cloned.
6. A delta whose result is past `pack.max_held_object_bytes` is refused with
   that reason, before its content is made.
7. A chain of 4,095 deltas is pushed, read and cloned; 4,096 is refused. The
   contents held stay within the cache's bound.
8. A thin pack whose bases pass 256 MiB in all is completed.
9. The reserve: a push that would take the spool's filesystem below it is
   refused with that reason, once as the pack arrives and once as a table
   grows; the node serves the next push. One that leaves exactly the reserve is
   taken.
10. The spool is empty after every way a push can end: taken, refused, a read
    or write that failed, its deadline past, its client gone; and after a start
    that finds tables a crash left.
11. A table's read that fails, or finds the file short, fails that push with the
    path and the reason, nothing committed, and the node serves on.
12. The existing tests of `git_pack_test`, `repo_received_pack_test` and
    `repo_push_test` hold, and both pack fuzz targets run over the tables.

## Order of the work

1. The table, its port and the reserve, with 9, 10 and 11.
2. The scanner, resolver and received pack over tables, with 3 and 12.
3. The count, with 1 and 2.
4. The loop and the chain, with 7.
5. Object size for the push and every reader, with 5 and 6.
6. Pack bytes and outside bases, with 4 and 8; `install.md`'s table.

The index move comes after step 3; steps 4 to 6 follow it, inside 0.2.0.

## Step 2, worked out

- **The resolver moves to `repo/`**, over `SpoolTable`: its only caller in the
  product is `repo/received_pack.cpp`, and `git/` must not depend on `repo/`.
  There is one resolver, not two. Tests, fixtures and the fuzz targets call it
  through a test helper with today's signature, which fills tables over the fake
  spool, so the existing tests hold and both fuzz targets run over the tables.
- **The scanner** keeps no offsets: only the received pack uses it, so an
  option would have one setting for ever. It still refuses a base before the
  pack's first entry. A base that is no entry stays unresolved and is refused
  by the resolver at the end; the scanner's test of one moves there with it.
- **Resolving** finds the children of a base in two sorted tables, by base
  offset and by base id. Resolved records go in one table, sorted by id; an id
  twice in it refuses the pack. `descend` stays recursive until step 4.
- **One bit for each delta that names its base by id** is kept in memory: the
  deltas on that id are resolved. So each entry is resolved once whatever the
  pack repeats, and no table is read half made. It is the one thing that grows
  with the pack: 1.2 MB for ten million such deltas.
- **Outside bases**: after the whole objects, the base ids whose bit is clear
  are asked for, once each. One not held is skipped, since it may be a delta on
  another; any entry still unresolved at the end refuses the pack. A base taken
  that the pack turns out to hold too is not one to complete it with.
- **Links and .gitmodules names** go in tables, sorted and merged against the
  pack's ids. Every entry of every tree is a link, and successive trees share
  most of theirs, so a filter of fixed size (the last link seen in each of 65,536
  slots) drops what was just written; without it the table would be many times
  the pack's own records. `Push` stops asking the received pack for a type once the index
  is there: the locator answers, and a table is never read on an io thread.
- **Tables** are named `push-<name>.<table>`, so the start's sweep takes them,
  and are dropped wherever the push's pack is.
- **Still in memory after step 2**: the encoded index, until the index move
  writes it as DATA, and the outside bases, until step 6. Test 3 leaves the
  encoded index out of its count and says so.

## Decided (LDC, 2026-12-25)

1. Tables are read and written by call, not mapped: one failing read of a mapped
   file would end the whole node, every push on it and its place in the cluster.
2. The tables and the count first, then the index move, then pack bytes, object
   size, chain length and outside bases, all in 0.2.0.
3. Added: the reserve, the spool removed on every way out, a test for each; and
   memory counted by allocation.
