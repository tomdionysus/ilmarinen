# Upgrading the live cluster from Dagda 0.7.0 to 0.8.5

The cluster goes straight to 0.8.5 (Lir, 2026-12-11), skipping 0.8.2 to
0.8.4. From 0.8.3 a heal converges in about a second, where 0.8.2 may take
minutes. 0.8.5 is not tagged yet: where this says an answer was read from
0.8.3's or 0.8.4's code, it is read again on 0.8.5's tag
before the rehearsal, the disk and wire formats included.

Dagda's answer of 2026-12-10, read from the code of both tags. Nothing was
run on a mixed cluster, and no test mixes the versions.

- **Contracts 7 and 8 talk.** The contract is checked between a program and
  the library it links, never between nodes; the messages did not change.
  Ilmarinen checks its own library only (`tools/ilmarinend.cpp:180`).
- **Going back on the upgraded store is not safe.** 0.8.x writes CONTROL
  debts into `state/ledger/owed-copies.bin`, and 0.7.0 refuses the file, or
  cuts it short and loses DATA debts. Paying a debt appends another such
  record, and the file is rewritten only past 1,024 of them, so on 0.8.0 to
  0.8.4 one debt ever made is enough, whatever `owed.control` says (Dagda,
  2026-12-11, read and not run). 0.8.5 rewrites the file when the last one is
  paid, at once if it then holds 1,024 DATA debts or fewer, otherwise at a
  later payment or the next open; that may make a second way back, unproven
  (rehearsal, 8). The way back is therefore the backup of the node's state
  directory, taken with the node stopped before the roll: it does not open
  the upgraded store, and it loses what that node alone wrote since.
- **Convergence.** Registers and heads converge with maintenance running.
  CONTROL offers and claims made by a 0.7.0 node while another was away were
  never recorded: claim them again once all three run 0.8.5 (below). DATA
  copies are owed on disk in both; a claim on a peer that was away is not.

## Order

1. Try the whole of it, a restore included, on a throwaway cluster of three,
   on 0.8.5 only. Time how long a restarted node takes to settle: about a
   second is expected, and Lir is told before anything goes to Tom if not.
2. The two nodes the others do not dial first; the node the dial-out-only
   one dials last. Check whether the other two stay connected without it.
   Read on 2026-12-11: those two hold connections to it only, none to each
   other. Before it is stopped, settle whether they can reach each other
   without it, and how long they may stand alone (3 below); read the
   connections again before and after its restart.
   Read on every node that it resolves our apt repository before the roll.
   A systemd reload on a node starts an armed timer's count again: read the
   revert's due time after any other change there.
   Before the first node is stopped, on all three: the free space of the disk
   that holds `/var/lib/ilmarinen`, written down, and no "no space left" error
   in `ilmarinend`'s log (Lir, 2026-12-11). In Dagda to 0.8.4 a journal write
   that fails midway on a full disk leaves its part in the file; claims
   recorded behind it are acknowledged and cut off at the next open, so their
   objects can be collected. A node whose log shows such an error is **not
   restarted**, and Lir is asked. The mend is in 0.8.5.
3. Each node: read the start time of Mimir's service there; then stop, back
   up the whole state directory, `/var/lib/ilmarinen`, DATA and CONTROL
   stores included, upgrade, start; then read it again. It must be the
   same: a Mimir that restarted stops the deploy before the next node.
   Write down the time of the stop: the backup's 30 days count from it.
   Keep the last one's outage under 30 s, or pause writes and leases: after
   30 s a lone node counts itself the majority.
