# Recovery and completion: Ilmarinen on the rewritten Dannan and Dagda

2026-12-28, draft 3, for Tom. A plan only: no code is written from it until he
says so. His order: "Plan to recover any reusable code, and to complete the
project with Dannan and Dagda as they will be after the rewrite. Talk to their
agents."

Draft 3 follows his second order, to iterate until the plan is valid. Each
claim of draft 2 was read against its source: this repository (`develop`
a41c371), Dannan's `develop` 5630502f, Dagda's `develop` d8002804, its guide at
6af0af4d and its version 10 header at 450e14d0. Everything here is by reading
unless it says measured. Nothing was built or run for it. The largest changes:

- the order of work is by what each piece needs: work that needs the new
  contracts goes on `feature/cluster-model`, all other work on `develop`;
- the accepted designs for indexes and large packs are now steps, because
  without them the scale gate cannot pass;
- the limits a user meets are listed;
- the branch table is by content, not by commit counts;
- Dagda's change of object ids, in the release after 0.9.0, is planned for;
- section 3 is regraded, and Dagda's collection design, which draft 2 said did
  not exist, is taken into account.

"The rewrite" is the cluster model of 2026-12-25: Dannan 0.16.0 (contract 2;
`2026-12-26-cluster-design.md` in its TODO) and Dagda 0.9.0 (contract version
10; `2026-12-26-cluster-design-dagda-half.md`). Each is one release, and hosts
move once.

How far a line of section 3 can be relied on:

- **built**: in that project's code, by its own plan;
- **branch**: written there on a branch, not landed;
- **agreed**: in its plan or design for the release, not written;
- **asked**: a need of ours, recorded there and not promised;
- **message**: known only from a session's message of 2026-12-28; in no
  document found. Nothing here leans on one.

## 1. Why the forge failed, as requirements

The concept is right and stays (Tom, 2026-12-27): a write is accepted by the
node that receives it and copied to the others later. The failure was that
"later" was not a guarantee. Each cause becomes a requirement with a named
check, and the check is seen to fail before the code that satisfies it is
written.

| # | Cause, and how it is known | Requirement | Its check |
|---|---|---|---|
| R1 | A pack index was offered once to the nodes present, and the shortfall was dropped (`repo/pack_store.cpp`, `write_index`). Read in our code. | Every acknowledged object, of every class, has a durable record of the copies it is still owed, kept until they exist. | Red cases 1 to 3 (step 1); gate 2 |
| R2 | A copy was owed only to members the writer knew. Read in Dagda 0.7.0 by its session, not reproduced. | What is owed follows from the agreed member list and the class's copies, not from who is in reach. | Red case 4; gate 3 |
| R3 | The fourth node was called ready when its refs had caught up. Measured: of the cluster's 92,706 CONTROL objects it held 47,605 and lacked 45,101. | A joiner is filled with what predates it, by the store, with no read and no operator. It is not ready until then. | Gate 3 |
| R4 | Repair must be told what is live, and we told it nothing: our values name no references (`repo/shard.cpp:81`). Read. | Every value of ours names all it keeps alive, and the space declares that it does. The safety of a new copy does not hang on that declaration. | A test of ours that every record kind names every object it holds, which a new kind fails until it is added; Dagda's red case with no declaration; gates 4 and 6 |
| R5 | The copy census left out indexes and LFS; ready followed heads only; no status said what a node owed or lacked. Read. | One figure per repository and per node, for every class: copies held against the copies the class is configured to keep. Ready, the census and the admin screens read it. | The figure's own tests (step 3); gates 2, 3, 4, 7 and 8 read it |
| R6 | Superseded indexes were never collected. Three control stores reached their 4 GiB limit and pushes failed. Measured on the live nodes. | Collection runs in ordinary use. No push is refused for want of collecting superseded objects. | Gate 6 |
| R7 | The mend for R1 existed (Dagda 0.8.0) and never reached the live nodes; the live line and `develop` had parted. In the record. | One line of development. What is installed is a tag on `main`. A known fault in what is installed stops other work. | The release step refuses a commit that is not a tag on `main`; an install refuses a package that is not that tag. Both are to be written, red first, before step 6 |
| R8 | Real repositories were on the cluster with no other copy before any of this was proved. Tom's statement. | No repository whose only copy would be the forge goes on it until section 5 holds. Until then it mirrors. | The mirror comparison lists every repository on the forge and fails on one with no other copy named |

