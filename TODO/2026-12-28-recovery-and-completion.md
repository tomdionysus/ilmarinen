# Recovery and completion: Ilmarinen on the rewritten Dannan and Dagda

2026-12-28, draft 1, for Tom. A plan only: no code is written from it until he
says so. His order: "Plan to recover any reusable code, and to complete the
project with Dannan and Dagda as they will be after the rewrite. Talk to their
agents." Dannan and Dagda both answered on 2026-12-28, and each has checked its
part of section 3 against its code; their corrections are in.

"The rewrite" is the cluster model of 2026-12-25: Dannan's membership and
agreement core (`2026-12-26-cluster-design.md` in Dannan's TODO, contract 2,
shipping whole as Dannan 0.16.0) and Dagda's half on it
(`2026-12-26-cluster-design-dagda-half.md`, contract v10). Ilmarinen's reading
of that model is `2026-12-26-cluster-model.md` here, which stands; this file is
what it lacks, and the order of work.

## 1. Why the forge failed, as requirements

The concept is right and stays (Tom, 2026-12-27): a write is accepted by the
node that receives it and copied to the others later. The failure was that
"later" was not a guarantee. On the live nodes (Dagda 0.7.0) copying was tried
once, near the write; what that missed could be forgotten, and nothing went
back for it. Each cause is turned into a requirement, and each requirement has
a test that fails without it before any code is written.

| # | Cause, proved by reading or on the live nodes | Requirement |
|---|---|---|
| R1 | A pack index was offered once to the nodes present; the shortfall was known to us and dropped (`repo/pack_store.cpp`, `write_index`). | Every acknowledged object, of every class, has a durable record of the copies it is still owed, kept until they exist. Nothing is offered "once". |
| R2 | A copy was owed only to members the writer knew: a node away, unknown, opening or joined later was owed nothing. | What is owed is worked out from the agreed member list and the class's copies, not from who is in reach. |
| R3 | The fourth node was called ready when its refs had caught up; it lacked 45,101 of 92,706 index objects. | A joiner is filled with what predates it, by the store, with no read and no operator; it is not ready until then. |
| R4 | Repair needs to be told what is live. We registered nothing, so it had no list to check. | The shard space is declared so that its values say what they reference, and the store repairs and collects from that. A copy's safety never hangs on the host having declared anything. |
| R5 | The copy census left out indexes and LFS; readiness followed heads only; no status said what a node owed or lacked. | One figure per repository and per node: copies held against the copies configured (never against what the nodes in reach could hold), for every class. Ready, the census and the admin screens read that figure. |
| R6 | Superseded indexes were never collected; three control stores reached their 4 GiB limit and pushes failed. | Collection runs in ordinary use and is gated like any other function. Store limits are warned of long before they refuse a push. |
| R7 | The mend for R1 existed (Dagda 0.8.0, 2026-12-06) and never reached the live nodes; the live line (0.1.x) and `develop` had parted by 64 conflicts. | One line of development. What is installed is a tag of `main`; an upgrade path is proved before each release; a known fault in what is installed is a stop, not a note. |
| R8 | Real repositories were on the cluster before any of this was proved; there was no other copy by design. | No repository whose only copy would be the forge goes on it until the gates of section 5 hold. Until then it mirrors, and the mirror is compared. |

Not a cause, and not to be "fixed": accepting a push on one node.