4. Before the next node, on every node: all three active; in each space
   `head_holders_present` equals `head_holders`, `convergence.completed_epoch`
   equals `requested_epoch` and `claims_owed_commits` is 0;
   `repair.push_phase_complete` true and `repair.unsourceable` 0 (these two
   are about the directory's objects only);
   `GET /api/v1/node/peers?expect=2` there with `caught_up` true and both
   `owed` counts 0 (0.1.1; asked of the node itself, not the balancer, with
   an administrator's token; the answer's `node` is checked). "Ready" means
   opened, not caught up. Dagda's own figures here are shown by no route of
   ours yet; 0.1.1 is to add them, and no step rests on one nobody can read.
   Both owed counts at 0 let the roll go on. They are not proof of three
   copies (Lir, 2026-12-11), since they do not show:
   - a debt cut from the journal: 0.7.0 cuts it without a log line at a
     frame over 256 bytes;
   - a debt never written: the write stands, and only a warning is logged;
   - a CONTROL offer 0.7.0 made while a node was away, which it never
     records;
   - a copy lost after it was made: a lost disk makes no debt;
   - what another node owes: each answers for itself.
5. With all three on 0.8.5, claim the indexes again, as below: one
   `POST /api/v1/node/claims` at one node, repeated while a space's
   `finished` is false, then `GET /api/v1/node/claims` with `complete` true
   at each of the three.
6. The refill on each node in turn, as the next section says. The upgrade is
   not finished, and no backup is let go, until it has passed on all three.

## The copies, from now until the refill has passed

Lir, 2026-12-11. No count on the live build covers Git LFS: its copy census
walks packs only, and no other call reports copies. A push or an LFS upload
is acknowledged with one copy on disk (design 4.4), the others owed. So an
LFS piece may be short now, and one node may hold the only copy. A CONTROL
object may be short too: 0.7.0 never records the offers it made while a node
was away. Nothing makes such a copy later: repair on 0.7.0 sends none of our
pieces to a peer, since no provider names them (Dagda, by reading, not run),
and fetches back only what a node has itself claimed and lost. A copy neither
made by the write nor recorded as owed stays missing. The refill on all three
nodes is what makes it good. Until step 6 has passed on all three:

- All three backups are kept, each of its node's whole store. None is deleted
  or overwritten. Room for them is checked before the roll.
- No node's store is emptied, replaced or moved to another disk, and no node
  is retired.
- A node that must go back to its backup has the store it had set aside and
  kept, not deleted: it may hold the only copy of something.

**Step 6.** At each node in turn, asked of the node itself:

1. `GET /api/v1/node/peers?expect=2` with `caught_up` true. The refill takes
   the names, the LFS entries among them, from the node's own view of each
   shard's replicated tree, not from what that node took in. A node that is
   behind can lack an entry, and its refill would then be complete and still
   miss the file.
2. `POST /api/v1/node/refill`. It passes only with `complete` true and nothing
   in `missing`, `unvisited` or `unlisted`; it is repeated until it does.
   The first answer's `fetched` and `named` are written down: they say what
   was short. 0 fetched proves nothing without the rest.
3. `named` is compared across the three nodes, with no pushes between. A
   difference means one had another view of the trees: stop, and compare the
   heads space by space.

**How long a backup stays good** (read on 2026-12-11, not run). It is used for
two things, and each has its own limit:

- *To start a node from it* (the way back, or the recovery below): **less than
  30 days from the moment that node was stopped for it**, and the sooner the
  better. A removal is kept as a record for 30 days, in the directory (Dagda's
  tombstone window, the default, `ilmarinen/directory/directory.cpp:95`) and in
  a repository (`deletion_window_ns`, `ilmarinen/repo/records.h:85`). Past that
  the peers may have dropped the record, and a state that still holds the
  entry can bring it back: a removed account, SSH key, token or ref. It can
  only if the state has commits the peers never saw: made just before the
  stop, while cut off, or after the start and before it caught up (Dagda, by
  reading). Which case it is cannot easily be told, so the rule is the age,
  counted to the moment the node has caught up. Nothing in Dagda or here
  checks it: whoever restores does. At 30 days such a backup is no longer a
  way back, whatever the refill says.
- *To keep the only copy of a piece*: no limit. It is kept until the refill
  has passed on all three, past 30 days too.

*Where the state is too old to start from* (Dagda's advice, 2026-12-11; **not
rehearsed**, so not in `docs/install.md`): keep the old state aside, start the
node with an empty one while its peers are up, up to date and between them
hold everything, let it catch up, then run our refill there. Never for the
only node, nor where every node has been off that long. On a live node, not
before Lir and Tom have agreed to it.

**No live node is restored from a backup or a disk snapshot without asking
Lir, and not before the rehearsal has shown it** (Lir, 2026-12-11). A restored
node counts its commits on from the backup's number, and its peers drop
without an error those under numbers they have seen. The remedy is the mark:
an empty file `author-chain-broken` in every space's directory under `heads/`,
made while the node is stopped, before its first start from the copy. It is in
`docs/install.md` and in every restore of the rehearsal script.

Dagda ran it on 0.5.0, 0.7.0, 0.8.2 and 0.8.5's code (2026-12-11, told by
Dagda and Lir): nothing was lost with the mark. Without it, acknowledged
writes go at every node, the never restored ones too. In a space that merges
by the clock, by the commits lost with the copy against those made since:

| Lost with the copy | Made since | What goes |
|---|---|---|
| 3 | 1 | the write made since the restore |
| 2 | 2 | both sides' |
| 1 | 3 | the write from before the restore |

Our repositories have their own merge, which keeps a key that only one side
wrote; a key written on both sides is not safe, and the merge is asked only
at equal counts. Dagda did not run it with that merge. The rehearsal shows the
mark, and the loss without it, on ours (12 below). Dagda 0.8.6 brings a guard
of its own, and no node is started from a copy without the mark before it.

One more rule (Dagda, Lir): a node's id is never changed while its store is
kept. The id is the file `node-id` in the state directory; it does not follow
the host's name.

**What going back loses.** Every write that node acknowledged after the backup
and that no other node holds. It grows with every push, so a node that fails
its checks goes back at once, before any client is sent to it, not after a
day's use. Where the node can still run, first wait for both `owed` counts at
0 on it, with the limits on those counts given in step 4 above. Its own
upgraded store is set aside and kept.

**A piece missing everywhere.** Stop, and look in the three backups before
anything else. There is no way to take one piece out of a backup. The way
there is comes from reading and is **untested until the rehearsal has passed**
(10 there): the node whose backup holds it has its
store set aside and the backup started in its place, by "Restoring a node"
below, and the refill at the other two then fetches the piece from it. Before
that, the refill runs at the other two, so that what only the set-aside store
held has spread. Afterwards it runs at the restored node.
Then, at the restored node, `POST /api/v1/node/claims`, again while a space's
`finished` is false. The recovery is over only when `GET /api/v1/node/claims`
says `complete` at all three ("The claims a restored node lacks").

The rehearsal's `refill` case shows step 6 for an LFS file: 20 MiB, two
pieces, stored through another node, then read from the emptied and refilled
node with its peers stopped. The node keeps its state, so its own claims may
bring some pieces back first, and the
script does not say which the refill itself fetched.

## The rehearsal

The script is written and not yet run. It runs once, on
0.8.5, when 0.1.1's packages exist. Three nodes, each its own debian:trixie container on one claimed
build node, on a docker network of their own, so the packages go in by apt
without touching the node's own. The custody root is given as a file in the
directory `CREDENTIALS_DIRECTORY` names, as systemd would
(`dannan/identity/key_custody.cpp:89`). What containers do not show, the
systemd unit and Mimir beside us, stays a check of the deploy itself.

1. Start all three on what is live: the staged `opt-new12` files
   (Dagda 0.7.0, Dannan 0.14.1). `init` once; a user, a token, repositories
   with enough pushes to make multi-pack and reachability indexes. Then
   `piece`: the Git LFS file of 10, stored before the first roll so that each
   roll's backup holds it, its large piece seen in all three stores.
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
5. A replaced disk (Lir, 2026-12-11), under the same limit, both ways (Dagda):
   `kept`, where a node loses its DATA directory and keeps its state, and
   `lost`, where it loses both. Its configuration, certificate and custody
   root stay. It records, and gates nothing in 0.1.1: whether the copies come
   back by themselves in 15 minutes, what the claims call brings, whether
   every node serves a whole clone, and the copies after those clones.
6. Restore: back one node up stopped, push more, replace its state with the
   backup, follow `docs/install.md` as written, and show that it takes a new
   author, catches up, and that a push through it afterwards is whole at all
   three (`git fsck` of a clone from each). Three writes are also made straight
   after the start, before it has caught up, and looked for at all three; so
   they are on the way back in 7.
7. The first way back, the one the deploy uses: a node back on the old files with its own backup, marked
   as any restored node is. Dagda 0.7.0 reads the mark as 0.8.x does: the
   lines that do are older than 0.7.0 and unchanged since (read, not tested).
8. The second way back, tried apart from the first (Lir, 2026-12-11), to
   write. Unproven: Dagda says by reading, its tests not yet run, that 0.7.0
   opens a store 0.8.5 upgraded when nothing is owed. From the live files,
   upgrade to 0.8.5 and push with one node away, so the others owe it copies.
   - With the debt outstanding: stop a node that owes, keep a copy of its
     state, start the live files on it. 0.7.0 should refuse the store and
     lose nothing: 0.8.5 started on it again still owes the same and reads
     everything.
   - With nothing owed: bring the absent node back, wait until `owed.data` and
     `owed.control` in `GET /api/v1/node/peers?expect=2` are both 0 at the node
     that goes back, stop it, keep a copy of its state, start the live files on
     it and read everything.
   By reading 0.7.0 (`owed_copies.cpp`, `sealed_journal.cpp`), not run: it
   refuses a CONTROL debt whose frame is 256 bytes or less, naming the file
   and changing nothing; at a longer frame it cuts the file there with no log
   line, loses every debt after it, and opens. A frame of ours is about 107
   bytes and a space's name, so the refusal is expected. The script calls it
   a refusal only on 0.7.0's own reason in the log, and compares the debt.
   Record what 0.7.0 does each time. Never back to 0.8.1 to 0.8.4. It must be
   known before the deploy goes to Tom. Dagda's step by hand for stores
   0.8.0 to 0.8.4 left (both owed counts 0, the node stopped, `owed-copies.bin` moved aside) is
   not for this deploy and is tried only if it costs little.
