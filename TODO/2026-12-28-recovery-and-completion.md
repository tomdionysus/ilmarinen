# Recovery and completion: Ilmarinen on the rewritten Dannan and Dagda

2026-12-28, draft 2, for Tom. A plan only: no code is written from it until he
says so. His order: "Plan to recover any reusable code, and to complete the
project with Dannan and Dagda as they will be after the rewrite. Talk to their
agents."

Draft 2 answers the cold reading of draft 1 (Tom's ask, the same day; the
findings are in the record of that session and in git, e5bcbe1). What changed:
section 3 is rebuilt from Dannan's and Dagda's own plan files, guides and
contract headers, each line marked by how far it can be relied on; the order
of work no longer removes its own plan, breaks the tag rule or builds on a
call nobody has promised; the gates fit a cluster founded anew; section 6 is a
table of limits.

"The rewrite" is the cluster model of 2026-12-25: Dannan's membership and
agreement core (`2026-12-26-cluster-design.md` in Dannan's TODO, contract 2,
shipping whole as Dannan 0.16.0) and Dagda's half on it
(`2026-12-26-cluster-design-dagda-half.md`, contract version 10, shipping
whole as Dagda 0.9.0). Both plans say the same of the release: one release
each, hosts ship once, on contract 2, no release between.

How far a line of section 3 can be relied on:

- **built**: in that project's code, by its own plan;
- **agreed**: in its plan or design for 0.16.0 or 0.9.0, not built;
- **asked**: a need of ours it has recorded and not promised;
- **message**: known only from a session's message of 2026-12-28, which can
  no longer be read; in no document. To be confirmed before anything leans on
  it.

## 1. Why the forge failed, as requirements

The concept is right and stays (Tom, 2026-12-27): a write is accepted by the
node that receives it and copied to the others later. The failure was that
"later" was not a guarantee. Each cause becomes a requirement, and each
requirement has a named check that fails without it before any code is
written.

| # | Cause, and how it is known | Requirement | Its check |
|---|---|---|---|
| R1 | A pack index was offered once to the nodes present; the shortfall was known to us and dropped (`repo/pack_store.cpp`, `write_index`). Read in our code. | Every acknowledged object, of every class, has a durable record of the copies it is still owed, kept until they exist. Nothing is offered "once". | Red cases 1 to 3 of step 1; gate 2. |
| R2 | A copy was owed only to members the writer knew: a node away, unknown, opening or joined later was owed nothing. Read in Dagda 0.7.0 by its session, not reproduced. | What is owed is worked out from the agreed member list and the class's copies, not from who is in reach. | Dagda's red case (step 1); gate 3. |
| R3 | The fourth node was called ready when its refs had caught up. Measured: it held 45,101 of the cluster's 92,706 CONTROL objects (all kinds, contents unopened). | A joiner is filled with what predates it, by the store, with no read and no operator; it is not ready until then. | Gate 3. |
| R4 | Repair needs to be told what is live. We registered nothing, so it had no list. Read. | The shard spaces declare that their values say what they reference, and the store repairs and collects from that. A copy's safety never hangs on the host having declared anything. | Dagda's red case, run with no declaration; gate 4. |
| R5 | The copy census left out indexes and LFS; readiness followed heads only; no status said what a node owed or lacked. Read; and only CONTROL was ever counted, so no figure in the record says how many copies the packs had. | One figure per repository and per node, for every class: copies held against the copies the class is configured to keep, never against what the nodes in reach could hold. Ready, the census and the admin screens read it. | The figure's own tests (step 3); it is what gates 2, 3, 4, 7 and 8 read. |
| R6 | Superseded indexes were never collected; three control stores reached their 4 GiB limit and pushes failed. Measured on the live nodes. | Collection runs in ordinary use and is gated like any other function. No store limit ever refuses a push for want of collecting superseded objects; a limit that could is a defect of its layer (section 6). | Gate 6. |
| R7 | The mend for R1 existed (Dagda 0.8.0, 2026-12-06) and never reached the live nodes; the live line (0.1.x) and `develop` had parted by 64 conflicts. In the record. | One line of development. What is installed is a tag of `main`. A known fault in what is installed is a stop, not a note. | The release step refuses a build whose commit is not a tag on `main`, and an install refuses a package whose version is not that tag (both to be written, red first). "Resume here" carries "known faults in what is installed"; while it is not empty no other work is in hand. |
| R8 | Real repositories were on the cluster before any of this was proved, with no other copy. Tom's statement. | No repository whose only copy would be the forge goes on it until the gates of section 5 hold. Until then it mirrors. | The mirror comparison (section 5) lists every repository on the forge and fails on one with no other copy named. |