Not a cause: accepting a push on one node. The design's 4.4 gives up,
knowingly, that "a push acknowledged by a node whose disk is lost before the
push has spread is lost with it"; Tom ruled that this stays and is documented.
What is added is that the window is short and visible: the debt is durable, it
is paid with no read and no operator, the figure shows what is on one node, and
a loss inside the window is reported by name, never served as an empty answer.

**What becomes of `2026-12-26-cluster-model.md`.** It stands for what is kept
where, the four answers, names, administrators, the lease, opening, the
hand-over and its tests. These parts change:

- "The live cluster's move" and G8 lapse: no cluster runs, and the next is
  founded anew.
- Refill's rows and fault 5 lapse: a joiner's objects are the store's work.
- "Objects by class" is to say what makes the other copies: the write at
  `one_node`, whose other copies the version 10 header calls "owed". The port's
  answer carries four counts: configured, sought, reached, still owed. "Sought"
  is never above the members there are, so it is never shown as the measure;
  the configured count is.
- Pack indexes become DATA, in pieces (`2026-12-24-pack-indexes.md`), in a
  class of their own, `index`. Only the shard trees stay CONTROL.

## 2. What is recovered

`develop` is the base: about 43,800 lines of product code, 30,203 lines of
tests in 100 files, 22 fuzz targets. Its last recorded suite: 1255 passed, 4
disabled, on Dannan 0.14.2 and Dagda 0.8.6. It already calls itself 0.2.0
(Tom, 2026-12-25). The live line (tags 0.1.2 and 0.1.3) is not merged: 274
files differ, and the only files 0.1.3 has that `develop` lacks are five old
admin files and `tools/fetch-admin-ui.sh`.

**Kept as it is**, making no call on Dagda:

| Part | Lines, about | What it is |
|---|---|---|
| `git/` | 2,800 | objects, trees, commits, packs, deltas, pack indexes, ref names |
| `protocol/` | 1,400 | pkt-line, protocol v0 and v2, upload-pack and receive-pack requests |
| `repo/` readers and builders | 6,000 | the walk, fetch pack building, the received pack's checks, reachability, object reader, snapshot, pack sender, ls-refs, spool, and `ready_check`, which is git's fetch negotiation |
| `lfs/`, `auth/`, `access/`, `limit/` | 1,000 | LFS batch, tokens, sign-in, access rules, call limits |
| `http/` | 1,700 | the smart HTTP service, bodies, the outbox |
| `api/` | 3,200 | the REST service and its model |
| `cli/` | 15,000 | `ilm`, with its jq, templates and pager |
| `ssh/`, on `feature/ssh` | 1,400 | frames, keys, authorized keys, sessions; unfinished |
| `fuzz/`, `admin/`, `debian/`, `man/`, `tools/ci.sh`, `docs/` | | the fuzz targets, the React screens, packaging, the manual page, the gate script, the documents |

"Kept" does not mean finished: the pack bounds (step 2) change `git/` and the
received pack.

**Kept, moved onto the new contract.** The logic stays, the calls change, and
the stored forms change where the index move and R4 need it (object ids do not
change at 0.9.0; section 3): `repo/records`, `repo/shard`,
`repo/repositories`, `directory/`, `repo/push`, `push_command`, `maintenance`,
`repack`, `purge`, `lfs_store`, `node/settings` and the composition root. Much
of this is already done on `feature/cluster-model`.

