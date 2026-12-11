# Upgrading the live cluster from Dagda 0.7.0 to 0.8.4

The cluster skips 0.8.2 and goes to 0.8.4 (Lir, 2026-12-10). 0.8.3, which
converges after a heal in about a second where 0.8.2 may take minutes, will
have no debs. 0.8.4 is not tagged yet and its code may change: where this
says an answer was read from 0.8.3's code, it is read again on 0.8.4's tag
before the rehearsal, the disk and wire formats included.

0.8.5 follows 0.8.4 soon, with a fix for repair that sticks over a slow
link. If it is proven, the cluster goes to 0.8.5 and every 0.8.4 below reads
0.8.5 (Lir, 2026-12-10; `ACTIVE.md`, Decisions).

Dagda's answer of 2026-12-10, read from the code of both tags. Nothing was
run on a mixed cluster, and no test mixes the versions.

- **Contracts 7 and 8 talk.** The contract is checked between a program and
  the library it links, never between nodes; the messages did not change.
  Ilmarinen checks its own library only (`tools/ilmarinend.cpp:180`).
- **Going back is not safe.** 0.8.2 writes CONTROL debts into
  `state/ledger/owed-copies.bin`; 0.7.0 refuses the file, or cuts it short
  and loses DATA debts. A node goes back only by restoring a backup of its
  state directory, taken with the node stopped, and loses what it wrote
  since.
- **Convergence.** Registers and heads converge with maintenance running.
  CONTROL offers and claims made by a 0.7.0 node while another was away were
  never recorded: claim them again once all three run 0.8.4 (below). DATA
  copies are owed on disk in both; a claim on a peer that was away is not.

## Order

1. Try the whole of it, a restore included, on a throwaway cluster of three,
   on 0.8.4 only. Time how long a restarted node takes to settle: about a
   second is expected, and Lir is told before anything goes to Tom if not.
2. The two nodes the others do not dial first; the node the dial-out-only
   one dials last. Check whether the other two stay connected without it.
3. Each node: read the start time of Mimir's service there; then stop, back
   up the state directory, upgrade, start; then read it again. It must be the
   same: a Mimir that restarted stops the deploy before the next node.
   Keep the last one's outage under 30 s, or pause writes and leases: after
   30 s a lone node counts itself the majority.
4. Before the next node, on every node: all three active; in each space
   `head_holders_present` equals `head_holders`, `convergence.completed_epoch`
   equals `requested_epoch` and `claims_owed_commits` is 0;
   `repair.push_phase_complete` true and `repair.unsourceable` 0;
   `GET /api/v1/node/peers?expect=2` there with `caught_up` true and both
   `owed` counts 0 (0.1.1; asked of the node itself, not the balancer, with
   an administrator's token; the answer's `node` is checked). "Ready" means
   opened, not caught up.
5. With all three on 0.8.4, claim the indexes again, as below: one
   `POST /api/v1/node/claims` at one node, repeated while a space's
   `finished` is false, then `GET /api/v1/node/claims` with `complete` true
   at each of the three.

## The rehearsal

The script is written and not yet run. It is tried on 0.8.4 once its debs are
staged; the rehearsal that counts runs on the version 0.1.1 ships on. Three nodes, each its own debian:trixie container on one claimed
build node, on a docker network of their own, so the packages go in by apt
without touching the node's own. The custody root is given as a file in the
directory `CREDENTIALS_DIRECTORY` names, as systemd would
(`dannan/identity/key_custody.cpp:89`). What containers do not show, the
systemd unit and Mimir beside us, stays a check of the deploy itself.

1. Start all three on what is live: the staged `opt-new12` files
   (Dagda 0.7.0, Dannan 0.14.1). `init` once; a user, a token, repositories
   with enough pushes to make multi-pack and reachability indexes.
2. Roll each to the 0.1.1 package in the deploy's order, by the steps under
   "Order", with clones and fetches running through the other two. Record
   each node's outage, the failures clients saw and how long it took to
   settle (about a second expected).
3. Claim the indexes again; `GET /api/v1/node/claims` complete at each.
4. A slow link (Lir, 2026-12-10): what each node sends the other two held to
   25 Mbit/s, about 3 MiB/s, its clients not limited. Push 120 MiB, in files
   of 40 MiB, with all three up, then again with one node away. Each time every
   node must count three copies of every piece, and the times are recorded.
   Ilmarinen cuts a pack at the extent size (`repo/pack_store.h`), so no
   Dagda object it writes is larger than one extent.
