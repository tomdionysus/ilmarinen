# Pack indexes as DATA, with a cache: design for 0.2.0, not built

2026-12-24. LDC sequenced it that day: planned work for 0.2.0, its one-way
record change made at the same announced whole-cluster stop as Dagda 0.9.0 and
0.10.0. For LDC's review; nothing is built before it. Every statement about the
code is from reading it (Ilmarinen 34ff020; Dagda's working tree, whose wire
bounds are 0.8.6's), not from a run.

**The design in one line**: each index is kept as pieces of DATA, as a pack and
an LFS object are, its pieces named in the repository's record. It needs
nothing new from Dagda or Dannan. It closes one gap against Tom's storage order
(whole copies of what grows with content) and removes one cap (below).

## Today

Three kinds of index: a pack's, the multi-pack index, the reachability index.
Each is one CONTROL object, put on the node that made it and offered to every
node (`repo/pack_store.cpp:261`). A push's is taken once one node holds it; a
repack's once a majority of the member roster does (`repo/maintenance.cpp:565`).
The pack itself is DATA: pieces of the extent size, 16 MiB by default, placed
by Dagda on some nodes.

So every node holds every index of every repository. An index takes 41 bytes a
git object (53 with SHA-256), and grows with content. A node added brings no
room for them.

## A cap found while writing this

A peer refuses an object over 128 MiB (`max_object_bytes`,
`dagda/store/messages.h:83`; checked on receipt, `messages.cpp:140`). Our
index is one object with no check of its own, and the local put has none.
**An index of more than about 3.27 million git objects (2.53 million with
SHA-256) therefore cannot leave the node that made it.** By the code:

- A push of one such pack is acknowledged, since one holder is enough. No other
  node can then read the repository's index, so none can serve the repository,
  and the offer stays owed. If that node is lost, so is the push.
- A repository that large in many packs cannot be given a multi-pack index: the
  majority is never reached, and maintenance fails each time.

git has no such limit, and large public repositories pass it. 0.1.1 has the
defect; 0.1.2 refuses such a push with its reason and leaves the cap. Cutting
the index into pieces removes it, in this layer; raising Dagda's bound would
only move it.

## The change

1. **Record** (`repo/records.h`), the entry version going from 1 to 2:
   - `<repo>/pack/<id>` holds an optional `git::PackBytes` (length, piece size,
     piece ids) in place of a bool: where the index's bytes are, none being a
     removal. A pack is present while any candidate has a value, as now.
   - `<repo>/midx` and `<repo>/reach` hold the index's id with its
     `PackBytes`; the zero id stays the deletion.
   - An index is still named by the hash of its whole bytes, so what refers to
     a pack by name does not change, and a reader checks the joined bytes
     against that name. Two nodes that cut one index at different sizes leave
     two candidates, and either serves, as for an LFS object.
   - 32 bytes a piece: an index of 40 million objects is about 100 pieces of 16
     MiB, 3 KB in the record. These names stay on every node.
   - `AddPack`, `SetMultiPackIndex` and `SetReachIndex` (`repo/shard.h`) carry
     the `PackBytes`.
2. **Write.** Through `write_pieces`: `persisted` for a push, `replicated` for
   a repack, the levels their packs have already. `index_holders` and the
   roster majority go. An index is then as durable as its pack and no more,
   which is all it is worth: neither is of use without the other.
3. **Read.** `index()` and `reach()` keep their shape: one load for an id, then
   the cache in memory. The load reads pieces, a few at once, in place of
   `Control::get`. Dagda reads from this node's disk where it holds a piece,
   and from a peer where it does not.
4. **Claims.** `introduced()` (`repo/shard.cpp:429`) names the index's pieces
   among the commit's DATA, beside the pack's, and no index among its CONTROL.
   `ControlClaims` is left with the tree's own nodes. A purge releases them as
   it does a pack's.
5. **Refill.** It fetches the index's pieces as DATA. It must read an index
   whole to list the pack's pieces, as now.

## What it costs

- **A node cut off from the others** can today look up any object of any
  repository, since it has every index. Afterwards it can do so only for
  indexes whose pieces it holds or has in memory. It already cannot serve a
  pack whose pieces are elsewhere, so fetches lose little. A push does lose
  something: one that needs the existing indexes to check it would be refused
  there, where today it may be taken. With as many copies as nodes, nothing
  changes.
- **A first read is slower** on a node without the pieces: the index crosses
  the network once, then stays in the cache (64 MiB by default, always at least
  one whole index). A repository whose index is larger than the cache pushes
  others out. The cache's size is already an option of the pack store.
- **Memory** is as now: an index is parsed whole. Reading only the part a
  lookup needs is possible later and is not proposed here.

## A node lost for good

Repack stops counting the member roster, so a dead node no longer stands in
its way in our code. What `replicated` needs is Dagda's rule, a majority of the
replication set with a dead member counted, as for the pack today. Retiring a
lost node stays Dagda's gap.

## The move

The record's stored form changes, so it is one way and needs the whole cluster
stopped once, with a backup and Tom's yes. Each index is read from CONTROL,
written as DATA and named again before the old claims are released.

**It belongs in the same stop as the move to Dagda 0.9.0 and 0.10.0**: from
0.10.0 on upgrades go node by node, and a change of record form would then have
to be read in both forms by a mixed cluster.

## Limits

| Limit | Value | git's equivalent |
|---|---|---|
| Bytes of one index | none of ours; the pieces its record may name | none |
| Pieces an index's record may name | to be 16,384, so that 2^32 objects fit at 16 MiB a piece (10,496 with SHA-1, 13,568 with SHA-256); LFS's 8,192 is too few | 2^32 objects in a pack, from its header |
| Memory to load an index | the whole index, once a load | git maps the file and reads what it needs |

The second must be checked against the bound on an entry's own bytes before it
is fixed: 16,384 names are 512 KiB. The third is not a refusal, but on a small
node it is where a very large repository would stop. Reading an index by the
piece is what removes it, and pieces make that possible: the fan-out says which
piece holds an id. It is not in this step; LDC may want it named as the next.

## Tests, written first

Each is seen red before its code. The fixtures are the three-node simulated
store (`test/fixtures/sim_repositories.h`), with 1000-byte pieces.

Records (`repo_records_test.cpp`):
1. A pack, multi-pack and reachability entry round-trip with their
   `PackBytes`; a version 1 entry is refused; so is one whose pieces are not
   what its length takes, or more than the limit.
2. One pack added on two nodes with different piece sizes merges to two
   candidates and is present once.

Pack store (`repo_pack_store_test.cpp`):
3. An index of several pieces, larger than `max_object_bytes` as injected, is
   read whole on a node that did not write it. This is the cap, gone.
4. A piece missing, of the wrong length, or changed fails the read, naming the
   index, and nothing is cached.
5. Two readers at once share one load.

Shard and claims (`repo_shard_test.cpp` and the claims' tests):
6. A commit that adds a pack introduces the index's pieces as DATA and no
   index as CONTROL; a removal and a purge leave no piece claimed.

Push and maintenance (`repo_push_test.cpp`, `repo_repack_run_test.cpp`):
7. The push that 0.1.2 refuses for its index is taken, and served by another
   node. 0.1.2's refusal test is changed to this, with its reason in the
   commit, not deleted.
8. A push to a node cut off from the others is taken where it holds the
   indexes, and refused with its reason where it does not.
9. A repack ends with one member of three gone for good, the pieces' majority
   being on the other two.
10. A repack stopped between its index's pieces and its commit leaves nothing
    named and nothing claimed.

Refill and the copy census:
11. A node whose DATA disk was replaced gets the index's pieces back, and the
    census counts them.

The move:
12. A store written by 0.1.2 reads the same after the move: every ref, every
    object, every LFS object. Nothing is left claimed in CONTROL but tree
    nodes. Stopped at any step and run again, it ends the same.
13. By gate, real `git` clones, pushes and fetches through each node, one node
    down.

The decoder of an entry is a parser of a peer's bytes: its fuzz target takes
version 2.

## Order of the work

1. Records and their merge (tests 1 and 2).
2. The pack store's write and read (3 to 5).
3. The shard's operations and claims (6).
4. Push, maintenance, refill and census (7 to 11), and `index_holders` gone.
5. The move (12), then the gate (13) and a rehearsal on a copy of the live
   data before the stop.

## Open

1. **LDC**: whether reading an index by the piece follows as its own step.
2. **Dagda**, asked 2026-12-24: whether a node keeps on disk a piece it fetched
   for a read, which decides how often a first read is slow; and what counts
   towards `replicated`.
3. **Dagda, to ask at review**: most indexes are small (a push of ten objects
   is about 1.5 KB). CONTROL packs small objects together; whether DATA does,
   or each becomes a file of its own, was not read. If it does not, a small
   index may be better kept inline in the record, up to a size to be chosen.