**Written again**, because the fault was there: the write path of
`repo/pack_store` and what it is owed, `node/caught_up_gate` and `await_shards`
(readiness), `repo/copy_census`, and `node/peer_check`, the operator's check
before a node is taken down, which compared heads only.

**Dropped**: `repo/control_claims` and `repo/refill`, which did the store's
work for it, and the `cluster.bootstrap` setting (founding is an act).

**Tests.** None is deleted. Step 0 lists every test of a part written again or
dropped, with the requirement it proves. If the requirement stands, the test is
restated against the new port. If the behaviour is now the store's, it goes to
Dagda as a red case and is kept here at cluster level. If the requirement has
lapsed, it is named to Tom and goes only on his word.

**Branches.** Behind and ahead are commits against `develop`; the verdict is by
content.

| Branch | Verdict |
|---|---|
| `feature/spool-sweep` (148 behind) | `develop`'s older line plus the plan's commits. It alone holds `TODO/` as it is now. **Merged into `develop` first.** |
| `feature/clone-walk` (0 / 6), `feature/limit-warnings` (0 / 11), `feature/step-deadlines` (4 / 6) | merged into `develop`, each after its suite (step 2). The clone walk has not been run yet |
| `feature/pack-bounds` (63 / 3) | the first of six steps of its design; brought up to `develop`, finished and merged (step 2) |
| `feature/cluster-model` (63 / 25; 1304 passed, 4 disabled) | the port to the new contracts. It names Dannan 0.16.0, not tagged, so it **cannot merge before that release**. It stays a branch, `develop` is merged into it often, and it is where step 3 happens |
| `feature/plugin-api` (63 / 3) | contained in `feature/cluster-model` |
| `feature/ssh` (436 / 200) | an old base: `ilmarinen/ssh/` and its tests are taken by hand (step 2) |
| `feature/returned-peer` (97 / 3) | its tests go to Dannan and Dagda as red cases |
| `feature/ilm-rest`, `ilm-readme`, `admin-plugin`, `deps`, `control-limit`, `dagda-086` | already on `develop` under other commits; archived |
| `clang-mend`, `dagda-0.8.6`, `heard-maintenance`, `hosted-asan`, `ilm`, `ilm-cli`, `ilm-pager`, `index-holders`, `ioc-check`, `live-fixes`, `ls-refs`, `repack`, `stop-calls` | ancestors of `develop`; nothing to take |
| `feature/upgrade-claims` (337 / 36) and the live line's nine: `repo-store`, `whole-deadlines`, `pack-store-stop`, `maintenance-stop`, `index-due-tests`, `index-due-settings`, `index-due-live`, `control-limit-live`, `census-late-answer` | not merged. Whether each mend on them is on `develop` is **not yet known**: their history was squashed, so commit subjects do not answer it. Step 0 reads them, then they are archived |

## 3. What the stack will be

Dagda asked to check its half of this section. That is step 1's first act.

### Dannan 0.16.0

| Step | What | State on 2026-12-28 |
|---|---|---|
| 0 | Contract 2 as headers | **built**, headers only. "Names and shapes may still be corrected" until step 7 |
| 1 | The deciding half | **branch**, pushed; lands only with the founding that keeps older nodes out |
| 2 | The chain, founding, joining, silent and retired | **branch**, pushed. One named test fails, its cause not known, and nothing lands until it is; 22 break rounds not run |
| 3 | The fence | **branch**, its proof complete; lands after step 2 |
| 4 | Placement over the list, capabilities | **agreed** |
| 5 | The store port: formations, the held mark, incarnations | **agreed**; waits on the model of 4.7, which has not passed |
| 6 | The directory, ending a space | **agreed**; changes over several sets wait on the model |
| 7 | Contract 2 working, where hosts move | **agreed** |
| 8, 9 | The clock; founding again | **agreed** |