Not a cause, and not to be "fixed": accepting a push on one node. The design's
4.4 gives up, knowingly, that "a push acknowledged by a node whose disk is
lost before the push has spread is lost with it", and Tom ruled that this
stays and is documented. What this plan adds to 4.4 is that the window is
short and visible: the debt is durable and paid with no read and no operator
(R1, R2), the figure shows what is on one node (R5), and a loss inside the
window is reported as a loss, naming the pack, never served as an empty
answer.

**What becomes of `2026-12-26-cluster-model.md`.** It stands for what is kept
where, the four answers, names, administrators, the lease, opening, the
hand-over and its tests. These parts change or lapse:

- "The live cluster's move" lapses: no cluster runs, and the next is founded
  anew (section 5, gate 7). G8 goes with it.
- Refill's rows and fault 5 lapse: `repo/refill` is dropped (section 2); a
  joiner's objects are the store's work (R3).
- "Objects by class" has a push write its pieces `one_node` and says nothing
  of what makes the other copies. It is to name the call of Dagda's that owes
  them, and the port's answer is to carry four counts: the copies the class is
  configured to keep, those sought, those reached, and whether any are still
  owed. Its "copies sought are never above the members that may hold the
  class" stays as the rule for letting a write go on, and Dagda has taken it
  (its item 11); but a count of sought is never shown as the measure. The
  measure is the configured count.