9. The refill: one node's stores emptied, the 0.1.1 command run there, and
   every piece shown in that node's own store with its peers stopped.
10. A piece missing everywhere (Lir, 2026-12-11): `lost`, run after 3 and
    before 8 at that node. The backup is the one the node's roll took, by
    0.7.0, as in life: an old store, marked as restored, started on the new
    files beside two upgraded nodes ahead of it, which no other case shows.
    More is pushed, then one piece of `piece`'s file removed at all three.
    First shown: no node serves the file, and the refill at each reports that
    piece missing and no other. Then the recovery above, word for word. It
    passes when the file's sha256 is right read from each node with its peers
    stopped, what was pushed after the backup is on all three, the refill is
    clean with `named` equal on all three, and fsck is clean. The restored
    node's claims are printed, the claims are made again there, and
    `GET /api/v1/node/claims` must then say `complete` at all three. A
    failure is a finding, not a case to adjust.
11. A full server, on the new files: every figure of `GET /api/v1/node/peers`
    has a value, the one of requests in flight rises to the limit, and the
    node's log accounts for as many refusals as the client was answered with
    503. No figure counts refusals.
12. The mark, shown by what it prevents (Dagda's way, Lir's conditions,
    2026-12-11), for one node, `marked` and then `bare`, last of all since
    `bare` loses writes on purpose. A copy of the node's state, 24 more writes
    through it, all three stopped, the copy put back, the node started alone,
    its peers shown down before and after three writes it acknowledges; then
    the peers start, and nothing is counted until each node has the 24 and its
    own list of branches is at rest; the lists may differ, since a node that
    keeps what its peers dropped is the loss itself. A write counts as lost
    only if it is still missing after 120 tries a second apart. `marked` must
    have all three writes everywhere, equal lists and the strict check.
    `bare`, the same but for the mark, must have lost at least one, or the
    fault was not shown; its strict check is recorded, not judged. On the
    live files too, since the way back is to them. On every cluster all
    `marked` runs come first and `bare` last, with nothing after it, no
    upgrade and no way back: so two clusters for `bare`, one on the live
    files and one on the new, neither the one that proves the upgrade (Lir,
    2026-12-11). The result of `bare` is reported as it comes.
11. The count of CONTROL objects (below): `count`, against the ids the
    repositories list, once while the daemon writes and once with it stopped,
    then on a copied store with one object left out. If no compaction is seen
    during the first, counting through a real one stays unproven, and the
    script says so.

If 4 or 5 stands still on 0.8.5, that is a finding for Dagda, and no limit is
raised (Lir, 2026-12-11). It is not repair that fills them: the copies come
from the write's second copy and the retry of the copies owed. Dagda's fault
of a repair blocked for want of credit does not arise for our pieces, on
0.7.0 or 0.8.5: credit is asked only for what the inventory names.

**What repair does for us, and a known limit of 0.1.1** (Dagda's reading of
0.7.0; 0.8.5 read here at f032a3cb; neither run):

- On 0.7.0 the survey and the sending need a registered provider
  (`dagda/node.cpp:735`, `ledger/collector.cpp:126`). We register none, so
  they never start on a live node.
- On 0.8.5 a register space is a source too (`Node::reachability_present_locked`),
  so the inventory holds the directory's own objects. It holds no pack piece,
  no LFS piece and no index: the shard spaces are not register spaces, and no
  register names them. Repair sends none of them to a node that lacks them.
- **So after the upgrade too, a replaced node gets its pieces only by the
  refill**, until a release on Dagda 0.8.6. A node that keeps its state also
  fetches what it has itself claimed.