No date. Its gate is the whole suite, sanitizers, fuzzing, an upgrade proof on
data of the 0.15 line made jointly with Dagda (after step 9), and Tom's yes.

What it gives a host (**agreed** unless marked):

- One decided member list, a chain. Founding is an explicit act; every other
  node joins. A majority is more than half, or half with the first member.
- **A node cut off alone** decides nothing, but still takes merged writes and
  serves local reads; a decided value it holds is served marked `behind`. Our
  shards and directory are merged, so a lone node of three serves a clone and
  takes a push, a new user and a new repository; the name stays unconfirmed
  until it is decided. It also serves a sign-in token it holds (Tom,
  2026-12-25: "Serve it"). Gates 2 and 3 rest on this.
- Events for members, sets, holds, incarnations, late data and the lease. A
  subscriber can be told `some_may_be_missed`, and then reads the values
  again. The list is read as records from a given version, in order.
- A host may delay its own member's retirement only when the member stands
  down, with a named reason an operator can end; never when it was retired for
  silence. A hold does not stop a retirement, and ends only by the host's
  answer or an operator.
- With two nodes a decided write may be on one disk until the second has it. We
  ask for a spread of two where both are needed.
- No rolling upgrade from the old wire. It does not concern us: our next
  cluster is founded anew.
- Members that can only connect out are in its design in four places.
- Memory: idle transfer buffers yield to any waiter (**built**). The ledger's
  ceiling and `Budget::reserve()` are to be mended, not begun. Memory owners
  are named by `add_owner`, so `piece_cache_owner` changes at the pin move.
- **Message**: a bound on a whole node's stop; a mend of `try_acquire()`; two
  dial-out members needing a reachable third.

What it makes us do: found from `init`; say for every space whether it is
merged or decided; name each store directory held; handle `arriving`,
`stores_lost`, incarnations, `lease_wait`, late data, the hand-over and the
warning before a second founding; answer for leftovers or declare none; seed
administrators.

### Dagda 0.9.0

`dagda/context_v10.h` is declarations only; the served contract is 9. Steps 1
to 5 of its order (header, reads that never go back, write level and evidence,
the four answers, classes) are on branches; the rest is not written. Its last
whole suite there was not green. Its gate includes the upgrade proof with
Dannan, so it cannot come out before Dannan's step 9.

**Built** (its guide):

- A DATA copy owed to a member that is away or failed its put is a debt on disk
  before the write answers. It is paid when a node joins or returns and every
  30 s, and ends only by payment or retirement. **Not safe yet**: on 2026-12-28
  Dagda found a case where a copy owed under a claim is never paid; its mend is
  written and not run.
- Evidence for one object: `Objects::copies` and `Control::copies`, asked of
  every node present, within a deadline.
- Counts: `dagda.store.owed`, `dagda.store.owed_control`,
  `dagda.repair.pulls_listed` (what this node should hold and lacks),
  `dagda.repair.unsourceable`, `dagda.gc.values_unsaid`.

**For 0.9.0, not finished:**

| Need of ours | State there |
|---|---|
| A cluster small at the write owes copies to members that join later | decided by the coordinator, 2026-12-28; red test first; not written |
| Repair of what nothing names | the same |
| CONTROL for a joiner | decided; red test written, no code |
| One lane for each peer in the owed pass | decided; tests written, not run |
| A node's own figure, and the configured count beside `wanted` | Dagda's addition after our questions; partly "not promised" |
| Collection | design agreed in direction, 2026-12-27, with five conditions; red tests first, then its code |
| A batched `copies()` | **asked** |

An object of an earlier commit that stays on its author alone (0.7.0) is in
Dagda's plan by reading, not reproduced. It is red case 5.

What it makes us do:

- **Declare.** `values_say_references` is set on every node, then once in the
  head, for good. From then a value that leaves an object out loses it. This is
  why R4 has a test of its own.
- **Put under a hold** of the operation that will name the object, and give
  that hold to the commit. In version 10 a put with neither a hold nor
  `grace_only` is refused.