- Pack indexes become DATA in a class of their own, `index` (Dagda's advice),
  so the same debts and repair cover them; only the shard trees stay CONTROL.
  The price is in section 3: a DATA object always waits the grace before it
  is collected.

## 2. What is recovered

`develop` (a41c371, on the remote) is the base: about 43,800 lines of product
code, 30,203 lines of tests in 100 files, 23 fuzz targets; 1255 tests pass, 4
disabled, on Dagda 0.8.6. The live line (tags 0.1.2 and 0.1.3) is not merged:
against 0.1.3, `develop` differs in 255 files and lacks no file that 0.1.3
has. What the live line mended is taken by reading, not by merge.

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
| `ssh/` (on `feature/ssh`, 11 files) | 1,400 | frames, keys, authorized keys, sessions; unfinished, no RSA |
| `fuzz/` | 23 targets | one for every reader of outside bytes |
| `admin/` | | the React screens, also as a Tir Admin plugin |
| `debian/`, `man/`, `tools/ci.sh`, `docs/` | | packaging, the gate script, the API and CLI documents |

**Kept, moved onto the new contract** (the record formats and logic stay; the
calls change): `repo/records`, `repo/shard` (the keep-both merge of refs and
pack lists), `repo/repositories`, `directory/`, `repo/push` and
`push_command`, `repo/maintenance`, `repack`, `purge`, `repo/lfs_store`,
`node/settings` and the composition root.

**Written again**, because they are where the fault was: `repo/pack_store`
(the write path and what is owed), `node/caught_up_gate`, `await_shards` and
`repo/ready_check` (readiness), `repo/copy_census`, and `node/peer_check`, the
operator's check before a node is taken down, which compared heads only.

**Dropped**: `repo/control_claims` and `repo/refill` (workarounds for what the
store must do itself); the `cluster.bootstrap` setting (founding is an act).

**The tests of what is written again or dropped.** No test is deleted. Step 0
lists every test of those parts (`repo_control_claims_test`,
`repo_refill_test`, and those of `pack_store`, `ready_check`, `copy_census`,
`caught_up_gate` and `peer_check`) with the requirement each proves. A test
whose requirement stands is restated against the new port; one whose
behaviour has become the store's goes to Dagda as a red case of theirs and is
kept here at cluster level; one whose requirement has lapsed is named to Tom,
and goes only on his word. The count before and after is in the handoff.

**Branches.** Counts are commits behind and ahead of `develop`.

| Branch | Verdict |
|---|---|
| `feature/spool-sweep` (148 / 551) | It is not the live line: its 551 commits are the plan files, and one edit of `docs/install.md`. It alone holds `TODO/` as it is (27 files; `develop` has 12, untouched since the fork; `main` none). **Merged into `develop` first**, before anything is archived. |
| `clang-mend`, `dagda-0.8.6`, `heard-maintenance`, `hosted-asan`, `ilm`, `ilm-cli`, `ilm-pager`, `index-holders`, `ioc-check`, `live-fixes`, `ls-refs`, `repack`, `stop-calls` | already in `develop`; nothing to take |
| `feature/clone-walk` (0 / 6), `feature/limit-warnings` (0 / 11), `feature/step-deadlines` (4 / 6) | on current `develop`: merged, each after its suite |
| `feature/cluster-model` (63 / 25; 1304 passed, 4 disabled) | the ports for the new model: `develop` merged into it, the suite, then merged; the base of step 2 |
| `feature/ilm-rest` (83 / 49) | the largest work not on `develop`: read, `develop` merged into it, its suite, merged |
| `feature/pack-bounds` (63 / 3), `feature/plugin-api` (63 / 3), `feature/admin-plugin` (83 / 1), `feature/ilm-readme` (83 / 2), `feature/deps` (83 / 1), `feature/control-limit` (61 / 1) | read against `develop`, then merged or their content taken |
| `feature/ssh` (436 / 200) | on an old base: `ilmarinen/ssh/` and its tests are taken by hand as the start of SSH |
| `feature/returned-peer` (97 / 3) | its tests go to Dannan and Dagda as red cases |
| `feature/upgrade-claims` (337 / 36), `feature/dagda-086` (195 / 1) | superseded; archived |
| the live line, each 475 behind: `repo-store` (186, its base), `whole-deadlines` (199), `pack-store-stop` (190), `maintenance-stop` (187), `index-due-tests` (185), `index-due-settings` (215, holds tag 0.1.3), `index-due-live` (175), `control-limit-live` (175), `census-late-answer` (178) | not merged; read for the list of mends (step 0), then archived |

## 3. What the stack will be

Read on 2026-12-28 from Dannan's and Dagda's `TODO/ACTIVE.md`, their designs,
Dagda's guide on its `feature/space-references` and the two contract headers.
The Dagda half has not yet been back to Dagda's session for the check it asked
for; that is step 1's first act.

### Dannan 0.16.0

Its build order and where each step is:

| Step | What | State |
|---|---|---|
| 0 | Contract 2 as headers (`dannan/cluster/`, on `feature/contract-2`) | **built**: "hosts write ports and fakes against it now" |
| 1 | The deciding half and the list's order | written; lands only after the founding that keeps older nodes out |
| 2 | The chain, the found act, joining, silent and retired | written whole on a branch; its break rounds running; next to land |
| 3 | The fence | written on a branch, local; break rounds in hand |
| 4 | Placement over the list, capabilities | **agreed**, unbuilt |
| 5 | The store port change: formations, the close, the held mark, incarnations | **agreed**, unbuilt; waits on the 4.7 model, which has not passed |
| 6 | The directory, changes over several sets, ending a space | **agreed**, unbuilt; waits on the model |
| 7 | Contract 2 working: "where hosts move" | **agreed**, unbuilt |
| 8 | The clock | **agreed**, unbuilt |
| 9 | Founding again and the former member's join | **agreed**, unbuilt |

No date. Its gate: the whole suite, sanitizers, fuzzing, the upgrade proved on
data written by the released 0.15 line, five nodes measured at the 2.5 s
heartbeat, and Tom's yes. "Not to be built on 0.15" is Dannan's rule for its
own step 1, not a rule for hosts.

What the design gives a host (**agreed** unless marked):

- One decided member list, a chain; founding is an explicit act; every other
  node joins. Placement is a pure function of the list. A majority is more
  than half, or half with the first member.
- Events, designed to arrive in order, "exactly once" not promised:
  `member_joined`, `member_silent`, `member_returned`, `member_leaving`,
  `member_retired`, `member_gone`, `set_moving`, `set_reformed`, `hold`,
  `hold_ended`, `incarnation`, `founded_over`, `former_member_joined`,
  `other_founding`, `objects_due`, `lease_wait_ended`, `peer_in_reach`,
  `peer_out_of_reach`. The order for a host is **subscribe first, then read
  the list**, so nothing falls between the two. The working subscription is
  step 7.
- Dannan moves register state when a set changes. It does not move packs. A
  member's retirement proves nothing about our copies; but a host may delay
  its own member's `retired`, with a named reason (gate 8 uses this).
- A hold keeps named sets from re-forming at a loss. It copies nothing and
  never ends by itself.
- With two nodes a decided write may be on one disk until the second has it:
  we ask for a spread of two where both are needed.
- No rolling upgrade from 0.15 (design 3.1): every node stops, 0.16.0 starts
  on the old state directories, one operator act founds over them. It does
  not concern Ilmarinen's first install, which has no old state.
- Answered to us: how this node became a member is in the found answer; a set
  is "not behind" or "behind no holder reached", apart from `caught_up`.
- Memory: idle transfer buffers are given back to a waiter of any class
  (**built**, on its develop). `Budget::reserve()` for loader and speculative
  work and the ledger's ceiling are mended in 0.16.0 (**agreed**). Memory
  owners are named at the repin (`piece_cache_owner`,
  `repo/pack_store.h:132`).
- **message**, in no Dannan document: that dial-out-only members stay
  supported and two of them need a reachable third; any bound on a whole
  node's stop; a mend of `try_acquire()`. Each goes into the statement of
  needs with its test (step 1).

What Dannan's design makes us do: run the found act from `init`; state for
every space, at its opening, whether it is merged or decided; tell Dannan each
store directory and space identity held; handle `arriving`, `stores_lost`,
incarnations, `lease_wait`, late data and the hand-over; seed administrators;
report the contract version.

### Dagda 0.9.0

On Dannan 0.16.0. `dagda/context_v10.h` is declarations only; the served
contract is still 9. Its build order: 1 the header (**built**); 2 one base
tip, and a node's own reads never go back; 3 write level and evidence; 4 the
object read's four answers; 5 object classes served (hosts told, Ilmarinen by
name); 6 the merged spaces' delete rule, with layout v20; 7 collection; 8 many
domains a node and the catalogue; 9 late data, hand-over, returning nodes; 10
decided spaces on Dannan's engine; 11 founding over old stores in place; 12
offers over several keys. Its 6 and 7 wait on nothing of Dannan's; the rest of
5 needs Dannan's 4; 8 to 11 need Dannan's 2, 5, 6 and 9; 12 needs the model.

