# Pack indexes as DATA, read by the piece: design for 0.2.0, draft 2, not built

2026-12-24. LDC sequenced it that day: planned work for 0.2.0, its one-way
record change made at the same announced whole-cluster stop as Dagda 0.9.0 and
0.10.0. This is draft 2, accepted by LDC the same day (the end of the paper).
It is built after 0.1.2 is tagged. Every statement about the code is from
reading it (Ilmarinen 34ff020; Dagda's working tree, whose wire bounds are
0.8.6's) or from Dagda's answer of the same day, not from a run.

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

- One push cannot make such a pack today: a pack of more than 1,048,576 objects
  is refused as it is read (`git/pack.h:103`), in 0.1.1 as now. That bound is
  ours, git has none, and it goes in 0.2.0 ("D" in ACTIVE.md); from then on a
  push could, and would be acknowledged with one holder and no other possible.
- A repository that large in many packs cannot be given a multi-pack index: the
  majority is never reached, and maintenance fails each time.

git has no such limit, and large public repositories pass it. 0.1.2 has a
refusal ready behind the bound on a push, keeps a roll-up's index under the
cap, and leaves the cap. Cutting
the index into pieces removes it, in this layer; raising Dagda's bound would
only move it.

## Two more caps, found fixing the record's limit

Both by reading, neither run. Neither is near anything live.

- **An LFS object of more than 128 GiB is refused** (`lfs_pieces_max`, 8,192
  pieces of 16 MiB). Git LFS has no such limit. Worse than the refusal: an
  entry is held to 512 KiB (`entry_bytes_max`, `repo/shard.h:47`) and keeps
  every candidate's names. One object near that size stored on both sides of a
  split leaves two candidates of 256 KiB each, whose merge is past the bound;
  the encoder throws, and the merge catches only `MalformedEntry`
  (`repo/shard.cpp:321`). That shard could then not be reconciled.
- **A pack of more than 65,536 pieces, 1 TiB, is refused**
  (`repo/shard.cpp:626`). git has no such limit. The number is not stored, so
  raising it needs no move.

The first is cured by the record change below, so it goes in the same move.
Cutting indexes into a flat list of names, as draft 1 had it, would have had
the same fault: 16,384 names are 512 KiB, the whole bound, for one candidate.

## The change

1. **Record** (`repo/records.h`), the entry version going from 1 to 2.
   - One form says where bytes are, `StoredBytes`: length, piece size, and
     **one** DATA name. Bytes of one piece or less: the name is the piece.
     Longer: the name is a **list**, a DATA object of the pieces' names in
     order, versioned and bounded. So an entry's size does not grow with what
     it names, and only one name an index sits on every node.
   - `<repo>/pack/<id>` holds an optional `StoredBytes` in place of a bool,
     none being a removal. A pack is present while any candidate has a value.
   - `<repo>/midx` and `<repo>/reach` hold the index's id with its
     `StoredBytes`; the zero id stays the deletion.
   - `<repo>/lfs/<oid>` holds a `StoredBytes` in place of its list of names.
   - An index is still named by the hash of its whole bytes, so what refers to
     a pack by name does not change. Two nodes that cut one index at different
     sizes leave two candidates, and either serves.
   - `AddPack`, `SetMultiPackIndex`, `SetReachIndex` and `AddLfsObject`
     (`repo/shard.h`) carry the `StoredBytes` and every name to claim.
2. **Write.** Through `write_pieces`: `persisted` for a push, `replicated` for
   a repack, the levels their packs have already. `index_holders` and the
   roster majority go. An index is then as durable as its pack and no more,
   which is all it is worth: neither is of use without the other.
3. **Read.** `index()` and `reach()` keep their shape at first: one load for an
   id, then the cache in memory, the load reading pieces, a few at once, in
   place of `Control::get`. Step 6 below then reads by the piece.
4. **Claims.** `introduced()` (`repo/shard.cpp:429`) names the index's pieces,
   and the list where there is one, among the commit's DATA beside the pack's,
   and no index among its CONTROL. `ControlClaims` is left with the tree's own
   nodes. A purge releases them as it does a pack's.
5. **Refill.** It fetches the index's list and pieces as DATA, then the pack's.
6. **By the piece** (LDC: its own step, in 0.2.0). An index of 2^32 objects is
   176 GB, which no node can load, so without this the limits below are on
   paper only. No stored form changes.
   - *A lookup* reads the first piece (header, piece names, fan-out), then
     searches the ids between the two bounds the fan-out gives, reading only
     the pieces the search lands in, then the one entry's type, pack, offset
     and size. Pieces are held in the piece cache, within its bound.
   - *A walk* (repack, refill, the copy census) reads the pieces in order and
     holds a fixed number of them.
   - *A write* makes the index in order, a piece at a time, from sorted runs in
     the spool. Today `encode_pack_index` returns the whole index in memory, so
     reading by the piece alone would leave the push itself held back.
   - *Checking.* A whole load checks the joined bytes against the index's name.
     A partial read cannot. Each piece is checked against its own name by
     Dagda, and those names come from the record or the list, which are checked
     the same way. The reader checks each field it uses against the lengths
     (offsets within the pack, pack numbers within the count, ids in order
     where it compares them) and fails the read otherwise. The order of the
     whole table is checked by the walks.

## Small indexes: in DATA, not in the record

Most indexes are small (a push of ten objects is about 1.5 KB). Dagda's DATA
pool keeps an object of 1 MiB or less as a record in a 64 MiB pack by default
(`store/storage_pool.h:57`), as CONTROL does, so a small index costs no file of
its own. Nothing goes inline in the record, and draft 1's question is closed.

## What it costs

- **A node cut off from the others** can today look up any object of any
  repository, since it has every index. Afterwards it can do so only for
  indexes whose pieces it holds or has in memory. It already cannot serve a
  pack whose pieces are elsewhere, so fetches lose little. A push does lose
  something: one that needs the existing indexes to check it would be refused
  there, where today it may be taken. With as many copies as nodes, nothing
  changes.
- **A first read crosses the network** on a node that owns no copy. Dagda's
  answer: a foreground read, which ours are (`repo/pack_store.cpp:430`), queues
  a local copy without making the reader wait. An owner's goes to its DATA
  disk; any other node's goes only to a persistent block cache, if the node has
  one. Ours has none: nothing in our settings gives Dagda's node a cache. So
  without one, a node that owns no copy reads it again after each restart, or
  once it leaves memory. The copy is best effort either way.
  So the node's settings gain an optional cache, a path and a size, off by
  default. `install.md` says when to turn it on: a node far from the copies, or
  slow first reads. With as many copies as nodes it is never needed.
- **Memory**: as now until step 6, a whole index; after it, a bounded number of
  pieces.

## A node lost for good

Repack stops counting the member roster in our code. `replicated` then decides,
and by Dagda's answer it is a majority of the object's replication set as
placed when it is written, a dead member keeping its place until Dannan's
roster forgets it. So with three copies and one node gone a repack ends; with
two copies and one gone it does not, as for the pack today. For 0.10.0 that
count is being lined up with Dannan's placement design, and Dagda will say if
it changes. Retiring a lost node stays Dagda's gap.

## The move

One way, the whole cluster stopped once, with a backup and Tom's yes, in the
same stop as Dagda 0.9.0 and 0.10.0: from 0.10.0 on upgrades go node by node,
and a change of record form would have to be read in both forms.

**The marker is the shard head's `floor`** (`repo/shard.h`, `ShardHead`), which
is 1 in every store today, goes with the head to every node, and is changed by
nothing else. **Floor 2 says: every entry of this shard is version 2.** One
commit a shard rewrites its entries and sets the floor, so there is no state
between. A delta cannot carry a floor (`head_delta`), so that commit goes out
whole. A cluster founded on 0.2.0 starts at floor 2.

Which decoder reads what:

| | floor 1, entries version 1 | floor 2, entries version 2 |
|---|---|---|
| `decode_entry`, the daemon's | refused | read |
| `decode_entry_v1`, called by the move alone | read | refused |
| 0.1.x | read | refused: an entry of another version |

- **A node on 0.2.0 whose store is not moved** starts, joins and takes heads,
  but serves no git, LFS or API request for repositories until every shard's
  head is at floor 2. It says so in its log, its readiness and to clients:
  "the repository store is in form 1; run the move (install.md)". The head's
  codec reads the floor before any entry, so nothing is misread.
- **The move** is a command to one running node, any one, that is not serving.
  For each shard at floor 1 it reads each index from CONTROL, writes its pieces
  at `replicated`, and commits. The others take the heads as they take any. A
  shard already at floor 2 is left alone, so stopping it and running it again
  is safe.
- **It keeps every candidate's dot and stamp** and cuts at a fixed 16 MiB, not
  the node's setting, so the same entry moved on two nodes gives the same
  bytes. A dot must never stand for two values. An LFS object keeps the piece
  size it has; only its names move into a list.
- **Heads of different floors are not merged**: the merge refuses with the
  reason. Today it would take the higher floor over entries of both forms
  (`repo/shard.cpp:309`), which must change. A node that was away at the stop,
  with pushes of its own, has the move run on it, and then merges.
- **Before the stop** every node is up and caught up on 0.1.2. The old claims
  in CONTROL are released only after every node is at floor 2.
- **The way back** is the backup, as for Dagda's own moves.

## Limits

| Limit | Value | git's equivalent |
|---|---|---|
| Names a record holds for one index or LFS object | **1** (the piece, or the list) | none; not a limit on the user |
| Names a list may hold | **65,536** (2 MiB): 1 TiB of index at 16 MiB a piece. 2^32 objects need 10,496 with SHA-1, 13,568 with SHA-256 | 2^32 objects in a pack or a multi-pack index |
| Bytes of one LFS object | a list of lists where one is not enough: two levels are 65,536 squared pieces, so none in practice | Git LFS has none |
| Bytes of one entry | **1 MiB**, from 512 KiB | none; ours alone |
| Pieces of one pack | 65,536, 1 TiB: to go (its own small change, no move) | none |
| Memory for a lookup or a walk | a bounded number of pieces, after step 6 | git maps the file |

The entry's bound, worked: the largest candidate is a multi-pack or
reachability index's, 80 bytes of value (id 32, length 8, piece size 8, name
32) and 32 of dot and stamp, 112 in all. The most candidates a slot may have is
4,096, so 458,752 bytes; its `seen` at most 4,096 authors of 24 bytes, 98,304.
Together 557,056: past 512 KiB, within 1 MiB. So no merge of these entries can
pass the bound, whatever the sizes of the indexes and LFS objects named.