One thing in our own new design repeats the fault and is changed by this plan:
`2026-12-26-cluster-model.md`, "Objects by class", has a push write its pieces
`one_node` and says nothing of what makes the other copies. It is to say which
call of Dagda's owes them (R1, R2), and the port's answer is to carry what is
still owed, so `PackStore` can report it and never drop it. Pack indexes
become DATA in a class of their own (Dagda's advice), so the same debts and
the same repair cover them; only the shard trees stay CONTROL.

## 2. What is recovered

`develop` (a41c371) is the base: about 46,000 lines of product code and 30,000
of tests, 1255 tests passing on Dagda 0.8.6. The live line (0.1.0 to 0.1.3) is
not merged; what it mended is taken from it by reading, not by merge.

**Kept as it is** (no call on Dagda; proven by its own tests and fuzz targets):

| Part | Lines | What it is |
|---|---|---|
| `git/` | 2,800 | objects, trees, commits, packs, deltas, pack indexes, ref names, `.gitmodules` |
| `protocol/` | 1,400 | pkt-line, protocol v0 and v2, upload-pack and receive-pack requests |
| `repo/` readers and builders | about 6,000 | the object walk, fetch pack building, the received pack's checks, reachability index and bitmaps, object reader, snapshot, pack sender, ls-refs, README reader, spool |
| `lfs/`, `auth/`, `access/`, `limit/` | 1,000 | LFS batch, tokens, sign-in, access rules, call limits |
| `http/` | 1,700 | the smart HTTP git service, bodies, the outbox |
| `api/` | 2,400 | the REST service and its model |
| `cli/` | 15,000 | `ilm`, with its jq, templates and pager |
| `ssh/` (on `feature/ssh`) | 1,400 | frames, keys, authorized keys, sessions; unfinished, no RSA |
| `fuzz/` | 24 targets | one for every reader of outside bytes |
| `admin/` | | the React screens, also as a Tir Admin plugin |
| `debian/`, `man/`, `tools/ci.sh`, `docs/` | | packaging, the gate script, the API and CLI documents |

**Kept, moved onto the new contract** (the record formats and logic stay; the
calls change): `repo/records`, `repo/shard` (the keep-both merge of refs and
pack lists), `repo/repositories`, `directory/` (records stay; names and
administrators as `2026-12-26-cluster-model.md` has them), `repo/push` and
`push_command`, `repo/maintenance`, `repack`, `purge`, `repo/lfs_store`,
`node/settings` and the composition root.

**Written again** against the new contract, because they are where the fault
was: `repo/pack_store` (the write path and what is owed), `node/caught_up_gate`,
`await_shards` and `repo/ready_check` (readiness, R3 and R5),
`repo/copy_census` and `node/peer_check`, the operator's check before a node
is taken down, which compared heads only (R5).

**Dropped**: `repo/control_claims` and `repo/refill` (workarounds for what the
store must now do itself, R3 and R4); the `cluster.bootstrap` setting
(founding is an act); everything that existed only to nurse the live nodes.

**Branches** (none merged by this plan; each is read and its content taken or
left):

| Branch | Verdict |
|---|---|
| `feature/cluster-model` (25 commits, suite 1304 passed) | taken first: the ports for the new model |
| `feature/step-deadlines`, `feature/clone-walk`, `feature/limit-warnings` | taken: small, on current `develop` |
| `feature/pack-bounds`, `feature/plugin-api`, `feature/admin-plugin`, `feature/ilm-readme`, `feature/deps` | taken after a read against `develop` |
| `feature/ssh` | taken as the start of SSH; rebased by hand, it is on the old line |
| `feature/returned-peer` | its tests go to Dannan and Dagda as their red cases |
| the live line (`feature/spool-sweep`, `whole-deadlines`, `pack-store-stop`, `maintenance-stop`, `index-due-*`, `census-late-answer`, `control-limit*`) | not merged; each mend is listed and checked against `develop`, and written again there with its test where it is missing |
| `feature/upgrade-claims`, `feature/dagda-086`, `feature/index-holders` | left: superseded |

Owed before any of it: one list of the live line's mends that `develop` lacks
(by reading the two; no build).

## 3. What the stack will be

**Dannan 0.16.0** (from its session, 2026-12-28):

- One decided member list, a chain; founding is an explicit act; every node
  else joins. Placement is a pure function of the list. A majority is more than
  half, or half with the first member.
- Events: `member_joined`, `member_silent`, `member_returned`,
  `member_leaving`, `member_retired`, `member_gone`, `set_moving`,
  `set_reformed`. Designed to arrive in order; the working subscription and
  its tests are step 7, unbuilt. "Exactly once" is not promised, so after a
  restart we read the list and then follow.
- Dannan moves register state when a set changes. It does not move packs: bulk
  copies are Dagda's or ours. A member's retirement proves nothing about our
  copies.
- A hold keeps the sets of named spaces from re-forming at a loss; it copies
  nothing and does not protect packs. It has a price (nothing is decided in
  those sets until the member returns or the hold ends, and it never ends by
  itself) and must be placed before the set re-forms. Pack safety is enough
  confirmed copies before we answer the writer, plus repair.
- With two nodes a decided write may be on one disk until the second has it:
  we ask for a spread of two where both are needed.
- Dial-out-only members stay supported; two of them need a reachable third.
- Bodies count every read as progress. Idle transfer buffers are given back to
  a request that waits; `reserve()` and `try_acquire()` still reclaim nothing,
  a mend planned for 0.16.0 with its red tests in Dannan's plan.
- No single promised bound on a whole node's stop. Our need is noted, not
  agreed: we state how much of the 90 s our own drain takes and how much is
  left for Dannan and Dagda, and it is measured on a loaded small node before
  anyone promises it.
- Steps 1 to 3 are written, not landed (2 and 3 in their proof runs, 1 owing
  its full suite again). Unbuilt: steps 4 to 9, among them placement and
  formations (4.7, whose model has not passed), the store port and the
  working contract 2 (step 7). No date. Not to be built on 0.15.

**Dagda 0.9.0** (from its session, 2026-12-28; contract `dagda/context_v10.h`
on its `feature/space-references`, declarations, not all served):

Holds in its code now (some not yet run on its tip):

- A DATA copy owed to a member of the object's set that is away, silent or
  failed its put is a debt on disk before the write answers; it outlives a
  restart and is retried on a return and every 30 s. A set short because a
  known member is forgotten or still opening is owed too (R2, in part).
- Claims owed to members are durable. What a node has claimed and lost it
  fetches back itself.
- Evidence per object: `Objects::copies` and `Control::copies` (holders, held,
  wanted, unanswered, absent, owed), asked of the network with a deadline. Per
  node: `store.owed`, `store.owed_control`, `store.claims_behind`,
  `repair.unsourceable`. There is no event for "this object reached its wanted
  copies", and `store.owed` at 0 is no proof of full copies.

Caution on that evidence, from Dagda: `copies().wanted` is not the configured
copy count. It is the size of the set that can be formed from the nodes known
now, so one node alone answers held 1, wanted 1, and "held against wanted"
would pass on the very case that failed. We compare `held` with our own
configured count (3), and an object with any holder `unanswered` or `absent`
is not settled.

Open today, planned for 0.9.0, none written yet, and proved only when our red
case is green:

- **A small cluster** (e): written with fewer members than copies wanted, an
  object's debt is paid once every known member is heard. A node that joins
  later is owed nothing for it. This is R2 and R3.
- **Repair of what nothing names** (f): repair copies DATA to other nodes
  only if an inventory names it. Designed with red tests
  (`2026-12-11-repair-unnamed.md` there). Dagda agrees durability should not
  hang on a host declaring anything. R4.
- **CONTROL for a joiner** (g): a late joiner got the tree and 4 of the 8
  objects its values name, in a test run on 2026-12-27.
- **The owed pass held by one silent peer**: tests only, on a branch, not yet
  run; placed straight after the three above. What the line has now: a peer
  that does not answer the check is no longer sent the object.
- A cause we had missed, by its reading of 0.7.0: a peer taking the newest
  head fetched only what that head changed against its parent, so an object of
  an earlier commit that the head still names could stay on its author alone.

What it asks of us:

- **Declare, do not register**: no `ReachabilityProvider`. The declaration
  has two parts. `SpaceSpec::values_say_references` permits it and is set on
  every node of the space first; then one mutation of ours sets it in the
  head, for good. From then every value says all it references, DATA and
  CONTROL, and what the head names beside its tree is listed in full
  (`named_data`, `named_control`): anything left out is collected. Without
  the declaration debts are still paid and a node still fetches back what it
  claimed; what is lost is repair towards other nodes, and collection.
- **Pack indexes are DATA**, in a class of their own whose copy count we
  choose (`ClassedObjects`). CONTROL on every node stays for small things
  every node reads (the shard trees).
- Placed holders for head spaces (`Policy::replicas`) are 0.10.0. Not planned
  on.
- No drain: a safe removal asks `copies()` for what the node holds.
- Its order: collection, then domains and the catalogue, late data and the
  hand-over, decided spaces on Dannan's engine, founding over old stores,
  changes over several keys.
- It wants our needs in figures (objects, sizes, total DATA bytes, the
  largest repack, the small node's disk, classes, copies, nodes), which
  question readiness asks, and one red case: write on one node alone, join
  two empty nodes, no reads, stop the writer, read everything, with `held`
  checked against 3.

Readiness and the census, as Dagda has them today:

- CONTROL, per node: `Control::has` asks no peer. We walk what the shards name
  and check each. No need of Dagda.
- DATA, per node: `Objects::has` says "held here", not "should be held here";
  placement is Dagda's and no public call answers it. The figure "what this
  node should hold and does not, and whether a whole walk has ended since it
  joined" is planned for 0.9.0, names not settled. Ready waits on it.
- Per repository: `copies()` takes one id, asks every node and holds a store
  worker until all answer. No batch form. It suits a slow census in the
  background, not a readiness check. A batched count goes into our statement
  of needs; Dagda promises nothing on it yet.
- Superseded packs go within a day only with every member up. While a member
  is silent and not retired they are kept up to the grace (30 days), and
  stores are sized for that.

**What this means for the plan.** Three of the causes are open in the store
today (the small cluster, repair of the unnamed, the joiner's CONTROL). The
rules forbid filling them here with a stopgap. So: the red case above is ours
to write and theirs to turn green, and step 4 does not end, and nothing is
installed, until it is green. The census asks `copies()` and counts `held`
against 3, never the owed counters and never `wanted`.

## 4. The order of work

Nothing here starts without Tom's word. Each step ends with its gate.

0. **Close the old.** The plan file brought to this state; the worktrees and
   branches of the live line archived as tags and removed; `main` and `develop`
   brought to one line (R7). No code changes.
1. **Needs and red tests to Dannan and Dagda.** R1 to R6 as a statement of
   needs, each with a test on their simulated world: a push on one node of
   three with one away, with one not yet joined, with the author stopped before
   delivery; and Dagda's own case: write on one node alone, join two empty
   nodes, no reads, stop the writer, read everything. The copies are counted
   for every class afterwards, with no read and no operator. With them go our
   figures (the live store held 92,706 index objects in about 124
   repositories; three copies; superseded packs gone within a day when every
   member is up) and what
   Dannan asked for: a stop bound, the dial-out-only member, what we must be
   told when a set moves. These are theirs to turn green; we hold the same tests at
   our level, disabled by name until the pin moves.
2. **Recover on today's stack, behind ports.** Take `feature/cluster-model`
   and the small branches; finish the ports (`PackObjects`, `ControlReads`,
   `WorkLeases`, decided keys, opening) with the 0.8.6 adapters, so every later
   step changes an adapter and not the callers. Add the port's "still owed"
   answer. Whole suite on the build nodes.
3. **The evidence** (R5), on today's stack: the copy figure for every class,
   in the census, in ready and in the API. It will show today's shortfalls on a
   test cluster; that is its red.
4. **Move the pins** when Dannan 0.16.0 and Dagda's release on it exist: the
   adapters for contract 2 and v10, the found act in `init`, readiness from the
   set states, names and administrators as designed. The tests of step 1 turn
   green here or the step does not end.
5. **Finish the product** to the 2026-11-29 design: SSH with the host CA,
   collection and repack under the lease, the LFS locks, the admin screens.
6. **Prove it** (section 5), then install.
7. **The forge proper** (Tom, 2026-12-28: a full forge): issues, pull requests
   and reviews, designed after step 6 and on storage that has passed it.

Steps 2, 3 and the SSH part of 5 do not wait on the rewrite. Step 4 does.

## 5. The gates before any real repository

Run with the real `git` on a cluster of real nodes, each once, each forcing its
condition (no repeated runs):

1. Any node down: clone, fetch and push through each of the others.
2. Push to a node cut off alone; heal; every class of what it wrote reaches its
   three copies with no read and no operator, and the figure says so.
3. A node joins a cluster that holds repositories: it is not ready until it
   holds what it is placed to hold; then the oldest repository is cloned from
   it with every other node stopped.
4. A node's disk is replaced: the same, by repair alone.
5. The author of a push is stopped before it delivers; started again; nothing
   it acknowledged is on one node only.
6. A store is filled to its warning: collection frees it; a push is never
   refused for superseded objects.
7. An upgrade from the previous tag, one node at a time, under load, the copy
   figure whole before and after.
8. A retired node: its copies are elsewhere before the retire is allowed.

Then a soak as a mirror (R8): every repository pushed to both, the refs and a
full clone compared each day, the copy figure whole throughout, for a period
Tom names. Only then does anything live on it alone.

## 6. Limits this plan imposes

None of its own. Store limits stay configurable and default as before; the
soak period and the copies wanted (3) are Tom's figures.

## 7. Tom's answers (2026-12-28) and what is still open

- Nothing starts yet: he reads the plan first.
- Ilmarinen is to be a full forge: issues, pull requests and reviews, as
  GitHub and GitLab have them. They are a phase of their own after the gates
  of section 5 pass, designed then, and step 5 is the git server only.
- `main`'s local commit that strips the plan files is held until `main` and
  `develop` are one line (step 0).
- Still open: the word to start and from which step; the soak period; where
  the next cluster is.