**Built** (its guide, 0.8.x and the branch):

- A DATA copy owed to a member of the object's set that is away, silent or
  failed its put is a debt on disk before the write answers. It outlives a
  restart and is paid when a node joins or returns, and every 30 s. Absence
  never ends a debt; only the member's retirement does.
- Claims owed to members are durable. A node fetches back what it has claimed
  and lost.
- Evidence for one object: `Objects::copies` and `Control::copies` (holders,
  held, wanted, unanswered, absent, owed), asked of every node present, within
  the caller's deadline. One id a call.
- Published counts: `dagda.store.owed`, `dagda.store.owed_control`,
  `dagda.store.claims_behind`, `dagda.repair.unsourceable`,
  `dagda.gc.values_unsaid`. `store.owed` at 0 is no proof of full copies.

**Agreed** for 0.9.0 and not written, each with its red test first:

- A cluster small at the write: an object written with fewer members than the
  class's copies is owed to members that join later.
- Repair of what nothing names (`2026-12-11-repair-unnamed.md` there), with
  the small-cluster case. Decided 2026-12-28, its reason: "a write accepted on
  one node must be certain to be copied later, with no read and no host's
  help."
- CONTROL for a joiner (a late joiner got the tree and 4 of the 8 objects its
  values name, in its run of 2026-12-27).