## Tests, written first

Each is seen red before its code. The fixtures are the three-node simulated
store (`test/fixtures/sim_repositories.h`), with 1000-byte pieces.

Records (`repo_records_test.cpp`):
1. Every kind round-trips in version 2 with its `StoredBytes`; `decode_entry`
   refuses version 1 and `decode_entry_v1` refuses version 2; a length that
   does not fit its name's kind is refused.
2. One pack added on two nodes with different piece sizes merges to two
   candidates and is present once.
3. A slot of the most candidates and authors, of each kind with a
   `StoredBytes`, encodes within the entry's bound.
4. The LFS fault above: one object of the largest size of today, stored on both
   sides of a split, reconciles. Red on 0.1.2's code first, which also proves
   the fault.
5. A list round-trips; one too long, of another version, or whose count is not
   what the length takes is refused.

Pack store (`repo_pack_store_test.cpp`):
6. An index of several pieces, larger than `max_object_bytes` as injected, is
   read whole on a node that did not write it. This is the cap, gone.
7. A piece missing, of the wrong length, or changed fails the read, naming the
   index, and nothing is cached.
8. Two readers at once share one load.

Shard and claims (`repo_shard_test.cpp` and the claims' tests):
9. A commit that adds a pack introduces the index's pieces as DATA and no
   index as CONTROL; a removal and a purge leave no piece claimed.

Push and maintenance (`repo_push_test.cpp`, `repo_repack_run_test.cpp`):
10. The push that 0.1.2 refuses for its index is taken, and served by another
   node. 0.1.2's refusal test is changed to this, with its reason in the
   commit, not deleted.
11. A push to a node cut off from the others is taken where it holds the
   indexes, and refused with its reason where it does not.
12. A repack ends with one member of three gone for good, the pieces' majority
   being on the other two.
13. A repack stopped between its index's pieces and its commit leaves nothing
    named and nothing claimed.

Refill and the copy census:
14. A node whose DATA disk was replaced gets the index's pieces back, and the
    census counts them.

The move:
15. A store written by 0.1.2 reads the same after the move: every ref, every
    object, every LFS object, with the same dots and stamps. Nothing is left
    claimed in CONTROL but tree nodes.
16. Stopped after any shard, and between a shard's pieces and its commit, then
    run again on another node, it ends the same.
17. A node on 0.2.0 with one shard at floor 1 serves no repository and gives
    its reason; it serves once the last shard's head arrives, with no restart.
18. Heads of floors 1 and 2 are not merged; a node away at the stop, with a
    push of its own, keeps that push once the move is run on it.
19. The same entry moved on two nodes with different piece settings gives the
    same bytes.

By the piece:
20. A lookup reads the first piece, the pieces its search lands in and the
    entry's own, and no other: counted at a store that records its reads.
21. A large index served to several clients at once keeps the piece memory
    within its bound, and every answer is right.
22. A walk of it, and the writing of it, hold a fixed number of pieces.
23. A piece whose fields point outside the pack, the pack list or the table
    fails the read, naming the index.

The cache and the pack limit:
24. With a cache set, a node that owns no copy reads an index again after a
    restart without the network; with none set, nothing is kept.
25. A pack of more than 65,536 pieces is taken. Red first.

By gate:
26. Real `git` clones, pushes and fetches through each node, one node down.
27. The rehearsal measures and reports the largest LFS object and the largest
    pack in the copy of the live data.

An entry, a list and a piece of an index are a peer's bytes: the entry's fuzz
target takes version 2, and the list and the partial reader get their own.

## Order of the work

1. Records, the list and their merge (1 to 5).
2. The pack store's write and read (6 to 8).
3. The shard's operations and claims (9).
4. Push, maintenance, refill, census and LFS (10 to 14); `index_holders` and
   0.1.2's refusal go.
5. The move, its marker and the refusal to serve (15 to 19).
6. By the piece: lookup, walk, write (20 to 23).
7. The cache setting (24) and the pack limit (25), a commit each.
8. The gate (26), and a rehearsal on a copy of the live data before the stop
   (27).

## Decided (LDC, 2026-12-24)

Draft 2 is accepted, all of it for 0.2.0, after 0.1.2:
1. LFS objects take the same record change in the same move: one stop, not two.
   The shard that cannot be reconciled is the worse fault; test 4 proves it red
   first.
2. The on-disk block cache: a setting, off by default, with a size.
3. The 1 TiB pack limit goes, red first.

## Open

**Dagda**: whether 0.10.0 changes what `replicated` counts. Dagda will say.