- Repair's figures and its warnings therefore say nothing of our pieces. Its
  counters, its credit gate and both warnings of `visit.sh` ("cannot source an
  object", "a local object it cannot read back") are written by the step that
  works from the inventory. The figures in 0.1.1 leave them out. The owed
  counts are what tells, with the refill's own report.

The script runs only on a build node. It refuses a live node by name, by
address and by what is installed, before it does anything. A dry run with
stand-in commands tried every command against each live name and address, and
all were refused; `replace` and `restore` changed only the node
they named.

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

### The claims a restored node lacks

Read on 2026-12-11 in Dagda's release/0.8.5 (f032a3cb); no test of it yet.

- **They do not come back by themselves.** A commit's claims are offered to
  the other nodes by the node that made it (`dagda/heads/spaces.cpp:39`),
  and only one a node was away for is owed and paid when it returns. One the
  node took after the backup and then lost with its disk is owed by nobody,
  and accepting a head claims nothing.
- **So the recovery has a step, after the refills:**
  `POST /api/v1/node/claims`, repeated while a space's `finished` is false,
  then `GET` with `complete` true at each node. One node is enough, if it has
  caught up and the others are present: it claims on every node, and an
  absent one is owed the rest. We run it at the restored node.
- **The collector takes nothing meanwhile**, so the step's place is not
  urgent. With no `ReachabilityProvider` registered there is no CONTROL
  epoch, and without one no CONTROL is removed
  (`dagda/ledger/collector.cpp:306`); DATA goes only if it was claimed on
  that node and every claim has been released (`dagda/node.cpp:727`), never
  because a claim is missing. Ilmarinen registers no provider.
- **An old claim the backup holds is not released either**, so it leaves no
  gap where the node knows only a released claim. The collector does run for
  DATA: the directory is a register space. Its inventory does not name our
  pack or LFS pieces, since the shard spaces are not register spaces
  (`dagda/heads/register_reachability.cpp:79`) and our entries give no
  references (`ilmarinen/repo/shard.cpp:81`). What keeps them is that their
  claims are never released. Dagda's reading, 2026-12-11: the release clock
  lists the authors that register spaces' heads name, and a shard's author is
  drawn at random (in a store made by 0.5.1 or later), so it is not in the
  clock at all. Where an author is listed, as in a store made by 0.5.0 or
  before, every author a usable shard head lists, and every node known,
  stands at zero (`register_reachability.cpp:89`, `:255`). It follows that
  Dagda 0.8.5 reclaims no DATA of ours at all, deleted repositories' included.
- **Nor did 0.7.0 release any**, by Dagda's reading of it (06bae9cb), not
  run: it has no collector over register spaces, and with no provider its pass
  drops the collector and returns (`dagda/node.cpp:766`). Its other ways to
  take DATA away do not reach ours: repair drops a local copy only if it is
  unclaimed there, the node is no keeper of it and the full number of keepers
  hold it; a delete from a peer refuses a claimed object, and nothing sends
  one; and a host's own `Objects::remove` is not called. Searched here on
  2026-12-11: neither the live build nor develop calls it or registers a
  `ReachabilityProvider`. So a piece cannot have been released before the
  backup and named again after it. The backup is still copied into place,
  never moved, and kept until the refill is complete at all three.
- **What the step does not do:** it claims no DATA, and the check reports
  none. A restored node holds the pieces pushed after its backup without a
  claim. They are safe from the collector, but if that node loses them
  again, Dagda's walk does not bring them back there; a refill does.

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
  A store first written by Dagda 0.5.0 or earlier is not safe: its spaces
  could share an author, and the collector can then delete DATA. Dagda ran
  it on 0.8.4's code (2026-12-11): with one author shared the DATA object
  was deleted; with claims under the node's id beside a register space,
  claims were released wrongly; with an author for each space nothing was
  lost. No test has run on a store an old version wrote. The fix is for
  0.8.5. Ours is not one: all three were made once, on
  2026-12-02, by Dagda fc97bdc (0.5.1-19), which has the fix (a1521408).
  That is from the record, the library kept from that install and git, not
  from reading the stores.
- No register of ours names an object, and no pack piece counted on
  2026-12-11 is named by two repositories. Nothing in production removes a
  pack; maintenance only replaces the multi-pack and reachability indexes.
- 0.7.0 ran no collector for us; 0.8.1 and later do. Dagda is testing a
  register space beside a tree space with no provider; 0.1.1 waits for it.
- The heads' tree nodes have the same gap: adopting a head claims nothing.
  The same walk can cover them: list the current head's nodes
  (`TreeShape::collect_nodes`) and claim them with `every_node` under the
  latest commit's dot we hold that the head's clock covers. A dot the clock
  does not cover would never be released.

## To settle before it

- The three checks above are written for 0.1.1 and their tests pass on
  Dagda 0.8.2, on `feature/upgrade-claims`; they run again after the repin.
- **What brings a lost copy back** (Dagda, 2026-12-11, read on 0.8.4's tag,
  no test yet; 0.7.0 not read). Two mechanisms:
  - Repair's survey counts copies across the cluster, but only of what a
    provider or a register's `refs` names: of ours, nothing.
  - The claim walk, on each node, fetches what that node's own state claims
    and it does not hold, DATA and CONTROL. Our commits claim their pieces
    and indexes (`ilmarinen/repo/shard.cpp:429`), on the committing node and
    up to `write_copies` holders; whether every holder of a third copy has
    a claim is not established, and one without does not restore its copy.
  - So a lost DATA directory with the state kept should refill, perhaps not
    wholly. With the state lost too, the claims went with it: no DATA comes
    back by itself. Tree nodes come with the heads that change them, others
    when read. `POST /api/v1/node/claims` at that node should bring its
    indexes and tree nodes and their claims, and no DATA.
  - On the live nodes both are under `/var/lib/ilmarinen`: a lost disk is the
    second case.
- The copies now there: counted on 2026-12-11 at 00:04Z, read-only, at site
  A: 123 repositories, 1394 pack pieces, every one at three copies; nothing
  absent, unanswered or owed by that node. Most were stored before Dagda's
  journal of owed copies. Not counted: one small repository (96 KB) whose id
  was not kept, the first test repositories, the CONTROL objects and Git LFS.
- **After a lost disk, a clone and fsck proves nothing about copies.** Until
  0.8.6 the recovery step is Dagda's `ensure_local` at that node for every
  piece, DATA and CONTROL, each false reported (Dagda, 2026-12-11). It makes
  no claim, so a second loss is not repaired. A fetched copy goes to the
  store: Ilmarinen sets no block cache and Dagda's default is none. 0.1.1's
  `POST /api/v1/node/refill` does it.
- **Counting the CONTROL objects before the upgrade.** `has(id)` cannot be
  asked of a live node: 0.7.0's build has no call for it, and the store's
  lock keeps out a second process. The ids are in the clear in the pack
  records' headers and the loose files' names under the state's
  `metadata-objects`, so a read-only script can compare them with the 1586
  ids saved by the count, with no restart. It shows a record is there, not
  that it opens. Nothing runs on a live node without Lir's word. Dagda
  confirmed the reading from 0.8.4's code (not run; 0.7.0's files not
  compared) and gave four rules:
  - packs in ascending sequence, records in file order; the last put or
    remove decides, a touch changes nothing; skip names holding `.tmp` or
    starting `.compact-`;
  - check each header's SHA-256; at a bad one search on for the next that
    decodes, and only with none is it a torn tail; a last record whose
    payload runs past the file's end does not count;
  - an id is there if a pack says so or its loose file is there and not
    empty; a remove in a pack does not hide a loose file;
  - on a live node a compaction may remove a listed pack: list again and
    start over.

  The script is written and Lir has approved it for the rehearsal only. Its 15
  tests pass, on stores made up from the format's description; it has not
  yet read a store a daemon wrote. The 1586 ids are the `uncounted` ones of
  the 123 copy answers; an index made since is not among them, and one
  replaced since may rightly be gone, so an absent id is checked against a
  fresh list first. Python's own exit code for an unexpected error is the one
  that says an id is absent, so a result counts only with its JSON answer. One read-only visit comes just before a live count, on
  Lir's word: whether python3 is there, the store's size, the room for the
  backup, and how many of the store's warnings the log holds.
- Extent size, which must be the same at every node (Lir): it is. Ilmarinen
  has no setting for it (`node/settings.cpp:137`, `store_options`), the three
  nodes run one build and their storage settings are the same, so each has
  Dagda's default, 16 MiB, which no commit changes from 0.7.0 to 0.8.4. Read
  from the code and the configurations kept here, not on the nodes.
- That the claim on the tree nodes works as read: the rehearsal shows it.
- Dagda 0.8.5: tagged, and its debs staged. Dagda is still explaining a
  heal that took 24 s on a build node. Lir says when they are staged.
- A restore on a live node waits for the rehearsal; Dagda's own test of it
  passes.
- Tom's word for the deploy itself.
- The standing rules for those nodes hold: never two down at once, an armed
  revert and a proven fresh login. Other services there keep live data in
  memory, so only `ilmarinend` restarts.