- One lane for each peer in the owed pass, so one silent peer holds nothing
  back.
- Its item 8, added from our questions: (a) a node's readiness, "what this
  node should hold and does not, and whether a whole walk has ended since the
  node joined" (names not settled; a count `dagda.store.control_missing` is
  planned); (b) `copies()` shows the configured copies beside `wanted`.
- Collection (its step 7) is **reopened**: by Tom's word of 2026-12-27 ("Old
  data needs to work and be safe. New data needs to be safe.") no code of it
  is written until a design note is agreed. So our collection waits on a
  design that does not yet exist (step 6 here).

**Asked**, not promised: a batched `copies()`. "A need of Ilmarinen's to come
in its statement."

**Message** only: that a peer taking the newest head in 0.7.0 fetched only
what that head changed against its parent, so an object of an earlier commit
could stay on its author alone. It is in our red cases whether or not it is
confirmed.

Cautions on the evidence:

- `wanted` is the set that can be formed from the nodes known now. One node
  alone answers held 1, wanted 1. Until item 8b is served, `held` is compared
  with the class's configured count, which we know because we named the
  classes; an object with any holder `unanswered` or `absent` is not settled.
- For CONTROL, `wanted` is every node known, and that is the right measure:
  CONTROL is held by every member. "Held against 3" is the measure of no
  class in particular.
- `copies()` takes an object, never a node. No call lists what a node holds.
  So "what would be lost if this node went" cannot be asked of the store
  today (need N5, step 1).

What Dagda's contract makes us do (its guide and the v10 header; one reading,
to be checked by its session):

- **Declare, do not register.** No `ReachabilityProvider`.
  `SpaceSpec::values_say_references` is set on every node of the space first;
  then one mutation of ours sets it in the head, for good. From then every
  value names all it keeps alive, DATA and CONTROL, and what the head names
  beside its tree is listed in full (`named_data`, `named_control`): anything
  left out is collected. A value brought by a merge that cannot say all stops
  the release of that space's claims until it is written again
  (`dagda.gc.values_unsaid`).
- **Put under a hold.** An object is put under the hold of the operation that
  will name it, and the hold is given to the commit. A put without one "has
  the grace and no more".
- **Classes are named at the domain's birth and cannot be added.** So
  `control`, `data` and `index`, their copy counts, and any class the forge
  proper will need, are chosen before the found act (need N6).
- **The grace.** A DATA object, and an object no claim here ever named,
  always wait `NodeOptions::garbage_grace` (30 days unless set; never shorter
  than the longest time a node may be away). Only a CONTROL object once
  claimed and released can go sooner, when every member answers. So draft 1's
  "superseded packs gone within a day" holds for no pack, and for no index
  once indexes are DATA. Either stores are sized for the grace, or the node
  frees what its own state no longer names with `Objects::unreferenced` and
  `Objects::remove`, node by node. Which, and the source of the one-day
  figure, is asked of Dagda (step 1); it is designed with collection (step 6).
- A write short of its spread is reported, not refused. Every node of a space
  needs the same options. A node that only stores should still open the
  spaces. Existing register spaces keep later-write-wins unless reformed; a
  space founded on 0.9.0 with no rule named is `keep_both` for good.
- Late data and the hand-over are answered explicitly (`LateDataPort`), an
  empty one too; `no_entry` and `no_such_class` are refusals to handle.
- Placed holders for head spaces (`Policy::replicas`) and objects larger than
  one extent are Dagda 0.10.0. Not planned on: a pack is stored in pieces.
- Layout v20 is its step 6, inside 0.9.0. Our records hold Dagda's object ids
  (`PackBytes.pieces`, pack keys, the multi-pack and reach indexes), so the
  id's size at 0.9.0 is asked in step 1; the formats change at the pin move,
  with nothing to migrate.

### What this means

Four things Ilmarinen needs are not in the store today: copies for a cluster
small at the write, repair of what nothing names, a joiner's CONTROL objects,
and the per-node figure of item 8. All four are agreed for 0.9.0; none is
written; a fifth, collection, has no agreed design. The rules forbid filling
any of them here. So the red cases are ours to write and theirs to turn green,
the pin move does not end until they are, and nothing is installed before
that. Everything that waits on none of them is done first.