5. A replaced disk (Lir, 2026-12-11), under the same limit: with every piece
   at three copies, one node comes back with an empty disk, its configuration,
   certificate and custody root kept, and every piece must be at three copies
   again. By Dagda's correction of 2026-12-11 ("To settle before it") this
   fails until Dagda's fix; whether it runs before then is Lir's.
6. Restore: back one node up stopped, push more, replace its state with the
   backup, follow `docs/install.md` as written, and show that it takes a new
   author, catches up, and that a push through it afterwards is whole at all
   three (`git fsck` of a clone from each).
7. Show the revert: a node back on the old files with its own backup, marked
   as any restored node is. Dagda 0.7.0 reads the mark as 0.8.x does: the
   lines that do are older than 0.7.0 and unchanged since (read, not tested).

## Restoring a node

The operator's steps are in 0.1.1's `docs/install.md`, "Restoring a node"
(on `feature/upgrade-claims`): no client on a restored node until
`GET /api/v1/node/peers?expect=2` passes (Lir, 2026-12-10). The rehearsal
runs those steps as written, and 0.1.1 is not released before they work.

- A node restored to an older state can issue again commit numbers it used
  after the backup. Keeping clients off does not prevent it: Dagda's own
  writes there (the lease space, a merge's reserved number) can do it too
  (Dagda, 2026-12-10, from reading the code).
- So, on the restored files and **before the node first starts**: an empty
  file named `author-chain-broken` in each directory under
  `/var/lib/ilmarinen/dagda/heads/` (18 on a live node, one level). At its first commit in each space the node takes
  a new author id, starts from 1 and removes the file; its earlier commits
  still count as its own. The code for it is in 0.8.2 already. Dagda's test
  of it passes in a whole suite on a build node (Dagda, 2026-12-10;
  `HeadsReplica.ANodeRestoredFromABackupRepeatsNoNumberOnceItsChainIsMarkedBroken`);
  its guide page ships after 0.8.4. The rehearsal tries it
  here, and checks the files are there before the start, with the owner and
  mode the service can remove.
- Then keep every client off it until it has caught up with its peers:
  before that it serves the backup's state.
- This covers one node restored into a cluster that carried on, not a whole
  cluster put back from backup.
- The test that it has (Dagda, 2026-12-10, and `docs/guide/caught-up.md`
  there): in every space, one `Heads::caught_up` answer at
  `Freshness::fresh` with `finished` and `caught_up` true, `peers_compared`
  2, and `behind` and `unheard` empty. Matching convergence epochs do not
  show it. `GET /api/v1/node/peers?expect=2` asks exactly that.
- Ilmarinen's own "ready" does not show it either: the gate passes a node
  that hears no peer, by design (`ilmarinen/node/caught_up_gate.cpp:78`).
  So a restored node would report ready and take pushes while alone; its
  balancer entry stays out of service until the test above passes.
- What no check can show: a write the node took while alone and lost with
  its disk is gone.
- Never start a copy of one node's state directory as a second node while
  the first runs: both would write as one author.

## Claiming the indexes again

Dagda's second answer, 2026-12-10, read from 0.8.3's code and not run on an
upgraded cluster. The call and our records were then read here too.

- **An offer is not enough.** It places the object on a peer and claims
  nothing there. Repair restores only what a node claims, and a new commit
  claims only what it introduces, not what it still names.
- **The call**, on a node that holds the index:
  `claims().retain(RetentionClass::control, ids, dot, writer, deadline,
  Claims::Scope::every_node)`. It sends each object before claiming it and
  owes an absent node the rest. The default scope, `everywhere`, stops at
  `metadata_write_copies` nodes.
- **The dot** is that of the commit that first named the index, never an
  invented one, which might never be released. Ilmarinen has it: each
  candidate of a pack, multi-pack or reachability slot carries its commit's
  dot (`ilmarinen/repo/records.h:107`), and that commit claimed the index
  (`ilmarinen/repo/shard.cpp:429`). A pack's id is its index's id.
- **The walk** is ours to write: Dagda has no call that does it for all a
  space names. Every repository's present packs, multi-pack and reachability
  indexes, grouped by dot, one call a group. Repeating a call is safe.
- **The proof.** Before a call, check that the node holds each id: one it
  neither holds nor can fetch is dropped without an error. After it,
  `claims().retained(RetentionClass::control, id)` on every node; only that
  proves the claim. `Control::copies(id)` shows who holds it.

- **A released claim cannot be made again under its dot.** The claim store
  keeps the release and refuses an add it has already seen removed
  (`dagda/contract/claim_store.h`, `release_observed`), until the object is
  gone and the release is pruned. Nothing has released ours (next section),
  so the walk stands; an id the proof still shows unclaimed after a claim
  may be this, and is not mended by claiming again.

## When the walk must run

Dagda's third answer, 2026-12-10, from 0.8.3's code; no test covers an
unclaimed CONTROL object being left alone.

- Nothing on 0.8.3 frees an unclaimed index or tree node while Ilmarinen
  registers no `ReachabilityProvider`, and it registers none. So the walk
  need not come first after the roll. Its deadline is before Ilmarinen
  registers one, or moves to a Dagda that collects its spaces without one.
- The collector does run here, since the directory is a register space. Read
  in Dagda's code: it sweeps no CONTROL without a provider's epoch; it
  releases a claim only where the directory's clock covers the claim's dot,
  and each space's replica has its own random author id, so never a
  repository space's; and it frees DATA only once a claim made on that node
  has been released. Packs and LFS pieces are safe by the same rule.
  Dagda confirmed this for 0.7.0 and 0.8.3, from the code. Dagda's
  test of it passes at 5fc3567e, in 0.8.4's gate
  (`NodeHeads.ATreeSpaceBesideARegisterSpaceKeepsWhatItNamesWithNoProvider`):
  a tree space beside an open register space keeps the objects its head
  names. It is one node on one version; a cluster upgraded from 0.7.0 is
  the rehearsal's to show.
  State written before Dagda's random authors could share an
  id between spaces; ours was first made on 2026-12-02 by Dagda fc97bdc,
  which has them.
- The heads' tree nodes have the same gap: adopting a head claims nothing.
  The same walk can cover them: list the current head's nodes
  (`TreeShape::collect_nodes`) and claim them with `every_node` under the
  latest commit's dot we hold that the head's clock covers. A dot the clock
  does not cover would never be released.

## To settle before it

- The three checks above are written for 0.1.1 and their tests pass on
  Dagda 0.8.2, on `feature/upgrade-claims`; they run again after the repin.
- **A lost copy of a pack piece may not be made again at all** (Dagda's
  correction, 2026-12-11, from reading, no test yet; it replaces the advice
  in the next point). Repair counts only what a registered provider lists or
  a register's `refs` names. Our repositories are tree spaces and we register
  no provider on any branch. A push's own third copy is still paid, by the
  thread for owed copies, and a node reads a piece it lacks from a holder.
  So: do not count on a replaced disk refilling, and never replace two in
  turn. The fix is Dagda's; we write no provider and no claims to get round
  it. Asked of Dagda, for 0.8.4: whether a claim feeds repair, since each
  commit of ours claims its pieces and indexes (`ilmarinen/repo/shard.cpp:429`),
  which its reading had missed; whether "repair restores only what a node
  claims" (above) is wrong; and how an emptied node gets a space's nodes.
- The fault in repair on a slow link (Dagda, read from its code): one 16 MiB
  object that two nodes lack costs more credit than a link below about
  6.4 MiB/s banks, so its repair sticks; lacking on one node it does not. A
  new push does not depend on it: its third copy is paid from the journal of
  owed copies. Left to it are copies lost later, objects written before the
  journal, and debts lost with the writer's disk.
- Our objects from before the journal: the live nodes ran Dagda snapshots
  without it from 2026-12-02 to 2026-12-03, 15:54Z (journal: Dagda 7ebf5dd0,
  before 0.6.0), and nearly every repository now there was copied in between
  15:32Z and 15:42Z that day. Counted on 2026-12-11 at
  00:04Z, read-only, at site A: 123 repositories, 1394 pack pieces, every one
  at three copies on three nodes; nothing absent, unanswered or owed by that
  node. Not counted: one small repository of that copy (96 KB), whose id was
  not kept and which the API cannot find by name; the first test
  repositories of 2026-12-02 and 03; and what the census does not cover, the
  CONTROL objects and Git LFS (stored on 0.7.0, with the journal).
- The known limit in 0.1.1's release notes waits for Dagda's answer: agreed
  with Lir as copies lost on two nodes, it may be any copy lost after its
  push was spread.
- That the claim on the tree nodes works as read: the rehearsal shows it.
- Dagda 0.8.4: tagged, and its debs staged. Dagda is still explaining a
  heal that took 24 s on a build node. Lir says when they are staged.
- A restore on a live node waits for the rehearsal; Dagda's own test of it
  passes.
- Tom's word for the deploy itself.
- The standing rules for those nodes hold: never two down at once, an armed
  revert and a proven fresh login. Other services there keep live data in
  memory, so only `ilmarinend` restarts.