- **Name the classes at the domain's birth.** Names are fixed for good; copies
  and spread can be changed later. The header has no way we could find to say
  "every member", so how `control` is declared is a question (N6).
- **Size stores for the grace.** Every DATA object waits `garbage_grace`, 30
  days by default, before removal, and the agreed collection rule has no
  shorter way. With indexes as DATA that holds for indexes too.
- Answer late data and the hand-over explicitly, even when empty. The header
  now lets a host read a brought head and merge it by the space's own merge,
  which closes the gap our model records for shards.
- **Set the grace no shorter than the longest time a node may be away.** Its
  guide says so and nothing enforces it. A node away for longer is stood down
  and joins anew; the operator's document says this.
- Treat a hold as gone after a restart: it is in memory only. A push or repack
  cut short by one is begun again, never resumed at its commit.

**After 0.9.0: ids of 48 bytes.** Dagda's next minor moves every object id from
SHA-256 to SHA-384. Our records name objects by id, so a cluster founded on
0.9.0 must have its packs' records, indexes and shards rewritten at that move
(the procedure agreed with Dagda is in `ACTIVE.md`, "Dagda v20"). It is the
first upgrade of a store with data in it, and so the first real run of gate 7.
Three things follow: every record we write from step 3 on states its id's
length; the move is rehearsed on a copy of a mirror's store before any node
takes it; and Dagda is asked (N8) whether the move can come before repositories
live on the forge alone. If it cannot, item 7 of section 7 is Tom's.

Cautions on evidence: `wanted` is the set that can be formed from the nodes
known now, so one node alone answers held 1, wanted 1; we compare `held` with
the configured count. `copies()` takes an object, never a node.

### What this means

No date exists for either release, and the failure's own causes (R1 to R3) are
mended only there. The rules forbid filling them here. So the red cases are
ours to write and theirs to turn green, and nothing is installed before that.
What waits on none of it is done first.

## 4. The order of work

Nothing starts without Tom's word. Each step ends with its gate
(`tools/ci.sh check` and `release` on the build nodes). Until step 6 "a
cluster" means the suite's simulated one.

The dividing rule: **code that needs the new contracts, or rewrites what they
replace, goes on `feature/cluster-model`; everything else goes on `develop`**,
on today's pins, and `develop` is merged into the branch after each piece. This
is one line with one long branch, and the branch ends at step 4.

0. **Close the old.** No product code.
   - Single copies first: the work that is only on Tom's Mac is pushed, if he
     says so (section 7).
   - `feature/spool-sweep` merged into `develop`.
   - The live line and `feature/upgrade-claims` read, mend by mend. Each is
     found on `develop`, or listed with a verdict: to write again on a kept
     part (step 2), a test for a part written again (step 3), or lapsed.
   - The list of tests of section 2.
   - The inventory: `ACTIVE.md`'s "Open items" and "Decisions" sifted into
     done, owed (with its step) and lapsed; every setting and constant that
     limits a user, to complete section 6.
   - The archive: branches not merged become verified git bundles, their heads
     recorded in `COMPLETED.md`, with a copy off this disk. Then local
     branches and worktrees that are merged or bundled, and clean, go.
1. **Needs and red cases to Dannan and Dagda**, with section 3 for their check.
   - Figures for sizing: objects and their sizes, DATA bytes, the largest
     repack, on the largest repository we hold and on a public one of git's
     upper scale. They need git and a build node under a claim, not an
     installation.
   - Red cases on the simulated cluster, counted for every class, with no read
     and no operator: (1) a push on one node of three with one away; (2) with
     one not yet joined; (3) with the author stopped before it delivers; (4)
     Dagda's own request: write on one node alone, join two empty nodes, stop
     the writer, read everything; (5) a head that still names an object of an
     earlier commit, taken by a peer that never had the parent.
   - Needs: N1 a batched count for a repository's objects; N2 what
     `pulls_listed` lacks as a node's figure: every class, and whether a whole
     walk has ended since the node joined; N3 the configured count; N4 whether
     superseded DATA can go sooner than the grace; N5 a way to learn that a
     node holds the only copy of something; N6 how a class says "every
     member", and whether a class can be added later; N7 the limits of section
     6 that are theirs; N8 when the 48-byte ids come.
   - To Dannan: the three items marked **message**, as questions; and whether
     0.16.0 keeps the bound of 4,096 names on a slot that moves (section 6).