## 4. The order of work

Nothing here starts without Tom's word. Each step ends with its gate
(`tools/ci.sh check` and `release` on the build nodes). The simulated cluster
of the suite (Dannan's and Dagda's fixtures, nodes in one process) is what
"a test cluster" means before step 7; nothing is installed anywhere until
then.

0. **Close the old.** No product code changes.
   - `feature/spool-sweep` is merged into `develop`, so the plan, the record
     and the dated designs are on the line of work.
   - Every branch not in `develop` is archived as a git bundle, verified,
     under `build/archive/`, with its head recorded in `COMPLETED.md`; Tom
     keeps a copy where he chooses. No tag is made for it: tags are releases.
     Local branches and the 35 worktrees under `build/` go once bundled or
     merged and clean. No branch or tag on the remote is deleted without
     Tom's word (section 7).
   - One list, by reading, of the live line's mends that `develop` lacks,
     each with a verdict: on a part kept, it is written again on `develop`
     with its test (step 4); on a part written again, it becomes a line of
     that part's design and a test; on a part dropped, it lapses and is named.
   - The list of tests of section 2.
   - The inventory: `ACTIVE.md`'s "Open items" and "Decisions" sifted against
     the 2026-11-29 design and git's floor into what is done, what is owed
     and in which step, and what lapsed with the live nodes. With it, every
     setting of `node/settings` that limits anything, for section 6.
   - `main` and `develop`: `develop` holds `main`'s tag 0.1.1 and is 283
     commits on; `main`'s one local commit strips the plan files. They become
     one line at the next release's merge; until then nothing is done to
     `main` (section 7).
1. **Needs and red cases to Dannan and Dagda**, with the Dagda half of
   section 3 for its check. On Tom's word.
   - The figures Dagda asked for, all eight (objects, their sizes, total DATA
     bytes, the largest repack, the small node's disk, classes, copies,
     nodes), measured, not guessed, on two references: the largest repository
     we hold, and a public repository of git's upper scale. The failed
     cluster's 124 repositories are a floor, not the target.
   - Which question readiness asks: "does this node hold everything it is
     placed to hold, of every class, and has a whole walk ended since it
     joined".
   - Red cases, on their simulated world, counted afterwards for every class
     with no read and no operator: (1) a push on one node of three with one
     away; (2) with one not yet joined; (3) with the author stopped before it
     delivers; (4) Dagda's own: write on one node alone, join two empty
     nodes, stop the writer, read everything; (5) a head that still names an
     object of an earlier commit, taken by a peer that never had the parent.
   - Needs, each with its reason: N1 a batched count for a repository's
     objects; N2 the per-node figure (item 8a) and N3 the configured count
     (8b), with the names; N4 how superseded DATA is freed sooner than the
     grace; N5 a way to learn that a node holds the only copy of something,
     for a retire to be judged; N6 whether classes can be added to a living
     domain; N7 the limits of section 6 that are Dagda's.
   - To Dannan: the events we consume and the order; the dial-out-only
     member, as a test; a bound on a whole node's stop, with the share our
     own drain takes, measured on a small loaded node before anyone promises
     it; the figures it asked for on its two ledger faults.
   - We hold the same cases at our level, disabled by name until the pin
     moves.
2. **Ports and fakes, against the landed headers.** `feature/cluster-model`
   and the branches of section 2 are merged. The ports (`PackObjects`,
   `ControlReads`, `WorkLeases`, decided keys, opening, the found act, the
   hand-over) are finished against contract 2's headers and
   `context_v10.h`, by reading: a pin moves only at a release, so nothing of
   theirs is linked. Each has a scripted fake. The adapters over 0.8.6 that
   exist keep `develop` whole and its suite green; nothing new is built on
   0.8.6. `PackObjects` answers the four counts of section 1. Callers change
   once, here, and never again at the pin move.
