# Pack indexes as DATA, with a cache

A note for LDC and Tom to sequence, 2026-12-24. Paper only: nothing here is
built or run, and every statement about the code is from reading it (Ilmarinen
34ff020; Dagda's working tree, whose wire bounds are 0.8.6's).

**Recommendation**: keep each index as pieces of DATA, as a pack and an LFS
object are kept, its pieces named in the repository's record. It needs nothing
new from Dagda or Dannan. It closes one gap against Tom's storage order and one
cap that is a defect today (below).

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

git has no such limit, and large public repositories pass it. Not shown by a
run. It is in 0.1.1 and in 0.1.2's candidate. Cutting the index into pieces
removes it, in this layer; raising Dagda's bound would only move it.

## The change

1. **Record.** The pack, multi-pack and reachability entries carry where the
   index's bytes are, a `git::PackBytes` (length, piece size, piece ids), as an
   LFS entry does. An index is still named by the hash of its whole bytes, so
   what refers to a pack by name does not change, and a reader checks the
   joined bytes against that name. 32 bytes a piece: an index of 40 million
   objects is about 100 pieces, 3 KB in the record.
2. **Write.** Through `write_pieces`: `persisted` for a push, `replicated` for
   a repack, the levels their packs have already. `index_holders` and the
   roster majority go. An index is then as durable as its pack and no more,
   which is all it is worth: neither is of use without the other.
3. **Read.** `index()` and `reach()` keep their shape: one load for an id, then
   the cache in memory. The load reads pieces, a few at once, in place of
   `Control::get`. Dagda reads from this node's disk where it holds a piece,
   and from a peer where it does not.
4. **Claims.** The index's pieces go with the pack's in the commit's DATA
   claims. `ControlClaims` is left with the tree's own nodes. A purge releases
   them as it does a pack's.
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

## Tests first

- An index over 128 MiB, made with a small bound injected in place of the real
  one, is read on a node that did not write it. Fails today.
- A repack ends with one member of three gone for good, the replication set
  being on the other two.
- A push cut off from the others: taken where the indexes are held, refused
  with its reason where not.
- A piece missing or changed is refused by name, never served.
- The move: every repository reads the same before and after, and nothing is
  left claimed in CONTROL but tree nodes.

## To decide

1. **LDC and Tom: when.** Recommended: with the Dagda 0.9.0 and 0.10.0 move.
2. **LDC: the cap until then.** Recommended: refuse a push whose index is past
   the bound, saying why, rather than acknowledge one that no other node can
   read. It is a small change, and it makes the cap honest without lifting it.
   Whether it goes in 0.1.2 or the next patch is LDC's and Tom's to say.
3. **Dagda, to confirm**: whether a node keeps on disk a piece it fetched for a
   read, which decides how often a first read is slow.