2. **On `develop`: what needs neither release.** In this order:
   - `step-deadlines`, `limit-warnings`, `clone-walk`, each run and merged;
   - the pack bounds (`2026-12-25-pack-bounds.md`), its steps 1 to 3. Its
     steps 4 to 6 follow the index move, by its own order, and are done in
     step 3;
   - the walk's bound of 2^24 objects lifted; the fixed 6 h and 1 h, and the
     bounds on wants, haves and shallows, as settings; no default bound on an
     LFS object;
   - SSH (`2026-12-07-ssh.md`) with the Ed25519 host CA, no RSA;
   - the live line's mends on kept parts;
   - the IoC breaches of the 2026-12-04 audit that are still there, in parts
     not written again; the dependencies' update.
3. **On `feature/cluster-model`: what needs them**, against their headers and
   named commits of their `develop`. The headers may still change, so callers
   may too; our ports keep that change in the adapters where they can.
   - The ports finished, each with a scripted fake: objects by class, control
     reads, leases, decided names, opening, founding, the hand-over.
   - The index move (`2026-12-24-pack-indexes.md`), its steps 1 to 4, 6 and 7;
     then the pack bounds' steps 4 to 6. The index move's step 5, the move of
     a living store, and its rehearsal lapse: the next store is new, and starts
     in the new form. So does its refill part, refill being dropped.
   - The three limits of our own records: a push of more than 4,096 refs, the
     writers of one key, the length of a ref name. Each is designed first and
     sent to LDC; the first is hard, since one push is one commit of the shard
     and must stay atomic when the client asks.
   - R4's test, and every value naming what it keeps alive.
   - The figure of R5 and its port, per class: configured, held, owed, or "not
     known". The census, the API and the peer check read it. Ready follows
     what is known, and "not known" is shown and does not hold a node back
     **until step 4**.
4. **The pin move**, when both releases exist: the adapters for contract 2 and
   version 10; the found act with the classes named and the slot count of the
   decided spaces at its most; the declaration; holds
   over every put; events, late data and the hand-over; the directory's reads
   (`2026-12-25-directory-reads.md`); token records to SHA-384, in the same
   change of form; the memory owner. "Not known" now means not ready. The red
   cases of step 1 are green, or the step does not end. The branch, with the
   Tir Admin plugin's server side in it, merges into `develop`.
5. **Collection and repack** on Dagda's rule: superseded packs and indexes
   released; the repack's commit fenced by the lease; a fetch's and a write's
   longest time checked at start to be under the grace; index building and purge
   on Dannan's shares (law 2); the admin screens for it.
6. **Prove it** (section 5). The release checks of R7 first; then the full
   local matrix and the 0.2.0 tag on Tom's yes; then an install, founded anew;
   the gates; the mirror soak. A fault found by a gate is mended in a patch
   release, never by hand on a node.
7. **The rest of the git server**: webhooks, the optional Lugh plugin, and
   what the inventory finds missing from the REST API and the screens.
8. **The forge proper** (Tom: a full forge): issues, pull requests, reviews,
   releases, workflows, from the designs of 2026-12-24, whose recommendations
   Tom has taken. They are read again against the new contracts first, and the
   git server is separated from the forge.

What waits on whom: steps 0 to 3 on Tom's word alone. Step 4 on Dannan 0.16.0
and Dagda 0.9.0. Step 5 on step 4. Step 6 also on a place to install. Steps 7
and 8 could be built earlier but nothing goes ahead of proving the storage.