3. **The evidence, the part that waits on nothing** (R5). The figure's shape
   and its port: per class, configured, held, owed, and settled or not. The
   census, ready and the API read the port. Behind it today: CONTROL for this
   node by walking what the shards name with `Control::has`, which asks no
   peer, and our own configured counts. Its red is the simulated cluster's
   own shortfalls on 0.8.6. The DATA half per node waits on item 8; the port
   answers "cannot say" until then, and ready treats that as not ready.
4. **Product work that waits on nothing of the rewrite**, from the inventory:
   SSH with the host CA (Ed25519, no RSA); the owed maintenance queue made
   durable or re-derived (law 4; its design was accepted on 2026-12-25); the
   live line's mends on kept parts; the IoC breaches in parts not rewritten,
   with the IoC check test; the manual page; the dependencies' update.
5. **Move the pins**, when Dannan 0.16.0 and Dagda 0.9.0 exist. The adapters
   for contract 2 and version 10; the found act in `init`, with the classes
   and their counts named there; every space stating merged or decided;
   every value naming all it keeps alive, then the declaration; holds over
   every put, in push, index build, LFS upload and fetch; readiness from the
   set states and item 8's figure; names and administrators as designed;
   late data and the hand-over answered; the events followed, subscribe
   first. `pack_store`, the gate, ready, the census and the peer check are
   written here, against the real calls. The record formats take the new id.
   The red cases of step 1 turn green or the step does not end.
6. **Collection and repack**, when Dagda's collection design is agreed: the
   repack under the lease, superseded packs and indexes freed, the limits on
   a fetch and on a write before its commit set against the grace, the LFS
   locks, and the shares for index building and purge on Dannan 0.16.0's
   mechanism (law 2). Then the admin screens for all of it.
7. **Prove it** (section 5): a first install, founded anew; the gates; the
   mirror soak.
8. **The forge proper** (Tom, 2026-12-28: a full forge): issues, pull
   requests and reviews, on storage that has passed step 7. It starts from
   what exists: `2026-12-24-issue-pr.md`, `2026-12-24-workflow.md` and
   `2026-12-24-release.md` (designed, not built), the rule "accept now,
   number when decided" of the cluster model, and the separation of the git
   server from the forge named in the plan. Each new noun is designed and
   sent to Tom first.

What waits on whom: steps 0 to 4 on Tom's word alone. Step 5 on Dannan 0.16.0
and Dagda 0.9.0, which have no date. Step 6 also on a design of Dagda's not
yet agreed. Step 7 on a place to install (section 7).

## 5. The gates before any real repository

These add to the standing gates of the design, which stay as they are: the
real `git` against a cluster, and git's protocol documents, tested. Each is
run with the real `git` on a cluster of real nodes, once, forcing its
condition; where time matters it is stepped or the setting is made short,
never waited out. "Whole" means the figure of R5 shows every class at its
configured copies with nothing owed.

1. Any node down: clone, fetch and push through each of the others.
2. A push to a node cut off alone; it heals; everything it wrote becomes
   whole with no read and no operator.
3. A node joins a cluster that holds repositories. It is not ready until it
   holds what it is placed to hold. Then, in a cluster of no more nodes than
   the copies kept, the oldest repository is cloned from it with every other
   node stopped; in a larger one, with as many others stopped as the copies
   allow.
4. A node's disk is replaced: it becomes whole again by repair alone. What
   that node alone had acknowledged and not yet spread is 4.4's loss: the
   gate checks that it is reported as lost, by name, and that nothing else
   is.
5. The author of a push is stopped before it delivers, and started again:
   what it acknowledged becomes whole. While it is down the others serve
   what they hold and say nothing false.
6. A store is filled to its warning with the grace made short: collection
   frees it, and no push is refused for superseded objects.
7. The first install: the found act from `init` on one node, the rest join;
   `init` again changes nothing. From the second release on, the upgrade
   from the previous tag by that release's own procedure, under load, whole
   before and after. (A first release has no previous tag to upgrade from.)
8. A node is retired: Ilmarinen delays its own member's `retired`, with the
   reason named, until nothing that node holds is short elsewhere. It waits
   on need N5; until that is served the gate is not passed.