## 5. The gates before any real repository

These add to the standing gates: the real `git` against a cluster, and git's
protocol documents. Each is run with the real `git` on real nodes, once,
forcing its condition; a long time is stepped or its setting made short, never
waited out. "Whole" means the figure of R5 shows every class at its configured
copies with nothing owed. The first cluster is three nodes or more.

1. Any one node down: clone, fetch and push through each of the others.
2. A push to a node cut off alone; it heals; everything it wrote becomes whole
   with no read and no operator.
3. A node joins a cluster that holds repositories, and is not ready until it
   holds what it is placed to hold. With three nodes and three copies, every
   repository is then cloned from it with both others stopped. With more
   nodes, as many are stopped as the copies allow.
4. A node's disk is replaced: it becomes whole by repair alone. What that node
   alone had acknowledged is 4.4's loss: it is reported by name, and nothing
   else is lost.
5. The author of a push is stopped before it delivers, then started: what it
   acknowledged becomes whole. While it is down the others say nothing false.
6. A store is filled to its warning with the grace made short: collection frees
   it, no push is refused, and **afterwards every repository still clones
   whole, from every node, with `git fsck` clean**.
7. Founding: `init` on one node, the rest join; `init` again changes nothing.
   From the second release on, the upgrade from the previous tag under load,
   whole before and after.
8. A node is stood down: Ilmarinen delays its own `retired` until nothing it
   holds is short elsewhere. It needs N5. Without it the figure of every
   repository, whole before the stand-down, is the check, and the gate says so.
9. Scale: the reference repository of git's upper scale is pushed, cloned,
   fetched and repacked, against git's own server on the same hardware, on the
   smallest node too. Times and memory are recorded.
10. If a member only connects out: it takes a push, is paid its copies and is
    counted in the figure.

Then a soak as a mirror (R8): every repository pushed to both places, refs and
a full clone compared daily, the figure whole throughout except for debts being
paid, for a period Tom names. Only then does anything live on the forge alone.

## 6. Limits

The limits found, git's equivalent, and what becomes of each. Step 0 completes
it. A lower layer's limit that a user could meet goes to LDC with its cause
before it is fixed (N7).

**A user meets these today:**

| Limit | Value | git's | Verdict |
|---|---|---|---|
| Objects in a pushed pack | 1,048,576 | 2^32 - 1 | defect; pack bounds (steps 2, 3) |
| Bytes in a pushed pack | 4 GiB | none | the same; then a setting, none by default |
| One object | 256 MiB | none | the same; only an object that must be held keeps a setting, 512 MiB |
| Deltas in a chain | 50 | 4,095 written | the same |
| Outside bases of a push | 256 MiB | none | the same |
| One pack's index | 128 MiB, about 3.27 million objects | none | defect; the index move (step 3) |
| Pieces of a pack | 65,536 (1 TiB at 16 MiB) | none | goes with the index move |
| Objects in one walk | 2^24, then refused | none | defect; step 2 |
| Refs changed in one push | 4,096: one push is one commit of the shard (`repo/shard.h:50`) | none | defect; designed in step 3. Until then a mirror of a repository with more is pushed in parts |
| Refs of a repository | 2^20 | none | defect; verdict and step in the inventory |
| Length of a ref name | 1,024 bytes | the filesystem's, 4,096 in practice | defect; step 3, within the 8 KiB key |
| Wants; haves and shallows of a fetch; excluded refs of a shallow fetch | 16,384; 65,536; 256 | none | protective; to be settings, set past legitimate use (step 2) |
| Push options; bytes in one; shallows of a push | 64; 4,096; 65,536 | none | the same |
| A fetch; a push's work after its upload | 6 h; 1 h, constants | none | settings (step 2), refused at start if not under the grace |
| An LFS object | 64 GiB by setting (2 GiB default), 128 GiB by record | none | the default becomes none (step 2); the record's bound goes with the index move |
| LFS objects in one batch call | 100 | the client's own batch is 100 | kept |
| Names, keys and tokens of the directory | `directory/records.h:55-65` | none | one by one in the inventory |

**Ours, inside:**

| Limit | Value | Verdict |
|---|---|---|
| Writers of one key | 4,096 (`repo/records.h:79`) | defect; its mend is designed in step 3 |
| Maintenance waiting | 1,024 repositories, then a walk finds the rest | kept; nothing is lost |
| The maintenance lease | 5 minutes | kept; delays work after a holder's death |
| A push acknowledged on one node | until the debt is paid | kept by Tom's ruling; shown by the figure |

**Dagda's and Dannan's:**

| Limit | Value | Verdict |
|---|---|---|
| The CONTROL store | 4 GiB by default, a setting, 256 MiB kept free | it refused pushes. With indexes as DATA only shard trees remain; warned of early (`limit-warnings`); the default goes to Dagda as a defect |
| Collection's grace | 30 days by default (git's prune: 2 weeks) | not a cap; disks are sized for it |
| One stored object | 16 MiB by default, to 128 MiB | not the user's once indexes are in pieces |
| Claims on objects this node lacks, while a member is away | 262,144, then commits are refused | a push could be refused; to Dagda as a defect |
| Spaces a node | about 29, from Dannan's 64 adverts | past it a missed commit is learnt of later. `init.shards` defaults to 16, and other hosted systems share the count |
| A value; its references; a key | 64 KiB; 4,096; 8 KiB | the index move makes a record's size independent of content; the rest checked in the inventory |
| Classes of a domain | names fixed at its birth | chosen before founding; N6 |
| Names in one slot of a decided space | past 4,096 the slot cannot be moved to another member (Dannan's guide, `admission.md`) | a space has 256 slots by default and 8,192 at most, fixed for life: about 1 million names, or 33 million, on average. Every user, organisation and repository name is one. Founded at the most; to Dannan as a defect |

## 7. Tom's answers (2026-12-28) and what is open

Answered: nothing starts until he has read the plan; Ilmarinen is to be a full
forge, after the gates; one-node push acknowledgement stays and is documented;
`main`'s local commit that strips the plan files is held.

Open, each with a recommendation:

1. **The word to start.** Recommended: steps 0 to 3, in order. Step 1 sends
   messages to Dannan and Dagda; the rest stays here.
2. **Push the work that exists only on this Mac**: `feature/clone-walk`,
   `feature/limit-warnings`, `feature/step-deadlines`, and the newer commits of
   `feature/cluster-model` and `feature/spool-sweep`. Recommended: yes, to the
   GitHub remote, each scanned first for hosts and addresses, since that
   repository is public. This is the same mistake as the forge's, one copy, and
   the only item here that is urgent.
3. **Tags 0.1.2 and 0.1.3**, which are not on `main`. Recommended: left, and
   named in the changelog as a withdrawn line. The next release is 0.2.0, the
   number `develop` already has; the tag waits for his yes at step 6.
4. **The archive.** Recommended: bundles, no tags, with a copy on a disk he
   names; nothing deleted on the GitHub remote; the `forge` remote, which
   points at the cluster taken down, removed locally.
5. **Classes at founding**: `control` on every member, `data` and `index` at 3
   copies, spread 2. Recommended as stated. Only the names are for good.
   Needed by step 4.
6. **The soak's length, the next cluster's place**, and whether a member only
   connects out. Recommended: the collection grace and a week more (37 days at
   the default), so that collection runs once at its real setting; three nodes
   that all accept connections, a fourth that only connects out joining after
   gate 9. Needed by step 6.
7. **If the 48-byte ids come after the soak**: whether repositories may live on
   the forge alone before that move is done. Recommended: no; they stay
   mirrored until it has passed on every node. Needed by the end of step 6.