9. Scale: the reference repository of git's upper scale is pushed, cloned,
   fetched and repacked, on the smallest node too, against git's own server
   on the same hardware. Times and memory are recorded; "better than git"
   is read from them.
10. If the next cluster has a member that only dials out (section 7): it
    takes a push, is paid its copies and is counted in the figure.

Then a soak as a mirror (R8): every repository pushed to both, the refs and a
full clone compared each day, the figure whole throughout, for a period Tom
names. Only then does anything live on it alone.

## 6. Limits

Every limit met in the reading, with git's equivalent and whose it is. The
inventory of step 0 completes it from `node/settings`. A limit of a lower
layer that a user could meet goes to LDC with its cause before it is fixed
(N7).

| Limit | Value | Whose | git's equivalent | Verdict |
|---|---|---|---|---|
| Writers of one key | 4,096 (`repo/records.h:79`) | ours | none | a defect; designed away at step 5 |
| Maintenance waiting | 1,024 repositories, in memory, the rest dropped | ours | none | a defect (law 4); step 4 |
| The maintenance lease's term | 5 minutes, the space's option | ours | none | delays maintenance after a holder's death; no user meets it; kept |
| A fetch; a write before its commit | 6 h; 1 h; configurable | ours | none | protective; must stay under the grace, refused at start otherwise |
| Push acknowledged on one node | until the debt is paid | the design, 4.4 | a single git server has one disk | kept by Tom's ruling; shown by the figure |
| The CONTROL store | 4 GiB a node by default, configurable, 256 MiB kept free | Dagda | the disk | it refused pushes. With indexes as DATA only shard trees remain; warned of long before; the default goes to Dagda as a defect |
| Collection's grace | 30 days by default, configurable | Dagda | `gc.pruneExpire`, 2 weeks | not a cap; disks are sized for it, or need N4 |
| One object | one extent: 16 MiB by default, to 128 MiB; larger in 0.10.0 | Dagda | none | not the user's: packs and LFS objects are stored in pieces |
| Claims owed to members away | 262,144, then commits are refused | Dagda | none | a push could be refused while a member stays away; to Dagda as a defect |
| Spaces a node, with adverts | about 29, over every hosted system on it | Dannan (64 adverts) and Dagda | none | past it a space still works, and learns of a missed commit later; our shard count is set against it at founding |
| A register's value; its references; a key; a tree node | 64 KiB; 4,096; 8 KiB; 16 MiB | Dagda | none; ref names have no stated limit, 4,096 bytes in practice | each of our records is checked against these in the inventory; a user-sized value goes in an object |
| Classes of a domain | fixed at its birth | Dagda | none | chosen before the found act; N6 |
| Copies kept | 3, spread 2, by default; ours to name per class | Dagda, our choice | 1 | Tom's figure |

## 7. Tom's answers (2026-12-28) and what is open

Answered:

- Nothing starts yet: he reads the plan first.
- Ilmarinen is to be a full forge: issues, pull requests and reviews. A phase
  of its own after the gates pass (step 8).
- One-node push acknowledgement stays and is documented.
- `main`'s local commit that strips the plan files is held.

Open, each with a recommendation:

1. **The word to start, and from which step.** Recommended: steps 0 to 4 now,
   in order; they wait on nothing else, and step 1 is what Dannan and Dagda
   are waiting for.
2. **Tags 0.1.2 and 0.1.3**, which are not on `main` and are not ancestors of
   `develop`. Recommended: they stay as they are, named in the changelog as a
   withdrawn line; the next release is 0.2.0, cut from `main` after
   `develop` is merged to it. The number waits for his yes as every version
   does.
3. **The archive.** Recommended: verified bundles and no tags; local branches
   and worktrees removed; nothing deleted on the remote, where the old
   branches do no harm. The `forge` remote, which pointed at the cluster
   taken down, is removed from the local configuration once its branches are
   bundled.
4. **The classes and copies at founding** (step 5, asked now because they
   cannot be changed later): `control` on every node, `data` and `index` at 3
   copies, spread 2. Recommended as stated, with N6's answer first.
5. **The soak period, and where the next cluster is**, and whether it has a
   member that only dials out (gate 10). Needed by step 7, not before.
