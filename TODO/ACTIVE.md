# Ilmarinen - Active Work

Last updated: 2026-12-27. `COMPLETED.md` is the record; git history has
everything cut from here. The design, with its reasons, is
[`2026-11-29-design.md`](2026-11-29-design.md), agreed by Tom.

The goal (Tom, 2026-12-01): a working cluster on the three live
nodes behind their HAProxy, the real `git` cloning, pushing and fetching
through any node, any node down. It runs today on smart HTTP; SSH is next.
The nodes, their addresses and Tom's answers are in `CLAUDE.local.md`.

## Resume here

**First: the forge's control store** (its fault found 2026-12-26, 18:56Z; the
record is in COMPLETED). Pushes work again through all four live nodes since
20:26Z that day, on 0.1.2. **There is no all-clear.** Tom, directly: "I'll want
to see that 4GiB shrinking before you tell cluster it's fixed", and, asked how:
"Wait for step 7". 0.1.2 raises the cap and 0.1.3 slows the growth; neither
frees a byte.

**Tom's order** (2026-12-26, through LDC): "just install 0.1.2 and raise limits,
get everyone to push, then work on exclusively with dannan, dagda, and ilmarinen
until we have a stable, working, long term forge." The order to it, accepted by
LDC: (a) 0.1.3; (g) a node warns, and shows in its health, well before a store or
pack limit is reached, with a test; (b) repack on the live nodes; (c) references
declared, with Dagda's step 7; (d) the new Dannan and Dagda line; (e) the whole
gate on that build, sanitizers too; (f) the move, rehearsed on a copy, then one
announced stop. SSH, the admin page, pack bounds, releases and issues wait behind
these (Tom, 2026-12-26: "Yes, SSH waits").

**In progress, 2026-12-27:**

- **(a) is done:** 0.1.3 is on all four live nodes and tagged on 620282c, main untouched
  (COMPLETED). LDC holds the notice for Lir, whose session is not running.
- **The rewritten histories are on the forge**, all four repositories (COMPLETED); no push
  is held back any more, fast-forward only. Left: node trees cloned afresh before the next
  build that fetches from their `.git`, and the untouched mirror let go when LDC agrees.
  GitHub's refs for pull requests 1 and 2 keep old commits, which only GitHub removes. An
  old commit still served by id on the forge is a gap until step 7. Commit ids quoted here
  from before the rewrite may name old commits.
- **The 0.1.3 fixes are on develop** (af73d17, both remotes; `limits1`, COMPLETED), the limit
  tests in the form LDC ruled. Its hosted runs passed: check, release,
  clang, coverage, admin and CodeQL. **No sanitizer runs there**: the hosted CI has no ASan or
  TSan job, though the gates count on it for them, so develop has had neither on af73d17. LDC
  (its call): stop-calls lands on its own whole suite and that green hosted run; the whole suite
  under ASan on develop straight after, on a build node, and a report there stops the next
  landing; TSan waits for the Dagda repin.
- Hosted CI has an ASan and UBSan job (3ca0de1, COMPLETED); each push to develop has its run
  read once and told to LDC, and a red there stops the next landing.
- No test covers the limit of a branch looked for through many pages of refs.
- **The stop's remaining holder** (by reading, asked by LDC): a directory or shard call out
  in Dagda (a head read, a commit) holds its service until Dagda answers, by limits of 20 s
  to 1 h, past the stop's 10 s wait, so with a silent peer the logged fallback can be met in
  ordinary running. The mend, ours: `Directory` and `Repositories` get a stop as the pack
  store has, ending what is out through its own completion, a cut commit answered as not
  known, never as failed; Dagda's late answer reaches only state the call owns. The next
  commit on develop after live-fixes merges (begun on feature/stop-calls,
  build/wt-calls, from e648b39), and a condition of the new-line release (LDC).
  Red first: a head read and a commit held by a silent peer, the service gone within the
  wait; and Dagda answering after its store has stopped, run under ASan, touching nothing
  freed.
  Written on feature/stop-calls (tests, then code), `tools/ci.sh check` passed, compiled
  under ASan: `limit::CallsOut` (`call`, `out`, `stop`); `Directory` keeps one shared
  `Registers`, each step of a call ended by the stop and none begun after it;
  `Repositories` ends each call at its own result, a cut commit `Committed::Result::failed`
  with no outcomes, which a push reports as unconfirmed; the daemon stops both before the pack
  store. Left, in order:
  - Every stop test has been seen red (`calls1`, `calls2`; COMPLETED) but one, which ends by
    signal 11 on one build node and by its assertions on another. `stopasan` (its build being
    finished): that
    test on the stop that does nothing, under ASan, to say whether it is the old code's known
    late answer or something new. LDC wants that answer before the merge.
  - The stop tests under ASan and UBSan: done, 15 passed, no report (`calls-asan`, COMPLETED).
  - The merge to develop (the branch already holds all of it); then into feature/cluster-model.
- **The shard's and pack store's calls get the recorded-deadline proof too** (LDC, after
  stop-calls, a condition of the new-line release): a step of theirs given a fresh whole limit
  is the same fault. A recorder in front of each, their real adapters wired in the composition
  root, each test seen red. It takes in the two tests of `HttpLfsTest` and the shard half
  named under Decisions. Begun on feature/step-deadlines (build/wt-steps, from stop-calls, not
  pushed): `repo::ShardSpaces`, the port `Repositories` is handed, its adapter made in the
  composition root (66bd43f), and `RecordedShards`, the shard's recorder, on one clock and one
  list of steps with the directory's (a509da1). By it now: a batch's look-ups, a creation's
  shard commit and the directory's after it, the README's first read of its shard.
  `tools/ci.sh check` passed. `shards1` (COMPLETED): the
  three tests red on code broken by hand, each at the step given a fresh limit; on the good code
  17 passed and **one failed, `AReadmesRepositoryIsReadInOneLimit`, by a fault of the test**: a
  load asks whether it is caught up for 5 s at most, on purpose (`repo/snapshot.cpp:67`), and
  the test wanted the request's whole remainder there. The test now holds that question
  to the shorter of the two and the step after it, the meta's look-up, to the request's end
  (240f0c4). `readme1`: red by that step on the broken code, but **red on the good code too, by a
  second fault of the test**: a load's limit runs on the pack store's clock, which was the
  fixture's and not the recorder's, so the caught-up round's time was not seen (599288 ms given
  where 599200 were left). The daemon has one clock. Mended (eb7ed05): the service is given a pack
  store on the recorder's clock. `readme1` is queued: that test red and green once more. Left after it: the
  recorder merged into feature/cluster-model with stop-calls, then the pack store's in front of
  `PackObjects`, and a download's reads by it.
- **A reader of a pack piece could fail by another reader's limit** (found by reading; on
  develop, on feature/cluster-model and in 0.1.3). One load served every reader of a piece,
  was given the first reader's time, and its end was everyone's. Mended on
  feature/cluster-model (0efefca; tests 6532b70; `tools/ci.sh check` passed), proven by
  `piece1`: the three `SharedPieceTest` tests red on 6532b70, each alone, then green (21 tests) on
  2716ba1, and that branch's whole suite with it (COMPLETED). It ships with the new line. No 0.1.4: of 47 failed piece reads in the live journals since 2026-12-25 all
  say "unavailable" and none "past its deadline"; the last was before 0.1.3 went on. All 47 are
  maintenance's reachability index builds, none beside a restart, and no line of a lost peer
  was found; slow-answer warnings stood beside the eight looked at. **Cause open**, kept
  beside the slow-answer finding (LDC). The small node's count of cancelled memory waits is
  a second finding, Dagda's and Dannan's: it rises one per 25 ms for 300 s at a time, at
  irregular gaps. That is `DistributedStore::read_memory` of Dagda 0.7.0
  (distributed_store.cpp:2488): a read with no deadline waits `call_no_progress` in 25 ms
  slices. They are speculative reads (the owed-copy pass or the catch-up, says Dagda), so not
  our pack reads.
  **Probable cause, not proven** (the counters do not name the holder): Dannan's transfer
  buffer pool charges idle buffers as speculative and not reclaimable, up to 256 MiB, and that
  node's speculative share is 64 MiB (448 MiB on the others, which have no cancelled wait). An
  extent of 16 MiB fits only while at most 48 MiB is so held. All 171 minutes of rising waits
  had at least 52 MiB of memory not reclaimable; no minute below that had any. LDC has taken
  the pool to Dannan, for 0.16.0. The small node (forge3) was drained and restarted once at
  22:19Z on 2026-12-27 (Tom's yes), same 0.1.3: 179419 cancelled waits and 443904 kB resident
  before, 0 and 139904 kB after, a push and a fetch proven through it. That resets the pool and
  mends nothing; the counter is read again an hour later.
  Dagda's and LDC's other questions are answered (Decisions); 0.1.3 publishes no Dagda status,
  so whether that node is short of copies, and the size of each space's clock, are not known.
- On feature/cluster-model the pack store was not stopped first either: picked as 0d396bc,
  its two tests green (`index2`) and the whole suite on the tip since (`piece1`; COMPLETED).
- **feature/cluster-model is committed** (2868cab to 0d396bc; not pushed; 35dfbdb and d4de9d8 are
  the stop order, picked from live-fixes without its held-push test, whose fixture is not
  there: the daemon's order is held there by `NodeLastHolder` alone until live-fixes reaches it
  through develop), its eight failures mended (COMPLETED, `model4`), its whole suite green on
  12b4158 (`index1`); 0d396bc since has passed `tools/ci.sh check` and its own two tests.
- **A push that ends early could end the node, on a path the daemon does not take today**
  (found by reading, 2026-12-27, tracing `model4`'s signal 11). A push reads objects back only
  to check a fast-forward for someone who may not force; the daemon starts a push only with
  write access and passes that as leave to force, so nothing is read. It becomes live with a
  protected branch or a level that may not force. LDC told. `serve` answered at the first
  read that failed or was late with other reads still out; the push then dropped its new
  pack's file, and a queued read of it went through a null pointer. Law 1. On
  **feature/live-fixes** and, the same commits, **feature/cluster-model**:
  three `ServeReadsTest` tests and the mend (`serve` answers only once every read it asked for
  is back; each read of the new pack holds the file itself), a push-level test on an executor
  held by hand (`test/fixtures/held_executor.h`), a second `finish` refused by name, and a
  test that a push by one who may force reads nothing of its pack back. Proven red and green
  (`serve1`), with both branches' whole suites since (`stop1`, `model5`; COMPLETED).
  live-fixes is merged into limit-warnings and clone-walk, checked, not compiled since.
- **The same on live 0.1.3**, as unreachable there: the file is one std::ifstream shared by
  every read on a pool of several threads. LDC's condition for no 0.1.4 is met (Decisions,
  COMPLETED). The tests of both hazards must exist before any level that may not force, or any
  protected branch.
- **0.1.3 has no repack at all** (read on 620282c, 2026-12-27), so a repack that fails at every
  run is no part of why the store has not shrunk. What it does have, as develop has: an index
  build writes the multi-pack index into the control store before it reads the packs, so a
  build that then fails leaves one there that nothing names, until step 7. The live journals,
  read one node at a time: no build has ended short since 0.1.3 went on; the last was at 01:58Z
  on 2026-12-27, and every repository that had one has been built since on some node. LDC's ruling: the index is
  written only once the packs are read, red test first, with the new-line release. Done on
  feature/cluster-model (COMPLETED, `index1`). Wanted when
  quiet, read only: how many such indexes lie in the control stores, and their bytes.
- **(g), the warnings before a limit** (`2026-12-27-limit-warnings.md`, accepted), on
  feature/limit-warnings (build/wt-warn, from feature/live-fixes, not pushed). Written and
  committed, tests first (a1312ba; 86d29bc with live-fixes' compile mend); `tools/ci.sh check` passed there:
  - the stores (`node/fill_watch`, `storage.warn_percent`, `storage.alarm_percent`, the
    figures in the counters line);
  - the packs outside the indexes (`node/index_watch`, `Snapshot::packs_indexed`, told by
    each run, each fetch, the daily walk and the purge);
  - the wiring in `tools/ilmarinend.cpp`, config.yaml, docs/install.md, the changelog.

  The named tests ran: 44 passed, 1 failed, a test's own fault (it asked a node about a
  shard nobody had written, which rightly answers that it cannot say). The code that never
  warns failed as it must, then crashed in a test that read the last of an empty list. Both
  tests are mended (cc74f6d) and `warn1` ran again: 45 passed; red, 24 failed and 21 passed
  with no crash (COMPLETED). The two `NodeFigures`
  among the 21 not judged before are develop's own tests, unedited by the branch, so they
  rightly pass without it. The design's test 5 is
  `NodeStoreLimit` (node_store_limit_test.cpp):
  small control stores filled by pushes. Live-fixes is merged in with the stop order's mend
  (e8bc9c2, `tools/ci.sh check` passed). Next: the whole suite, then the merge, after
  feature/live-fixes.

- **The clone walk's mend** (`2026-12-27-clone-walk.md`, draft 2) is on feature/clone-walk
  (build/wt-walk, from feature/live-fixes 65d5826, not pushed; tip 26209fd). `walk1` ran on c131c09: on
  the old selection 8 of the 15 `ReachSelectTest` failed; the 7 that passed
  have every want bitmapped and nothing outside the index, which the old one answered too:
  they hold what the mend must keep. On the mended one 18 passed, none failed, then the crash above, which is
  live-fixes'; so the rest of the green half has not run. Live-fixes is merged in
  since, with that mend (26209fd, `tools/ci.sh check` passed). Left after the green half: the figure on a history
  of 100,000 commits (the design's test 8), the merge after live-fixes. It
  ships in the release that moves to the new line, with (b), (c) and (d).

**Rules for the live nodes until then:**

- **The rehearsal before the move also stops a new daemon with a push held open** past the
  drain, and reads that the requests end before the store: no test drives the daemon's own
  `on_stop`, only the function it calls and the service's token.
- **Before a 0.1.3 daemon is stopped** (the move, its rehearsal): the node is out of the proxy
  and no git request is open on it, for the stop order's fault above.
- A read goes to one node, one request at a time (LDC). The copies route no longer ends a
  0.1.3 daemon, but is still asked of one node at a time.
- Every node's control limit is 100 GiB; at most 4.7 GB is used. The stores' sizes are read
  by hand; LDC asks Dagda for the counter of slow answers.
- A clone just after a large push is slow until the index build ends.
- On each node, to be removed: `ilmarinend.before-limit` after 20:26Z 2026-12-27, and
  `*.before-013` once the install has settled.
- **To look at: an idle daemon took about 15 s to stop** in `clone013`, `clone014` and
  `clone015`. Not traced. It is inside the unit's 90 s; allow for it in each restart.
- **An old commit is still served by its id after a forced push** (`whole013`, both
  repositories). LDC takes it to Tom as a gap until Dagda's step 7 collects.
- **Found by a test of ours, 2026-12-27: a slow body is cut though it moves.** Dannan
  0.14.2 answers a body read once its piece (64 KiB) is full, and counts progress only
  then, so an LFS object or a push slower than about 550 bytes a second is ended at the
  idle limit (120 s). The installed release does the same. Dannan's develop counts every
  read as progress but still fills the piece, so at (d) our own wait in `feed_object`
  must go, the route's idle limit doing its work, a test of a slow upload that keeps
  moving red first (LDC, 2026-12-27, who accepted it as a known gap of 0.1.3).
- **The live nodes are not installed from a package.** Their files are under `/opt/ilmarinen`
  by hand, with their own `libdannan.so.0.14` found by `LD_LIBRARY_PATH`, so a package upgrade
  does not reach the daemon. All four load 0.14.2 since 0.1.3. Later work: install from the
  package (LDC).
- **A stop has no promised length on the live line** (Tom, 2026-12-26: "Ship, gap recorded").
  Dagda 0.7.0's `ensure_local` and `offer` take no deadline, and hold a pool thread at
  `repo/pack_store.cpp:272`, `:317` and `:375`. No node is stopped while an index build runs.
  At (d): LDC's test, silent peers and a build in the middle of a write, the stop inside its
  bound; and a test of the daemon's own order of stopping, which has none.
- **develop has every fault 0.1.3 mended** until feature/live-fixes merges: the depth fault,
  the copy census's crash, the shutdown flaw, the deadlines, the lost answers.
- **The shrink** waits on Dagda's step 7, which reaches us with the whole 0.9.0
  line, not before it (Tom, 2026-12-26, through LDC: there is one release); then
  all four nodes move in one announced stop, which needs Tom's fresh yes. Tom's
  grace for superseded control objects is "Sooner, as proposed". It cannot reach
  nodes on 0.7.0. Dagda plans to compact control packs until no dead bytes are
  left, and to give objects superseded before the declaration the short grace
  where the space's own claim shows a commit named them; whether 0.7.0's claims
  show that is still to be proven. One held only by a host's own claim, or by a
  commit that never landed, waits 30 days. Ours is in Open items, "Collection".
- **To measure the shrink from,** `du -sb` of `metadata-objects` on 2026-12-26,
  in the order installed: 4295318852, 4293330055, 4293602334, 2286032964.
- **Never delete** the owed-copies file on a live node; its "compaction failed" warning on
  0.7.0 is harmless (mended since 0.8.5). Seen on forge3 at 0.1.3's install.

Ilmarinen may go on with development (Tom, that evening); Dannan and Dagda are
ahead of it in the queue for cores.

**The order now** (Tom, 2026-12-26, through LDC: "the focus is on building out
and integrating with the new Dannan/Dagda structure ... Everything comes
through you ... All work that can be got on with must happen contonuosly
until, something blocks it"). All work was stopped from 2026-12-25 until then.
1. **Conform to the cluster model**, designed in `2026-12-26-cluster-model.md`
   (draft 1, not reviewed), on feature/cluster-model (build/wt-model, from
   feature/plugin-api's e24a7b1). Committed there (a12b597), built and tested, each
   with its fake and tests:
   - faults 1, 2, 3 and 5 of that file: 503 for a push that ran out of time or
     could not read, the store's answer carried on every read, `missing_objects`
     with an `answer`;
   - ports: founding (`node/found_act.h`, `make_cluster`), index reads
     (`repo/control_reads`), objects (`repo/pack_objects`), the maintenance
     lease (`repo/work_leases`) and its keeping by a term (`repo/term_leases`),
     decided keys (`directory/decided_keys.h`), the wait for a space to open
     (`node/await_opening`, 6 tests), and the directory's hand-over
     (`directory/late_records`, 8 tests);
   - administrators as grants (Decisions): the record (kind 14), and on
     `Directory` `give_administrator`, `end_administrator`, `is_administrator`
     and `grants_of`, with 6 tests and their breaks;
   - the store's answer in `serve` and `read_objects` (2 tests): a range whose
     every copy is lost is damage naming its pack, one out of reach is not;
   - names: `directory/name_claims` (17 tests) and `directory/name_keeping` (25):
     each create, rename and delete leaves a `name-owed` entry, and the create,
     change and delete of users and repositories in `NameKeeping` write, settle,
     and take back a write whose name is another's;
   - a piece read that throws before it begins ends its waiters, with a test.
   Fault 4 is on feature/heard-maintenance (build/wt-heard, from develop
   d5cc707), uncommitted and never compiled: `MaintenanceSchedule::after_heard`
   and 4 tests.
   **A lost pack** ("A lost pack, as it is built" in the design) is written
   with its 12 tests: the load and maintenance (5), `PushCommand` (2), the push
   (3), the git service (1), the README (1). Each was seen red by a
   deliberate break.
   **Next, in order:** (b) `heard1` the same way, on 0.8.6's
   prefix (it is from develop); (c) **marked names** (the design,
   "Marked names"): written in `directory/`, the API,
   the sign-in refusal and the docs, their tests seen green and red in `model3`. The
   administrator role's callers move to the grants, which waits on
   nothing, and the hand-over is wired after them.
   **Waits on Dannan's and Dagda's calls being served** (LDC tells each): the
   adapters; `init` on `make_cluster` (D1); `after_heard`, readiness and owed
   names on events (D3, D4); the callers (`api/service.cpp`, `node/init.cpp`,
   `repo/purge.cpp`) moved to `NameKeeping`, with `name_unconfirmed` in the API,
   since a stand-in for decided keys in the daemon would be a stopgap;
   `holds_name` following the decided value. `create_org` has no caller and no
   delete to take it back by, so it goes with its routes.
   **Headers so far** (declarations only, corrections to LDC): Dannan's contract
   2, feature/contract-2 e34cf0bb, `dannan/build/wt-contract2/dannan/cluster/`;
   Dagda's v10, feature/cluster-contract 2bd42dd22,
   `dagda/build/wt-contract/dagda/context_v10.h`. The class change is served at
   Dagda's step 5, G1 at its step 6.
   **Draft 4g** was answered with no objection, entries 1 to 131 (text
   f3dba9e4e561105e, 2026-12-26); 132, on an old administrators' record, was
   added after. **Hold** (Dannan, through LDC): nothing over
   several keys or several sets is built until 4.7 passes its model; nothing of
   ours is.
   Dagda (through LDC): its merged read tells a removed key, with the removal's
   version, from one never held, while the marker lives; after that the two look
   alike. Our owed entry that says `removed` counts as 115's marker, kept until
   the claim is freed, where no live thing stands under the id (entry 122). Grants, ended
   by a value, need no space of their own (entry 129). LDC was told that the kit's `UserStore`, kept
   in Dagda, is wanted for our admin interface's users; Dagda
   builds that adapter after its step 6 (LDC). Entry 115's change
   ("Names, as entry 115 is built" in the design) is written with its tests. Our gap, the hand-over of
   head spaces with a host's codec and merge, is agreed by Dagda (LDC): the
   header's third revision declares a read of the brought head (its record, its
   state as bytes for our codec, a tree reader) and one call that merges it by
   the space's own merge, keeping each commit's dots; the code comes at Dagda's
   step 9. Brought below the dropped frontier is refused unless the host says so
   explicitly. Until then a former member's lone pushes stay on that node as a
   batch. 4g and Dagda's second
   header revision answer what we asked: the found and join answers carry the
   cause, `SetState` has `not_behind` and `holders_reached`, `ClassedObjects`
   has `ensure_local`, a write's `spread_sought` is bounded by the members, and
   a miss under `handover` is not final. The ports were read against the revised
   headers and fit (the design, "The ports read against the revised headers").
   2. **feature/plugin-api is committed**, b3cc1f5 (build/wt-api), green
   (COMPLETED, 2026-12-26), not pushed. Next there: develop merged in (three
   conflicts, below), the two HTTPS call tests, red first, in their own commit,
   and Lugh's 902ce5f with its logger before it merges to develop.
3. Behind those: pack bounds step 3, the index move (likely replaced by an
   object class), pack bounds steps 4 to 6, SSH, the admin's own listener.
- **0.2.0 is built on the new structure** (Tom, 2026-12-26, Decisions). Below,
  what is to be done "at the repin" to Dannan 0.16.0 or Dagda 0.9.0 is done at
  the move to the new structure; no pin to either is made.
- The build nodes' source trees are compared (2026-12-26, told to LDC): the 22
  scripts and sources held only there, and three loose scripts, are in
  `build/scratch/node-copies/`. Not compared: the sibling clones, the
  rehearsals, the logs, files over 2 MB: those stay. The
  compared trees were removed that day by LDC's leave, 9 on one node and 6 on
  the other, each looked at first, and `trial` and `trial-check` with them;
  `bounds`, `model` and `dagda-0.8.6` stay.
- The admin trial is stopped (Tom, 2026-12-26).
- Feature branches commit and push freely (Tom, 2026-12-26); a merge to
  develop, a tag or a release needs a fresh yes.
- Develop merges into feature/plugin-api, and that into feature/cluster-model
  once its own work is committed; it
  conflicts in `test/fixtures/held.h`, `test/repo_maintenance_test.cpp` and
  `tools/ilmarinend.cpp`.
- Questions go to LDC, who puts them to Tom. Nothing of 4.7's several-keys rule
  is built until its model passes.

**The order before the cluster model** (kept for its detail; where it differs
from the above, the above wins):
(Tom, 2026-12-25, through LDC: "Wait for Dagda 0.9.0", then "0.2.0 carrying SSH
too"):
1. **The next release is 0.2.0; there is no 0.1.2.** It holds everything
   planned for 0.1.2, SSH, the plugin's API side, law 2's three gaps, pack
   indexes as DATA, Dannan 0.16.0 and Dagda 0.9.0, and ships when Dagda 0.9.0
   is tagged and SSH is done. No Dagda 0.8.7, no release on 0.8.6 and no tsan
   suppression (Decisions). Where a line below or in Decisions says 0.1.2 for
   work not yet released, read 0.2.0.
   develop is **d5cc707** on both remotes and calls itself 0.2.0, on Dannan
   0.14.2 and Dagda 0.8.6, where it stays until 0.9.0 is tagged. 7899381 was
   green in every step but tsan, which stops at Dagda's lock-order report,
   mended in 0.9.0 (COMPLETED, 2026-12-25); since then 386cde4 has had
   `check` and the g++ Release suite, and d5cc707 passed hosted CI (clang
   included) and CodeQL.
   Owed before 0.2.0, once each on the tip with the repin and SSH: clang, asan
   and tsan with the rest of the full matrix. 5a8b045's tsan step has had no
   complete run as committed.
   - The trial's build, feature/plugin-api (designed in
     `2026-12-24-plugin-api.md`, "The trial's wiring"), is done (item 2 above).
     a. Known in that build: Lugh's client d71d9ad may use its HTTPS
        client after it is gone when the node stops during a key fetch
        (`tools/ilmarinend.cpp:359`; by reading, not seen). Mended in
        feature/admin-verifier 902ce5f: taken at the next build, before this
        branch merges, with its optional `settings.keys.logger`.
     b. **Next, its own commit there:** a whole HTTPS request through ilm's
        `HttpRequester` to a loopback server with its own CA, and one refused
        under another CA; red first with the trust line removed (LDC). Draft,
        not compiled: `build/scratch/https-call.py`. Dannan 0.15.0 refuses an
        outgoing connection with no `ClientTls::trust`. develop's ilm names
        none and leans on 0.14.2's fallback to the system's; this branch names
        it, as does Lugh's client (by reading), so the branch merges with the
        repin, never after it.
   - **Meanwhile on develop** (LDC), in this order, each test red first; each
     step is pushed to both remotes once green (LDC, 2026-12-25):
     1. gap 3, owed maintenance never lost: done, 386cde4 (COMPLETED).
     2. pack indexes as DATA: `2026-12-24-pack-indexes.md`, with the fixed
        pack bounds first, on feature/pack-bounds (`build/wt-bounds`, from
        fb3a947; at d23cc2a; its million-object test red until the count
        goes), designed in `2026-12-25-pack-bounds.md` (draft 2, accepted by LDC 2026-12-25: tables read and written by
        call, a reserve on the spool; tables and count now, its steps 4 to 6
        after the index move): `PackLimits::max_objects`
        (`git/pack.h:103`, refused at `git/pack.cpp:144`), a push past
        1,048,576 objects forced, and the index check reached by one; then the LFS record change and the 1 TiB pack
        limit. Its record change is one way, made at the same stop as Dagda's.
        **Pack bounds' step 1 is committed** (ebd8bb7, local; COMPLETED,
        2026-12-25). The million-object push stays in the tree, red until
        step 3 and left out of the runs until then. Not looked at: whether the
        reserve should cover an LFS upload too (`http/git_service.cpp:606`).
        **Step 2 is committed** (d23cc2a, local; COMPLETED, 2026-12-25), the
        push fault's fix with it. Two of its new tests passed over the
        stand-ins and are seen red first in step 3's run
        (`FollowsADeltaOnAnOutsideBaseToTheDeltasOnIt`,
        `AnOfsDeltaOnWhatIsNoEntryIsRefused`). The trial
        build's second run was cut at its red stage when its node went down
        (2026-12-25), nothing shown, and is queued again first, in
        our one place; step 3 is queued when it ends. Step 2 is
        accepted by LDC on conditions: that red run is reported by name, and
        `check` and the sanitizers run at the milestone, before the branch
        merges.
        **In hand: step 3**, applied in `build/wt-bounds`, uncommitted, not
        yet run (`build/scratch/bounds3.sh`, result `bounds3.log`): those two
        tests red, its own three red on step 2's code, then the whole suite,
        the million-object push included. It is
        the count: `PackLimits::max_objects` goes (no setting: the header's 32 bits are the bound), refused at `git/pack.cpp:140`, set in
        `git_pack_test.cpp:269` and both pack fuzz targets. Its tests: a header
        of 2^32 - 1 objects is taken and refused only for ending early, in the
        place of the old bound's; the million-object push, cloned from another
        node with every id compared;
        a push of over 3.27 million objects refused by the index check, run
        once at the real 128 MiB. `docs/install.md:216` and the changelog's
        lines on 1,048,576 objects go with it.
     3. SSH: develop merged into feature/ssh (373 commits behind), then the
        rest of `2026-12-07-ssh.md`.
   - **Waits on LDC's word** that Dagda 0.9.0 is tagged. Then: the pins to
     Dannan 0.16.0 and Dagda 0.9.0, with the port made on feature/plugin-api
     (item 2); the lone tsan case removed, since 0.9.0 has 32 stripes; what
     decides on a lease's `why`, or a read's, moved to `settled` and
     `view->unheard`; LLMS.yaml read; the whole gate once, tsan with the
     detector on for every test; counts to LDC.
   - **Open, with Dannan and Dagda (LDC, 2026-12-25): who founds a cluster.**
     Neither develop nor feature/plugin-api sets `agreement_genesis` or calls
     `Context::founding().found()` (by search, not run). Wanted before the
     repin: whether each hosted system calls it, and whether Dagda's leases,
     which our repack takes, need a founded cluster.
   - The tag, the merge to main and the deploy each wait for Tom's fresh yes.
     The deploy now carries a one-way move: a whole-cluster stop, planned,
     announced and backed up, with his yes.
   - At that repin, law 2's gaps 1 and 2 on Dannan's shares, tests red first.
   - **Fault, by reading, not reproduced: the directory's reads trust what the
     node already holds** (`directory/directory.cpp:71` and every other
     `registers().get`). Dagda, 2026-12-25: `get` asks no peer and cannot say
     that the node is cut off or behind. So a good new token can get 401, not
     503, and a token revoked elsewhere is taken until the newer head comes.
     Not checked: 0.1.1, and how far the caught-up gate narrows it. Designed,
     draft 3, no code: `2026-12-25-directory-reads.md`, accepted by LDC. One fresh
     `caught_up` a request, 503 when the node cannot say, no majority commits
     (they would undo Tom's 2026-12-02 ruling). A node that
     cannot say serves a token it holds (Tom). At the 0.9.0 repin.
   - A push of over 3.27 million objects was never acknowledged, since a pack
     over 1,048,576 objects is refused as it is read, in 0.1.1 too; f4889a7's
     message says otherwise.
   Beside the gate: Tom's storage order (2026-12-24, through LDC): any number
   of nodes, coming and going, each adding redundancy and capacity, none
   special, no permanent role; a whole copy on every node is right for small
   data all nodes read. The audit went to LDC that day; no code changes until
   LDC and Tom sequence them. Gaps: refs, push and LFS entries and pack indexes
   are whole on every node (`repo/shard.cpp:669`, `repo/pack_store.cpp:274`;
   Dagda refuses `replicas: N` as yet); no way to retire a node lost for good,
   and repack counts it (`repo/maintenance.cpp:565`). LDC accepted it and
   the line it draws (accounts and the repository list are a valid whole copy).
   Reading for the pack indexes' design found two more caps, neither run nor near anything live: an LFS object over 128 GiB is refused, and one
   near that size stored on both sides of a split may stop its shard
   reconciling; a pack over 1 TiB is refused. Issue numbers are given under a
   lease any node can take; where issues, pull requests and workflow logs live
   is settled before they are built. Tom's answer on stops (2026-12-24,
   through LDC): a one-time whole-cluster stop for a format change stays
   allowed, announced, with his yes and a way back; upgrades node by node are
   required from Dagda 0.10.0. Dannan 0.16.0 now waits for Dannan's placement
   design, so everything here that needs it waits longer.
2. **Also in 0.2.0, on its own branch until the tags**: the plugin's API side, on Dannan 0.16.0's kit, and the
   move to Dannan 0.16.0 with Dagda 0.9.0 and 0.10.0 (each one way; the deploy
   stops the whole cluster, and that stop is planned and backed up). It may be
   built on feature/plugin-api (`build/wt-api`), and merges only
   after both tags. Design: `2026-12-24-plugin-api.md`. **In hand there**,
   committed, local: the port to Dannan 0.16.0 and Dagda's develop, with the
   verifier and the cluster list (`ilmarinen/admin/`), the store's key as
   **version 1** of the cluster key file (version 2's cannot open the data),
   the roots `ilm` asks for over TLS alone, the piece cache's memory owner by
   name, and the TLS lists (`ilmarinen/http/tls.{h,cpp}`: the hybrid, then
   `/X25519:P-256:P-384`; `tls.relaxations.https.key_exchange.refuse` and
   `.https.certificate.refuse`). Every new test was seen red by its own
   assertion, in two runs (373 passed, 21 failed; then, with the TLS lists
   wrong on purpose, 388 passed, 6 failed). `install.md` and `LLMS.yaml` are written on the branch;
   the changelog and what README says of traffic between nodes are not.
   **Next**:
   1. The changelog and README on traffic between nodes. The branch's whole
      suite is green at e24a7b1, develop merged in (1157 passed, 4 disabled;
      Release, g++, warnings as errors; 2026-12-25); no clang or sanitizer
      run on it. Open from it: after a split on Dannan 0.16.0's simulated
      nodes a late push comes back 27.6 s after the heal, likely a fault
      of the simulated network and not of the library: Dannan found theirs left
      calls waiting on a closed route until the 30 s budget ran out, and mended
      it on develop (5c3ff092; 27.3 to 27.5 s became 567 to 594 ms). Ours is not
      measured again yet: do so when the new line's fixtures are taken (d), and
      send Dannan the case if it stays slow. At the Dagda 0.9.0 repin a
      read is whole only when `view->short_why` and `view->unheard` are both
      empty: check what of ours reads `why` alone.
   2. The wiring in the root, now for the trial (the order above): Api, Common, DannanRoutes, the version advert,
      the page and module under `/admin/` (no clash with the git routes, which
      are added first), CORS, one OpenAPI document, the `/health` test.
   3. The standalone page's sign-on through the kit's own (Decisions), once a
      prefix holds it.
   4. The rest of that repin, below: `fold_case`, `refuse_wide_integers`,
      ReturnedPeerTest.
   `release`, `issue`+`pr` and `workflow` come after 0.2.0; their order is
   asked of Tom then.
Who waits on what: the plugin's use in the live console waits on Dannan
0.16.0 and on Lugh there, whose start waits for its cluster (Tom to Lugh,
told us 2026-12-23). Lugh and Tir Admin each change the live HAProxies for
themselves, and Ilmarinen reads the diff first. Tir Admin's, for the console
(as Tir Admin told us, 2026-12-24: Tom approved it, one node at a time, each
node's diff read by Ilmarinen before it is loaded), waits for Lugh's directory
on the cluster. Before the first diff it will ask for a read-only look at the
fourth node's HAProxy, OpenSSL and certbot versions and the shape of its proxy
file. Nothing is asked until then; Lugh's change still needs Tom's yes.
The GitHub Actions are pinned by commit at their latest;
React Router 8 is not taken, as tir-admin-ui's range and Debian's Node 20
hold 7.

**In hand: the rest of 0.1.2** (Tom, 2026-12-21, through LDC, the
coordinating session: "carry on with
0.1.2"; the 2026-12-16 stop is lifted for it). Each change tested first,
builds on a claimed Pi. No tag, release push or deploy without his fresh yes.
The scheduler serves Ilmarinen fifth (Tom, through LDC, 2026-12-21).
- All of it is on develop (COMPLETED.md; the gate is in the order above).
- feature/returned-peer keeps ReturnedPeerTest until Dannan 0.16.0; it is
   then put on develop anew, as its other parts are there already.
- Open on `ilm`:
   - `editor` stays kept and shown: no ilm command takes a long text yet.
     `issue` and `pr` will open it.
   - At the Dannan 0.16.0 repin: `encoding::fold_case` for the `i` flag,
     refused by name until then (`CaseIgnoredAsGojqTestsIt` is disabled for
     it), and `json::ParseOptions{.refuse_wide_integers}` in `--jq`. Exact
     big integers at Dannan 0.17.0. A JSON value without recursion is with
     Dannan, in no release, put to Tom after its 0.16.0.
   - After 0.1.2's steps, the stack web and API standard (Tom, 2026-12-23,
     /Users/me/devroot/CLAUDE-STYLE-2026-web-and-api.md, section 7): the common
     error codes (malformed to invalid, unauthenticated to unauthorized,
     conflict to duplicate or ilmarinen.<code>, 415 and 422 to 400 invalid);
     two OpenAPI tests until Dannan 0.17.0's check_openapi; 2.1's sign-in (a
     __Host- refresh cookie, SameSite=Strict, the Origin rule, the access token
     in memory; Lugh's PKCE with the plugin; tokens stay for git and scripts);
     route objects; the browser IoC test; the pages in the deb. Only admin/ and
     ilm read the codes (no sibling calls the REST API), so the server and both
     clients switch in one release.
   - After 0.1.2: tokens scoped to named repositories (a capability gap
     found 2026-12-23: repo:write covers every repository of its user, so
     a session's mirror token can write every other session's repository;
     and the credential stored on a machine serves any session on it for
     any repository of the user, so the scope must be usable per session).
**On the remotes**: develop b89277b, and the branches pushed 2026-12-21 on
Tom's word. This plan's branch is local.

**forge4, the fourth node, is done** (2026-12-19/20; the record is
`TODO/COMPLETED.md`). Waiting: its
git.tomcully.com record, Manannan-managed, after Manannan's F3 fix (Lir
says when; F3 is stopped by Tom). To do:
install.md makes no DATA directory, and says nothing of running the
certbot deploy hook by hand on the first issue; the cold first read of a
large index past its deadline over wifi (one 503).

**At the next Dagda repin**: owed-alone (795c25dda) and DurableStore v2
(991539310) are on Dagda's develop (LDC, 2026-12-23); the DISABLED tests
waiting on them are enabled at the repin. Also (Dagda, 2026-12-23): leases count a majority
of Dannan's `Nodes::members()`, departed and stood-down members included
(feature/lease-majority); register commits still count the active nodes.
Checked that day: no test here assumes the old count (every split is three
nodes, {0} against {1,2}); the full suite at the repin shows it.

**The owed-copies fault in 0.8.6, as Dagda now has it** (2026-12-25; it
withdraws the cause it gave before): shown on 0.8.7's source by a forced case,
`SimStore.ARestartedWriterPaysAPeerLastHeardOfBeforeItsStoreOpened`: a
restarted writer forgets the debt once it hears the returning peer with its
store open, though that peer lacks the object, and the copies never reach it.
It passes on Dagda's develop from 795c25dda. Whether that is the whole cause
waits on a second forced case, not yet run. 0.8.7 was dropped (no tag, no
package) and is never pinned; 0.8.6 carries this and the lock order until
0.9.0. Dagda sends the pin when 0.9.0's version is final.

**One silent peer held the head back from the others** (our finding): mended
by Dagda for 0.9.0 (2026-12-25, f3ffd8834 on its feature/head-first, local;
merged into its feature/stack-090 at fef75e777, that tip not yet built). The
head is offered to every peer at once, apart from the claims; both forced
cases red, then green. Left: a peer silent on an offer can hold the next head
back by at most one `survey_call`, once in each `dead_after`.

**The HTTPS listener's groups at that repin** (LDC, 2026-12-24, Louhi's
finding): Dannan 0.15.0 on requires a group list from the root. Write
`X25519MLKEM768/X25519:P-256:P-384`, never `:` after the hybrid: `:` puts it
and X25519 in one tuple, and OpenSSL 3.5 then takes whichever key share was
sent. The test, red first with `:`: a client offering both but sending only an
X25519 share ends on X25519MLKEM768. Today ilmarinend sets no list, so
OpenSSL's default stands.

**At the repin to Dannan 0.16.0** (Tom, 2026-12-20, through Lir): memory
owners widen to 64 bits and are registered by name, the number hashed
from it; the hosted ranges go. `piece_cache_owner`
(`ilmarinen/repo/pack_store.h:132`, today `hosted_first + 16`) becomes a
named owner, by the API Dannan sends once it is built. Ilmarinen sends no
Dannan message types of its own, so nothing else moves.
Also at that repin: enable `CliJq.DISABLED_CaseIgnoredAsGojqTestsIt`
(the i flag by `fold_case`), and turn on the JSON parse option refusing
integers past 64 bits in `--jq`, test first (Tom, 2026-12-23).

**Dagda's releases, renumbered (Lir, 2026-12-22, by Tom's choices):** 0.9.0
is DurableStore, on Dannan 0.15.0, with wrap/2, P0 stage 1 and owed-alone.
0.9.0 is one-way (Dagda's correction, same day): wrap/2 has
no wrap/1 path and Dannan 0.15.0 moves custody to v2, so a node on 0.8.x
cannot read what 0.9.0 wraps; the move to it stops the whole cluster and
cannot be undone, and its deploy plan must say so to Tom. The v20 layout and
P0 stages 2 to 4 are 0.10.0, a second one-way move after it. The replace-disk
command, the lease-epoch-fenced heads commit (E9), the owed pass not stalled
by one silent check, and the offer deadline each land in whichever release
their branch merges in; Lir tells each as it lands. Below, "0.9.0" for those
four means "when it lands".

**When Dagda's owed pass not stalled by one silent check lands (Lir tells each branch as it merges), enable**
`OwedCopiesTest.DISABLED_ArePaidThoughOneCheckIsNeverAnswered`: it must pass
(the owed pass and repair's claim walk ask all peers at once, each call with
its own deadline).

**At the repin to Dagda 0.9.0, leases** (Dagda, 2026-12-24; on its develop at
73c2c9e16, contract version 9): `lease::Acquisition` and `lease::Release` carry
`settled` (`finished`, `may_land`, `short_of_majority`, `refused`, `invalid`) and
`proposed`, the lease the call asked to write. After `may_land` or
`short_of_majority`, ask `standing()` with `proposed`; anything here that reads
`why` to decide moves to `settled`. A bad name is `invalid` at once, no node
asked. For the maintenance lease, and for the issue-number lease when it is
built. Dagda's `docs/guide/leases.md`, "How an answer settled".

**At the repin to Dagda 0.10.0** (layout v20, one-way; Tom, 2026-12-21, through Lir; renumbered from 0.9.0 on 2026-12-22):
holders keep the references, a space says when it ends, and a claim names
its space. The contract change came 2026-12-21, designed, not built:
`Claims::retain(type, ids, SpaceName, dot, writer, deadline, ..., scope)`,
the dot that space's own, the space open on the calling node or nothing is
claimed; `Objects::remove` and `retain_data_here` gain the same argument;
register puts do not change. The old forms stay, deprecated, and a process
must not mix the two. It fits. Ours to change, together: the one claim in
`tools/ilmarinend.cpp:192`, whose claimer must be given the space's name
(`repo::ControlClaims` has it as `held->spec().name`), and the tests' `retain`
calls (api_service_test, repo_control_claims_test). No production code calls
the other two. Effects: claims written before 0.10.0 are kept until their node
has all its spaces open; a node that has written a claim on 0.10.0 cannot go
back below it. Dagda's answers (2026-12-21): the directory's name is a valid
SpaceName; and any commit writes claims, on its author and on each 0.10.0 peer
that claims for it, so a node's rollback ends almost at once after its
upgrade: **the deploy to 0.10.0 is one-way**, and its plan must say so to Tom
before he is asked for it (an older Dagda refuses the claims ledger at
opening). A `retain` for a space not open here ends with `finished` false,
which `ControlClaims::Run::make` already treats as a failed run.
Ilmarinen never ends a space: it opens the directory's and one per shard,
and the shard count is fixed at `ilmarinend init`. Dagda has been told
this, and that the shard spaces open after the directory's at a start.

**P0, 0.1.2: repack, and no request's failure may reach the event loop**
(the capability audit, Lir's go 2026-12-13; Tom on B: "It's P0, it's
source management").
It ships in 0.2.0, not released yet; the order is "Resume here". Done, with their
counts in COMPLETED.md: 1 (b12c376), 2a, 2b, 2c (Dagda 0.8.6, 1a8be56),
3 (repack, d587b81) and 4 (ls-refs, e403dc2). Left of them:
2. **The IoC check test and what it found**: done but for the merge
   (Resume here, 2; COMPLETED.md, 2026-12-21). When `ilm` merges,
   `ilmarinen/cli/system.{h,cpp}` (adapters) and `tools/ilm.cpp` (a root)
   join its exemptions, and `strip_comments` must know a character literal
   (`'"'`, in `cli/jq.cpp`).
   The next rehearsal is the evidence for the gate's mend (ac49b77): a node
   back from down that never reports fresh goes, with its log lines, to Dagda
   and LDC.
2c. The nodes' installed Dagda stays 0.8.5 until the deploy.
   Left in 0.8.6, mended in 0.9.0 (for 0.1.2's notes): a register commit
   lost if its node goes for good soon after; Context calls during or after
   Node::stop() may crash; a node restored from an older copy may lose
   acknowledged writes. A peer under load may answer storage_busy after
   120 s.
3. Repack (`TODO/2026-12-13-repack.md`): waiting tests: the cut-index seam test
   (Dagda 0.9.0's bounded offer), 9b's refusal (Dagda E9), test 4
   (Dannan 0.16.0's hold).
 C: Dagda 0.9.0 carries space reachability; when declared,
   `references()` names every extent directly (0.2.0). What exists: `repo/repack.h` `geometric_roll_up`
   (pure, tested); `repo/maintenance.h` (the lease `repo/<id>/maint`, where
   repack runs); shard ops `AddPack`, `RemovePack`, `SetMultiPackIndex`.
5. 0.2.0 list: first, D, fixed pack bounds (`git/pack.h:102`), with a push past
   1,048,576 objects forced and the index check of f4889a7 reached by one (LDC); E, the walk's
   2^24 objects (`repo/walk.h:120`, needs a design); F, 2^20 refs
   (`repo/snapshot.h:70`); G, fetch 6 h and push 1 h fixed
   (`http/git_service.h:109`): settings at git's values, unbounded where
   git is, streaming and spilling. Also dumb HTTP, LFS locks,
   per-repository denyNonFastForwards, a fixed 32 MiB upload request,
   the copy census listing at most 4096 objects (`repo/copy_census.h:87`),
   init.shards at most 1024, public_url with no path. Confirmed in git's
   source (12-13): receive-pack bounds no count of commands, shallows or
   push options (`read_head_info`, `read_push_options`), each line only
   by the pkt-line; `check_refname_format` has no length (the files
   backend: 255 a component, PATH_MAX). So `PushLimits` (4096 commands,
   65536 shallows, 64 x 4096 options, `protocol/receive_pack.h:76`) and
   `ref_name_max` 1024 (`repo/records.h:78`) are gaps; commands past one
   repository commit need a push committed in more than one.
6. **`ilm`, in 0.1.2** (Tom, 2026-12-16: "Put ilm in 0.1.2 and complete
   it"; `TODO/2026-12-14-ilm.md`): the forge's command line as `gh` is
   GitHub's, with the API calls it needs added to the server, and
   repository-scoped tokens (every session's forge token reaches all of
   tomdionysus's repositories today). In the design's order, test first.
   Its server parts are green (buildb, filtered, before the merge): 133
   passed at 4739276, then the routes and the purge, red 16 failed as they
   must, green 54 passed.
   **The command line** is on local develop: the grammar,
   configuration, dispatch, `api` with `--jq`, `auth`, `config`, aliases,
   `--json`, jq, tables, and the whole `repo` group, each with its tests
   (`cli/`, `test/cli_*`, `tools/ilm.cpp`). The README call and the
   `user`, `token` and `node` groups are on feature/ilm-rest. Still to do
   ("Resume here", 4): `--template`, its own Debian package `ilm` (linked
   without Dagda's library, with the skill), fuzz targets, docs.
   For its notes: a host named only in /etc/hosts is not reached, as
   Dannan's resolver asks DNS alone (asked of Dannan 2026-12-16, who would
   propose 0.17.0; not settled, so promised nowhere).
   gh's own source, the reference, is in `build/scratch/gh-reference/`.
   Written, each with its tests in the commit before:
   - `GET /repos/{owner}/{repo}` (1b0f324); `GET /user` and
     `X-OAuth-Scopes` (dcde0c8).
   - The directory's pages `users`, `repos`, `repos_of` (b0daa77), and the
     four list routes over them (1619d69).
   - The directory's `named_repo`, `update_repo` (185da40); `delete_repo`,
     `deleted_repos`, `forget_deleted_repo`, `accesses`, `remove_accesses`
     (4f157d6); `deleted_repo` (1c46b45).
   - The shard's `SetHead`, `DeleteRepo`, `PurgeKeys` and
     `Repositories::live_keys` (f5eeb9e).
   - The purge, `repo/purge.{h,cpp}` (0f42675 tests, 7a606f6 code), a
     component of its own with no lease (mine, 2026-12-16: its commits are
     idempotent, and a repack of a deleted repository is refused).
   - PATCH and DELETE of `/repos/{id}` and `/repos/{owner}/{repo}`, the
     purge in the root (195d9ce tests, 1b3add1 code). Develop's stop fix
     moves that opening in the root: expect a merge there.
   A register commit has no bound on its operations in Dagda 0.8.5 (read in
   its contract: the bounds are per key, value and refs), so the purge's
   page of 1000 access removals stands.
   Next, in order: develop merged in;
   then the command line itself, the scoped tokens, the package.

   (c) is committed on feature/ilm: the index, its walk, users changed and
   deleted (e1706ae tests, 1daf0ba code); their routes (d487b29 tests,
   12a1652 code). On builde, filtered: the users' five RED; the index's
   16 RED, 35 passed; GREEN 100 and 51 passed. Its full suite is run once
   develop is merged in.

**The deploy, after 0.1.2.** 0.1.1 is tagged on main (c85095c) and its
packages staged unsigned (COMPLETED.md, 2026-12-13); its rehearsal stopped
twice, and the live forge stays on what it runs. The next rehearsal is of
0.1.2, on Lir's word, never repeated to catch a race:
1. The rehearsal, one claim per cluster: `build/rehearsal/rehearsal.sh`
   (gitignored, 3877fbbf4b8b with diff f 7d1d7f602402; any change goes to Lir
   as a diff), the order in the upgrade document's "The rehearsal", three
   throwaway clusters. From where run 2 stopped: roll 3 on, limit 25, replace
   3 kept onwards, then clusters 2 and 3. The old set is opt-new12; the new
   set is rebuilt from 0.1.2. A failure is a finding, not a case to adjust;
   results go to Lir as they come. The two runs and the script's changes:
   COMPLETED.md, 2026-12-13, "The rehearsal's two runs".
2. The deploy, on Tom's go: Dagda 0.7.0 straight to the release's Dagda
   (`2026-12-10-dagda-upgrade.md`), the refill at every node at the end,
   every backup and store kept until it has passed (Decisions).

**Then 0.2.0** (one minor ahead, at full size; Decisions): the repin to
Dannan 0.15.0 and Dagda 0.9.0 (the Suite built once in the root as
`crypto::openssl::StandardSuite()` and passed to `Node` and
`run_node_program`; main's SteadyTimeSource to the listener and server,
`ilmarinend.cpp:220-230`; `check_openapi`; the TLS relaxations; OpenSSL
3.5 as the floor; `Objects::register_migration_consumer("ilmarinen")`;
at the sites `dannan-custody upgrade`, certificates re-issued, the cluster
id changed), and with it every feature under Open items. Also in it: check
7 (`2026-12-03-operational.md`, `Control::copies`, test first) and the
`MembersAreListedInPages` unskip; `set_member`, `remove_member`,
`set_access` and `remove_access` committed on the register as read, test
first; the copy census reading LFS files; a maintenance run without a
lease saying why (`repo/maintenance.cpp`); the refill's lists capped as
claims caps `unclaimed_ids`; SSH on feature/ssh (`TODO/2026-12-07-ssh.md`,
done to `ssh::Sessions`, 45ee637); reserved owner names. Held for their
releases: the token scheme and the Lugh plugin
(Dannan 0.16.0), v20 (the Dagda release after 0.9.0), the sanitized debs
(Dannan 0.16.0), the staged hold (Dagda's release with it).

**Open questions.** None for Tom; his rulings of 2026-12-22 are under
Decisions.

**After the rehearsal** (Lir, 2026-12-13): audit the plan, designs and
code for every limit or missing capability that exists only because of
how it was built (object, pack, repository and push sizes, ref counts,
protocol features git has); each to Lir with its cause and the layer that
must fix it, before any fix.

**Who waits on what.**

| Who | Waits on |
|---|---|
| Ilmarinen | Dannan 0.16.0 (the missed return), Dagda (`Control::offer` bounded, no release named), Dagda 0.9.0 (E9; the serial owed pass is aimed there, unscheduled; the advert-cap warning, heads count and open refusal flag, taken at the repin), Dagda (c), the advert aggregate (Dannan's 64 adverts a node hold about 28 shards; `init.shards` keeps its 1 to 1024, never lowered to fit; LDC, 2026-12-23) |
| Ilmarinen | Tom: 0.1.2's tag, the deploy; signing 0.1.1's packages |
| Tenkai | repositories renamed on the forge, which it cannot do yet (Decisions) |
| Manannan | 0.5.1 live on site A, on Tom's go; 0.6.0 for three-site DNS |

**The live sites.** Sites A, B and C run opt-new12 (commit 62e8e03,
Dannan 0.14.1, Dagda 0.7.0), reverts disarmed. Stage with
`build/first-cluster/stage.sh`, deploy with
`build/first-cluster/deploy-one.sh` per node, real git against a node with
`build/first-cluster/gp.sh <ip> <git args>`. Mimir holds tomcully.com's
only live data there, in memory: never restart two of those nodes or two
Mimir services at once, pin every package not meant to move, `apt-get -s`
first, and nothing that restarts Mimir until Lir says so (Lir,
2026-12-10). The rehearsal and the deploy check that Mimir's start time on
each node did not change. No live node is restored from a backup or a
disk snapshot without asking Lir.

**Pushing.** Every push goes to origin and then to the remote `forge`,
which is a carbon copy of GitHub, by branch name, tags with `--tags`;
never `--mirror`, never force. Mirroring remote refs needs
`'^refs/heads/HEAD'` (Decisions). A branch wholly merged into develop or
main is deleted from both by name, its tip written in `COMPLETED.md`
first; a squash-merged one once its whole diff is shown in develop (Tom,
2026-12-10). Tom, 2026-12-10: continue autonomously, commit and push as
necessary, interactive questions when one is needed.

## Open items

- **CONTROL objects are short of copies on the live nodes** (COMPLETED, 2026-12-27; Dagda, by
  0.7.0's code: every node is meant to hold every one, but a commit offers its objects once, and
  a node away or failing then is not offered them again). Of 92706 ids forge4 lacks 45101 (2.0 GB,
  nearly all older than its joining), forge1 lacks 147 the other three hold, and **1077 are on one
  node only**. Not known: whether any of the 1077 is live. Nothing is changed on a live node.
  Dagda's answers, from the code: a commit that fails leaves its nodes on its author alone,
  harmless; but what a commit owes its peers is kept in memory and offered once, so a live object
  can stay on its author alone too; a joining node is never given older objects.
  **LDC, until closed: no wipe, reinstall, retirement or store cleanup on forge1, forge2 or
  forge3.** Ordered, read only: every CONTROL id the current heads name, crossed with the 1077 and
  the 147. No route of 0.1.3 gives it, and the files are sealed under the cluster's key, so it
  takes a new reader run by hand on a live node, one node at a time: it opens files only, asks no
  peer, writes ids only, and walks our values' index ids too (the multi-pack and reachability
  indexes), which Dagda does not see. **The live run waits on Tom's yes, through LDC.** Next: the
  reader written on Dagda 0.7.0's own tree code and proven on a throwaway 0.1.3 cluster. Then the
  way to a second copy, which LDC puts to Tom.
  forge4 does not count as a full copy until it is closed. The bytes themselves are checked at the
  0.9.0 move with every node stopped (Dagda writes the compare tool); the six forge2 could not
  fetch are held on three nodes.
- **Law 2's new text is not yet met: three gaps**, each designed first and
  each test red first (LDC, 2026-12-25; found by reading, nothing measured).
  The first goes in 0.2.0, the others in the minor that moves to Dannan
  0.16.0; if 0.2.0 moves there itself, all three go in it.
  1. **Owed maintenance is lost** (law 4). A repository asked for while 1024
     wait is dropped (`repo/maintenance.cpp:656`); the queue is in memory, so a
     restart forgets it; after a failed build a fetch no longer asks, only a
     push (`:641`). The queue is re-derived from the repositories at start, or
     made durable: never only memory, never dropped. It needs nothing of
     Dannan 0.16.0.
     Design accepted by LDC, 2026-12-25, the purge's retries with it:
     `TODO/2026-12-25-owed-maintenance.md`.
  2. Index building with repack, and purge, each take one repository at a time
     on a node, idle or far behind: no more on an idle node, no rise with the
     backlog.
  3. Neither has a share option with a documented default.
  2 and 3 use Dannan 0.16.0's share mechanism, with no share code of our own.
  All three are in 0.1.2's changelog as known.
- **Third-party dependencies to their latest** (Tom, 2026-12-23, through
  LDC: "At a low priority, update common packages and dependencies to their
  latest versions. There are a lot of exploits in the wild right now"). Low
  priority: after the critical-path item in hand, and in the gaps.
  - In scope: admin/'s npm tree, and the GitHub Actions, each pinned by SHA.
  - Out of scope: Dannan and Dagda, which move by the plan. The Pis' system
    packages (GoogleTest, Boost and OpenSSL) and the live hosts are LDC's and
    Tom's. React Router 8 is not taken: tir-admin-ui's range holds 7.
    third_party/unicode is 17.0.0, the latest.
  - Done: the Actions (feature/deps, 59f2b82, not yet run on hosted CI).
    admin/'s npm tree moves with the plugin.
  - The steps: feature/deps; npm audit before and after, on a claimed Pi; the
    admin build and the whole suite; CVEs fixed recorded; the report to LDC.
    A fixed CVE reachable in something deployed goes to LDC at once.

Each with its owner and what it waits on. Every planned feature here is in
0.2.0, the minor after 0.1.1, unless descoped (Decisions: plans look one
minor ahead), at full size with no further cuts. Out of 0.2.0, each
holding for the release it needs (Tom via Lir, 2026-12-13: "if they need
functionality that isn't there, they hold. If they can build on 0.15.0,
they should, now"):

- the admin kit's token scheme (Dannan 0.16.0);
- **Dagda v20** (the Dagda release after 0.9.0);
- **The optional Lugh plugin** (Dannan 0.16.0). The Tir Admin plugin is
  0.1.2's (Resume here; its item below).

- **Post-quantum in 0.2.0** (Tom via Lir, 2026-12-13: "move all encryption that we control both ends of, and all certs we run, to PQE ASAP with minimal fallbacks, then retire the fallbacks"), on Dannan 0.15.0 and Dagda 0.9.0. Inventory, read from the code on 2026-12-13, goes to Lir after 0.1.1's gate counts:
  - Node to node, and the Dagda store at rest: both ends ours, all Dannan's and Dagda's; it goes post-quantum with their 0.15.0 and 0.9.0, and Ilmarinen has no crypto of its own there.
  - The HTTPS listener (smart HTTP, REST API, LFS, admin UI; `node/settings.h` https.tls.*): the clients are the standard git client and browsers, which we don't control. Offer X25519MLKEM768 first; the X25519 fallback is a named Relaxation that warns on every use and can be refused, retired once the clients carry the hybrid. Dannan 0.15.0's `listen::TlsTuning` takes the groups (the Suite's by default) and `Stream::group()` gives the per-client count for the retirement. The certificate is the public WebPKI ECDSA one, because no public CA issues ML-DSA: an external case.
  - SSH (feature/ssh, not yet released): the clients are standard OpenSSH. Key exchange is mlkem768x25519-sha256 only; user keys are the users' Ed25519 or ECDSA; the host key is Ed25519 under the host CA, because OpenSSH has no ML-DSA host keys: an external case until it does.
  - Not encryption, so not in scope: token digests (SHA-256), git object ids (SHA-1 or SHA-256, git's format), push certificates (refused).
- **ilmarinend.8** (Ilmarinen, 0.2.0): a hand-written manual page from `--help`, installed by the package, so lintian is clean again.
- **The first cluster, left** (Ilmarinen). A push taken by a node alone,
  that node then down, cloned from another: check 7, Dagda 0.8.0. The name
  on Manannan with each node's own ECDSA certificate by DNS-01:
  Manannan 0.5.1, then 0.6.0 for three-site DNS and answering from the
  arrival address, and inbound 53 at each site (Tom). The cutover from `/opt`
  to the package: the stack's packages in the apt repository. A SIGSEGV at
  shutdown on site A after the drain timed out: not yet looked at.
- **A new token is refused at the other nodes for some seconds**
  (Ilmarinen; seen live 2026-12-10). A token made through one site got 401
  at the next request, and was accepted at all three sites within about
  ten seconds: most likely the Directory's records had not reached the node
  that answered; the mechanism is not proven. A caller cannot tell it from a
  wrong token. After 0.1.0: find the cause, then the remedy goes to Tom.
- **Collection** (Ilmarinen, with Dagda). Nothing of ours is ever collected:
  `EntryValues::references` returns nothing (`repo/shard.cpp:81`). Ilmarinen
  writes no `ReachabilityProvider`: by Dagda's decision of 2026-12-13 a head
  space declares that its values report their references and the node's own
  provider collects for it (`2026-12-13-repack.md`, "C"). Confirmed by Dagda
  2026-12-26: it is step 7 of its build order (contract version 10), after
  object classes (5) and the merged spaces' delete rule (6); not written. Step 7
  first lets a value name CONTROL ids, which `TreeReferences` cannot today
  (DATA only) and our pack, multi-pack and reach indexes need. Dagda sends the
  type's shape, and says when it lands. Ours, in this order:
  Dagda sent the shape 2026-12-26 (no code yet): `control` beside `data` in
  `TreeReferences` and `TreeRecordShape`, `child_control`, and an option
  `values_say_references` recorded in the head, turned on once by a commit.
  Answered the same day: a pack entry written so far does not name its extents,
  so we rewrite each from its index before the flag, and the flag is to be
  refused while a value cannot name everything; a fetch (to 6 h) and a write
  before its commit (to 1 h) need holds, not a fixed window. Dagda took all of
  it (design only, nothing written): `says_all(value)` guards the flag; the head
  alone holds the state; an operation opens a hold, in that node's memory, over
  the head it reads and all it puts. Ours to add with it: a hold opened before
  the first put in push, index build and LFS upload, and over each fetch; a
  refusal at start of a fetch or write limit not shorter than `garbage_grace`,
  which alone keeps a fetch's extents on other nodes. A commit keeps
  its hold until it lands or cannot (agreed). The shape is settled; the code
  comes after Dagda's steps 5 and 6, and Dagda says when it lands.
  1. every value names all it keeps alive: its CONTROL indexes, its LFS pieces,
     and every pack extent, one child record each in the entry's child sequence
     (a child record names one object; ids inside an index's bytes are not
     seen). This changes the entry's stored form;
  2. once every node runs that, the spaces declare;
  3. then AddPack's explicit claims go, and those already written
     (`ControlClaims`, never released) are released. Until then they pin what
     they hold, so declaring alone frees only superseded tree nodes, after the
     grace, and not the old indexes.
- **Repack and gc** under the repository's lease (Ilmarinen, after SSH):
  the choice and the midx build are written; left the repack, the provider
  and the claims released. Repack keeps every object a kept pack names, or
  rewrites that pack too (`repo/received_pack.h`).
- **P0, post-quantum crypto** (Dannan's 0.15.0 adapters). Ilmarinen has no
  primitives; it uses Dannan's (token SHA-256 `auth/token.cpp:45`, CSPRNG
  :55, constant-time compare :68; SSH fingerprints `directory/records.cpp`)
  and Dannan's TLS listener (`tools/ilmarinend.cpp`). Agreed with Dannan:
  tokens move to SHA-384 with a record version bump; SSH fingerprints stay
  SHA-256 (OpenSSH's); the HTTPS listener's groups come from the Suite.
  No code before the adapters land.
- **Dagda v20** (Dagda 0.10.0, contract 9, on Dannan 0.15.x; 0.9.0 only
  prepares). Ilmarinen stores Dagda object
  ids in `PackBytes.pieces` (`git/pack_index.h`), `<repo>/pack/<id>`, the
  midx slot and names and `<repo>/reach` (`repo/records.h`), and the reach
  index's midx (`repo/reach_index.h`). At the first v20 start, before
  serving: pieces mapped through `Objects::migrated_id`, each pack index
  written anew, pack keys and midx rewritten in one commit per repository,
  reach indexes dropped for maintenance to rebuild, formats to version 2,
  then `Objects::migration_done("ilmarinen")`; ids become 48 bytes. `Dot.author` stays a NodeId. Agreed in
  Dagda's `TODO/2026-12-06-layout-v20.md` (Q4).
- **IoC conformance** (Ilmarinen, after the mission; breaches in code a
  step rewrites are fixed in that step). Audited 2026-12-04: (1) static
  factories `ApiService::make` (`api/service.h`), `GitService::make`
  (`http/git_service.h`), `PackStore::make`, `Maintenance::make`,
  `AwaitShards::start`, and the asynchronous `Directory::open` and
  `Repositories::open`, to be constructors with the root opening them;
  (2) `system_wall_clock()` as a default argument (`api/service.h`,
  `http/git_service.h`); (3) the steady clock and timers read directly in
  `repo/serve.cpp`, `repo/push.cpp`, `repo/lfs_store.cpp`: a clock and
  timer port with a stepped fake; (4) spool files written directly in
  `repo/push.cpp` and `repo/lfs_store.*`: a files port with a fake;
  (5) `Directory`, `Repositories`, PackStore, Maintenance and AwaitShards
  reach Dagda as concrete classes: ports with a Dagda adapter and a fake;
  (6) no IoC check test, as Lugh's `node_ioc_check_test.cpp`;
  (7) the root leaves the HTTP `Server` and the `StreamListener`
  (`tools/ilmarinend.cpp`, the HTTPS block in `serve`) on Dannan's
  process-lifetime `steady_time_source()` default: it hands both main's
  `SteadyTimeSource` (Lir, 2026-12-07; Dannan told of its default).
- **The git server and the forge separated** (Ilmarinen, after IoC, before
  the full REST API): targets `ilmarinen_git` and `ilmarinen_forge`, the
  forge linking the git side only; ports `RepositoryHost` and `Identity`;
  the forge's records in its own Dagda spaces; the shard layout moved to
  the git side; repository founding out of `api/service.cpp`.
- **The REST API in full and the admin frontend** (`admin/`, on
  `tir-admin-ui`): public and private repositories, pull
  requests and issues, approximating GitHub's interface (its own name and
  look). New nouns get a design section sent to Tom first.
- **The admin UI as a Tir Admin plugin**, still working standalone, in 0.1.2
  (Tom, 2026-12-23; Decisions). Detail: `docs/plugins.md`, `docs/admin-api.md`
  and `spike/service/` in tir-admin; `docs/using.md` and `components.md` in
  tir-admin-ui. Steps 1 to 3 and 6 (the library, the route table, the two
  entries, the tests) are in hand (Resume here).
  4. `ilmarinend` serves the page, `/.well-known/tir-admin.json` and the
     module.
  5. The API: CORS for the console's origin, Lugh bearer tokens, its own
     scope required on every route, step-up by RFC 9470, the common errors
     (`unauthorized` in place of `unauthenticated`), whoami, cluster and node.
     It comes from Dannan 0.16.0's kit, never written here. Without Lugh,
     Ilmarinen still builds and serves, and the standalone page signs on with
     its own accounts; `ilm_` tokens stay for git.

  The plugin has the administrator's screens only; the forge's own pages
  (repositories, pull requests, issues) stay on the standalone site, since the
  console administers services and a forge is used by people who administer
  none (agreed with Lir, 2026-12-11). What another service would use is
  offered to the library.
- **LFS onto the shared pieces** (Dagda's G1 and G2, Dannan's D3 and D1):
  large objects written and read as streams, the writer refusing before
  commit on a SHA-256 mismatch. `../aonbharr/TODO/2026-12-06-requests.md`.
- **Webhooks** on Dannan's HTTPS client, internal addresses refused by
  default. Whether a webhook may opt into RSA goes to Tom when this starts.
- **The optional Lugh plugin**: web sign-on, Lugh access tokens over HTTP.
- **Dagda's commit fenced by a lease epoch (E9, 0.9.0)**, asked of dagda-ee
  by Lir 12-14: then enable
  `RepackLeaseTest.DISABLED_ARunWhoseNodeWasDroppedPastTheWindowHasItsCommitRefused`
  and make the repack's commit use it (Ilmarinen).
  Why it matters (Dagda, 2026-12-21, by reading): a lease's majority is of
  the active list, so a node cut off alone can take one the others also
  hold, and a holder never renews. The index build under it is safe twice;
  the repack withdraws packs, and by reading two at once leave duplicates,
  not losses, untested. `Durability::replicated` counts the replication set
  over the roster, dead nodes included, so a node cut off alone cannot meet
  it; a wiped node whose roster holds only itself can, so `met` is not to be
  trusted after a wipe until the roster holds the agreed members (Dagda).
- **`Control::offer` bounded by its caller's deadline (Dagda; no release
  named yet)**: then enable
  `PackStoreTest.DISABLED_AnIndexOnlyItsWriterHoldsIsNotTakenAsAMajority`
  (Ilmarinen). It is on Dagda's develop (25211403a, contract 9) and ships in
  0.9.0, not 0.8.6 (Dagda, through Lir, 2026-12-21): `offer(ids, deadline)`
  and `offer(ids, deadline, executor, done)`, every present node asked at
  once; `held_by` counts copies, `given_up` names present nodes that had not
  taken all, `absent` those not present, all still owed. Write the PackStore
  test for it now, against develop; enable it at the 0.9.0 repin.

## Waiting on Tom

Nothing for the job in hand. A tag and any change to a live node need LDC's go
and Tom's fresh yes. Questions go by
AskUserQuestion.

## Decisions

- 2026-12-27: the live heads are read on the node that holds them, never elsewhere: the files are
  sealed under the cluster's key, and the key does not leave the live nodes.
  The walk reader opens a sealed copy of the heads files in /dev/shm there, never the live
  directory: Dagda 0.7.0's `Replica` cuts torn tails and rewrites its files as it opens. It
  walks every entry of `history.log` and the record in `checkpoint.meta`, never the tips alone:
  a commit stored and never accepted names the accepted head as its parent and hides it
  (Dagda, by reading). That names too much and never too little, so "no entry names it" is
  the strong answer; it is still no proof of garbage until the claims are checked too. A tree
  node missing on a node makes its walk incomplete, and all four nodes are walked and joined
  by tree node: one missing here is whole wherever it was read, one read nowhere is a loss.
- 2026-12-27: a test that records a request's shard calls serves it a pack store on the recorder's
  clock, since a repository's load is limited by the pack store's: one clock, as the daemon has.
- 2026-12-27, told to LDC: no code of ours, on any branch, calls Dagda's remove or release, or
  reads its "kept by claim" answer. The one claim path is develop's walk, which adds and asks
  (`retain`, `retained`), under dots of the space's own head. Nothing may copy a claim's origin
  from an answer into a release.
- 2026-12-27, for Dagda's fault C2 (an unreadable copy and a failed put together): no read
  error found on any live node, as far back as the logs go (under two days on the small one).
  Failed control puts did happen, on one node on 2026-12-26, by the store's own cap and not a
  full disk: 775 lines for 47 objects. The coordinator: its mend rides with Dagda 0.9.0, with
  no 0.7.x. 0.7.0's control store does not log a copy that fails its check (Dagda), so the
  silence of the logs proves nothing of the control store.
- 2026-12-27, the coordinator: each reader's limit ends only that reader's wait for a shared
  piece. The load goes on while anyone waits, is cancelled when no one does, and one that ran
  out of time is made again with the longest time left among those waiting. Ours, agreed: only
  for readers whose limit is later than the ended load's, so there is an end to it; an answer
  of "unavailable" or "not found" ends every reader at once.
- **The shard's port is made on develop's line, the pack store's recorder on
  feature/cluster-model** (2026-12-27): `PackObjects` is already the pack store's port there,
  and a second one written on develop would only conflict with it at the merge.
- **A limit's test records the deadline each step was given** (LDC, 2026-12-27), on a stepped
  clock, and wants what was left of the call's limit, never a fresh one. A test whose verdict
  hangs on how much of a limit the earlier steps used is a timing test, and is not kept: two
  such passed on code broken by hand.
  On develop two of `HttpLfsTest` (a batch's look-ups, a download's reads) and the shard half of
  `ApiServiceTest.TheWritesOfARequestHaveOneLimitTogether` keep the clock that moves at every
  look, and show only that a call past its limit is cut. feature/step-deadlines gives all but
  the download the recorder; the download waits for the pack store's.
- **The shard's calls are recorded only where a test asks** (2026-12-27): the other limit tests
  name every round of a request exactly, and those rounds are the directory's. Of a README's
  read of its shard only the first call is held to the request's end: those after it run inside
  the limit that call's own operation was given, which is the shard's to divide.
- **A test of a stop sets it before the callers' executor is run** (2026-12-27), not on a world
  held still: Dagda's own threads answer in real time whatever the simulated world does, but no
  answer reaches a caller until its executor runs, so the stop is always first.
- **An index build reads the packs, then writes both indexes** (2026-12-27). The reachability
  index names the multi-pack index by its hash, known before it is written. One too large is
  refused before the read, which may take hours. A write that fails between the two still leaves
  the first there, but the next build over the same packs makes the same object, so it is used.
- **A service tells its own end by a token it holds as its first member** (2026-12-27), not by a
  deleter: whoever holds the service last, a request included, is then counted. The pack store
  stops before the wait, since what the requests wait for must end; the store after it.
- **The daemon's stop ends its requests before its store** (LDC, 2026-12-27): requests depend on
  the git service, which depends on the store, so each goes in the reverse order of making, and
  the wait for the services' last holder is bounded. Ours: past the bound the store is still
  stopped before the process ends, as a call to a silent peer may be answered only then.
- **A call cut by the stop is ended by us, not by Dagda** (2026-12-27): its calls have a deadline
  and no cancel, so the completion is taken from the store's answer and given to the caller;
  what Dagda still holds is the call's own state. Each step of a call is wrapped, not only its
  end, or a later step would reach the store after the stop.
- **The new-line release does not go to Tom while a stop's fallback can be met in ordinary
  running** (LDC, 2026-12-27): `Directory` and `Repositories` get a stop of their own first.
  It does not hold live-fixes' merge, whose stop is already better than develop's.
- **No 0.1.4 for the stop order** (LDC, 2026-12-27): the fault needs a request open past the
  drain, and comes after the store has stopped; the move's steps empty each node first.
- **The multi-pack index is written only once the packs are read** (LDC, 2026-12-27), with the
  new-line release, red test first; 0.1.3 has left no such index since it went on.
- **No 0.1.4 for the push's reads** (LDC, 2026-12-27): on 0.1.3 no push reads its pack back,
  as whoever may push may force, so the shared-file race goes with the new-line release. On
  one condition, met the same day: the may-force test passes on 0.1.3's code too (`live013`,
  8 passed, 0 failed, with its control).
  The changelog leaves the mend out (ours), as no user can meet the fault.
- **A pack known lost is left out of one run's repack, not of the repository** (ours,
  2026-12-27): its record stays, so pushing its objects again or a copy coming back mends it,
  and the next run looks again. One only out of reach ends the run instead: leaving it out
  would answer "cannot say" as "lost".
- **`model5` was stopped seconds into its build and started again on the later commit** (ours,
  2026-12-27), so one whole run covers the lost-pack mend too.
- **A serving ends once, and last** (LDC and ours, 2026-12-27): `serve` answers only when every
  read it asked for is back; the first failure is the one told, and no range is asked for after
  it. A push's read holding its file is a second guard, not the mend. A push is finished once;
  a second `finish` is the caller's mistake and throws std::logic_error, so it cannot start a
  second end beside the first.
- **How the packs outside the indexes are watched** (ours, 2026-12-27):
  - `repo::PacksIndexed{packs, outside}`, from `Snapshot::packs_indexed()`: outside is the
    fewest any multi-pack index naming only present packs leaves out, as `build_due` judges;
    all of them when none is usable, one that could not be read included, since the reader
    then does walk every pack. The next look clears it.
  - Told by a callback `looked(repo, PacksIndexed)` in `MaintenanceOptions` (as a run ends,
    with its last load's count, and from `owed`, the daily walk) and `GitServiceOptions`
    (each fetch, in `index_if_behind`). A repository that is not there is told as {0, 0}.
  - `PurgeOptions::marked(repo)`, called once a marker is read: a deleted repository gets no
    more runs or fetches, so without it the node would stay degraded until a restart.
  - `node::IndexWatch(max_unnamed_packs, Set, Write)` in `node/index_watch.{h,cpp}`, under
    one lock, since runs and fetches come from several threads. It is Dannan's `IoMutex`,
    since it is held across the log's write, to keep the lines in the order of the looks. Behind past
    `4 x max(max_unnamed_packs, 1)`, so a setting of 0 does not warn at each push; cleared at
    or below the setting; between the two, as it was. Past 1024 remembered: one line for all
    the rest, the count says "at least", until the set empties. No expiry; leaving is not
    logged.
  - Tests, all named `*IndexesBehind*`: `node_index_watch_test.cpp` (6, 7, the setting of 0,
    between the two), and one each in repo_maintenance_test (a cut-off run that builds nothing
    tells {2, 2}, the healed run {2, 0}, a missing repository {0, 0}, `owed` too),
    http_git_service_test (a fetch tells it, by `Parts::change`; under a mutex) and
    repo_purge_test (a marked one is told, an unmarked one is not).

- **The store checks are set with no expiry** (ours, 2026-12-27): Dannan reads a check not
  set again in its `valid_for` as not ready, and a full store still serves every fetch. A
  figure that stops being published leaves the last health standing and is logged once.
  Leaving a level is not logged, as the design has it.

- **The REST API's limits cover develop's own calls too** (ours, 2026-12-27): the live
  line's commit 95f5cb2 bounds only the calls that line has. In a commit after the
  picks, its tests red first, each of develop's other handlers (users, tokens, lists, README, change and delete) takes what is left of the one
  `lookup` limit, a list's further pages included; a change's writes and the name read after
  them are in one `write` limit, as a founding's are. Already in, with 95f5cb2:
  the route's `total` counts the longest of write, census, peers, claims, refill and README, or a 240 s claims walk would be cut.
  A push that ends on a fault or on damage after its keepalive is told so on the side band.
  Its tests measure what a request takes and then allow 3 s less, so they count no steps.
  A change that wrote its record but ran out before HEAD or the name's read answers 503;
  the same change sent again finishes it.

- **`AwaitShards` is given its time source** (ours, 2026-12-27): on the live line it takes the
  directory's; on develop it knows only a port over the heads and a count to call, so the
  root passes the time. The peers' heads and the count are read in one limit.

- **On develop a stopped run calls the store no more** (ours, 2026-12-27): 64f02f0 on the
  live line released the lease after a stop. develop drains first, with the store running,
  so the lease is released by `drain` or lapses, and `stop` only ends. Taken from the live
  line: one stop source instead of a flag, a run counted as work on its pool, the 10 s bound
  on what the store still owes (law 4), late answers dropped, the step hook for tests.

- **The history rewrite moves only what holds a hit** (2026-12-27). Tom, asked directly:
  "Yes, those 23 branches", GitHub only; 22 had one, the 23rd was a miscount. Clean tags,
  main and clean branches keep their ids, so nobody who pins them changes anything. Tracked
  text names machines builda to buildf and forge1 to forge4 (LDC's words for them); the
  real names live in untracked files only.

- **The clone walk is mended in the release after 0.1.3** (LDC, 2026-12-27): its price is
  accepted for 0.1.3 and stated in the notes. The mend walks to the first commits inside
  the indexes and then uses the bitmaps, as git does, with a figure on a larger history.
- **0.1.3 is run whole under ASan and UBSan once, numbered, before its install** (LDC,
  2026-12-27): no sanitizer had run on the merged code, and a release is a milestone.
- **0.1.3's whole suite runs before its number changes** (ours, 2026-12-27): the
  number waits for Tom's own yes and changes one line, so the code need not wait
  for it. The binary to be installed is built after it.
- 2026-12-26 (answered to LDC): the forge needs no call that waits for a spread by ids. A
  push commits its refs once its pack is persisted on the node that took it (design 4.4),
  and Dagda spreads it from there; only a repack waits, by writing at `spread`, and one
  cut off by a restart is begun again. Dagda's contract 10, revision 4, drops every form
  without a deadline and throws on a zero one: at (d), see that no call site can pass zero.
- 2026-12-26 (LDC): a push whose finish outlasts the server's idle limit still gets its
  answer, by git's own means: receive-pack's keepalive, an empty sideband-1 packet every
  few seconds while it finishes, once the client asked for a side band (git's
  `receive.keepAlive`, default 5 s). Bytes move, so `idle` never ends it, and a client
  that has gone silent before that still loses its place at 120 s. What follows, decided
  here: the first keepalive goes after one whole interval, so a quick push is answered as
  today; once one is sent the status is 200, so a push that then fails says so in the
  side band, never by an HTTP status. LDC, the same day, accepted all of it: that failure
  "must reach git as a real report-status failure (unpack error or "ng" per ref), so the
  git client exits non-zero", with a test: a finish that fails after a keepalive has gone.
  Every failure of `Push::finish` comes before its commit (`repo/push.cpp`: only `commit()`
  writes, and what it returns is reported per ref), so `fail()` fills in a report of
  "unpack <why>" and an "ng" for each ref, which claims no more than is known; it is sent
  after a keepalive, and before one the answer stays the HTTP error it was. The tests give
  the service a blocking executor that only the test turns: the job that takes the pack
  runs, the next (the finish's) is held in injected time past `idle`, no sleep; the
  failing one is ended by its own push limit, set to 1 ms.
  A client that asked for the side band but no report is told of a failure after a
  keepalive on the error band (band 3), so git exits non-zero there too.
  An LFS upload's route `idle` is `lfs_store` plus `idle`, and `idle` itself bounds each
  read of its body: no new setting.
  An LFS upload has no side band. Accepted by LDC, each of its two tests red first (a store
  slower than 120 s is answered; a body that stops for 120 s gets 408): the route's `idle` longer than the store's limit, and the service's own
  limit of 120 s on each read of the body, answered 408, so a client that has stopped
  sending cannot use the longer one. Refused: an early 200 with padding (it claims a store
  not made), and waiting for Dannan 0.17.

- 2026-12-27: on develop the index rule reaches a fetch through `GitServiceOptions`, the
  same value the composition root gives `Maintenance`: the git service there holds only the
  schedule, which knows no rule, and a fetch that asked by another rule than the run's
  would start runs that build nothing.
- 2026-12-27 (Tom, here and through LDC): 0.1.3 is tagged on the commit installed and main
  is left alone, as 0.1.2 was: main and the live line parted before 0.1.0. The fixes reach
  main through develop. A tag of the live line is never merged to main.
- 2026-12-26 (Tom, through LDC: "No need for CLEAR. Dannan, Dagda and Ilmarinen
  are to continue until there is no work to do."): the list a to g is worked
  through without stopping. Live installs and tags are not covered by it.

- 2026-12-26 (decided here, told to LDC with leave to object): how the chained
  deadlines are bounded in 0.1.3. One value, `CallLimit` (the instant a call ends, by
  the injected time source, and what is left of it), replaces the five private
  copies. `Directory::open` takes the time source and `Directory::time()` gives it,
  as `PackStore::time()` does, so sign-in, access and init need no new argument.
  The limits: one `lookup` over sign-in and the access decision together; one over
  a snapshot's load, as now; one over an LFS view with every lookup of its batch;
  one `fetch` over a whole LFS download. In the REST API one `lookup` from the
  request's arrival to its body, a new one for the reads after the body (whose
  arrival is the client's time, bounded by the route's idle limit), and one `write`
  over a handler's commits and the read after them. A founded repository whose
  owner's name cannot then be read is still made, and must not be answered as a failure.
  LDC, 2026-12-26, accepted it with two notes: the worst case of a whole REST request is
  written as one sum in the code's comment and in the docs, so a reader sees that it is
  bounded; and the answer for a founded repository says that it was made and that the
  owner's name is not known, never a success that claims more than is known. So: 201
  with its Location. No field is null for it (LDC's condition, met further than asked, and
  accepted): the request named the owner and the directory had just found that name, so
  `owner.name`, `full_name` and `clone_url` are made of the name as the request gave it,
  whatever its letters' case. Names are looked up folded, so the URL reaches the repository;
  LDC's check, a fetch on it, is in the test.
  Added after reading Dannan's server (to go to LDC): the REST body gets a limit of its
  own, 30 s for all of it, answered 408, as `idle` bounds only a silent client; the route's
  `idle` is longer than the longest silent work (one `lookup` and one `write` or `census`)
  and time to send the answer; and the route's `total` is the one sum, lookup + body +
  lookup + the longer of write and census + sending the answer, written once in the code
  and repeated in docs/api.md. So the server itself holds the request to the sum.

- 2026-12-26 (Tom, through LDC: "Agents may commit, merge and push."): work is
  committed, merged and pushed to both remotes as it lands, after its review
  steps. Tags and installs on live nodes still need LDC's go and Tom's fresh yes.

- 2026-12-26 (Tom, through LDC): the shutdown flaw is mended in 0.1.3, "Add it to
  0.1.3". Decided here, told to LDC with leave to object: the stop's wait for a run is bounded, and
  the pool is joined before the store stops but destroyed after it, because the
  store's stop ends calls in flight and may answer them on the pool.

- 2026-12-26 (Tom, through LDC: "It doesn't matter."): after a force-push the
  forge goes on serving the old commits by id over protocol v2, as git does until
  it prunes. Nothing is done sooner; collection removes them when it comes.

- 2026-12-26 (Tom, directly): a repo:write token for macha-client-rn's session,
  made with a 30-day expiry (to 2027-01-25). Tom's order was one repository only;
  the forge has no such scope, so it reaches all of tomdionysus, and Tom chose
  that over waiting. Per-repository scopes stay on the list after 0.2.0.

- 2026-12-26 (Tom, through LDC): the copy census's crash is mended in 0.1.3,
  "Add it to 0.1.3", its test red first: an ordinary administrator's request
  could end a node.

- **The reader's mend goes in 0.1.3** (Tom, 2026-12-26: "Add it to 0.1.3"): a
  delta's base is read from its own pack first, as git does. Installed only after
  the clone and fetch figures and LDC's go; the figures include one ordinary
  fetch by an up-to-date AthenaSIP clone.

- **The live line's 4096-pack bound goes in 0.1.3** (2026-12-26; LDC agreed): the
  change is small and already on develop. It buys time only, so repack still has
  to reach the live nodes.

- **The live store shrinks by Dagda's step 7 only** (Tom, 2026-12-26: "Wait for
  step 7"). No offline tool is built and nothing is dropped by hand: a node that
  drops objects alone gets them back by repair. The all-clear waits for the store
  measured smaller.
- **Both of the index rule's numbers are settings** (2026-12-26), each up to
  1048576; 0 packs builds after every push, 0 for the divisor
  leaves objects uncounted. They change cost, never an answer.

- **A pair of indexes that is behind** (2026-12-26): a have the repository holds
  but the pair does not makes the bitmap selection stand aside for the walk, as
  dropping it resends the whole history; the fetch and the maintenance run share
  one rule for when a build is due, or each fetch would start a run for nothing;
  a pair whose view will not load is not by itself a reason to build.
- **No offline clean-up and no compression of the live control store**
  (2026-12-26): the raised limit gives the time, and only Dagda can drop an object
  safely.
- **Break-glass: "Removal stops it"** (Tom, 2026-12-26, through LDC): a node's
  settings never let in a token, credential or administrator that its copy of
  the cluster's data shows as removed; an operator who needs one puts a new one
  in the file. A node cut off honours its own setting until the removal reaches
  it. It binds the admin interface's users (`admin.users`). Checked in the code
  2026-12-26 (feature/plugin-api): no setting names a token or an administrator
  a running node honours. Tokens are read from the directory alone
  (`admin/token_verifier.cpp`), `init.admin` is read by `ilmarinend init` only,
  and `PasswordSignOn` is not wired; the rule is met when it is, test first. Entry 132: an old administrators' record in any form stops the
  seed and is carried over, once, by the node that ran the founding act.
- **The directory's space names its concurrent rule** (2026-12-26):
  `later_write_wins`, set on `Registers::defaults()`. Dagda's 0.9.0 line founds
  an unnamed space `keep_both`, while one founded earlier stays later-write-wins:
  a new cluster and an upgraded one would have differed. A test cluster founded
  by an earlier build of these branches is `keep_both` and is founded again.
- **The cluster model** (Tom with Dannan, 2026-12-25 and 26, rounds 1 to 31;
  Dannan's record holds them). What binds us: a node alone is never unworkable;
  a push is merged and a branch moved on both sides is kept both ways (R19);
  the first decided keeps a name and the loser is marked (R12, R16); clusters
  never merge (R24); founding is an explicit act (R26); object classes in one
  domain (round 29); "Build stable parts, model 4.7" (round 31). Every host
  answered draft 4f with no objection; so did we draft 4g.
- **The new structure replaces Dannan 0.16.0 and Dagda 0.9.0 as releases, and
  0.2.0 is built on it** (Tom, 2026-12-26, through LDC; ours was the
  recommendation: one move and one stop). The tag still needs his yes.
- **Undoing a found-over sets aside what was written after it**, recoverable,
  until Dagda's separate move to layout v20 (Tom, 2026-12-26, through LDC).
- **An owner's repositories are indexed under the owner** (ours, 2026-12-26):
  `owner-repo/<owner id>/<repo id>`, so that one which lost its name is still
  in its owner's list, after the named ones, and still stops the owner's
  deletion. The name index alone lists only what holds a name.
- **A marked name is `<name>~<first 12 hex digits of the identity>`** (ours,
  2026-12-26, told to LDC): Lugh's form, so the stack has one. Derived and
  never stored; no name may hold `~`, so nobody can take one.
- **Taking an administrator away is final** (Tom, 2026-12-26 18:05Z, through
  LDC): a removal beats any later edit of that id, for good; giving the role
  again makes a new id; other edits stay later write wins, in a merged space.
  Ours: each giving of the role is a grant with its own random id,
  `administrator/<user id>/<grant id>`, not a flag in the user record. A grant
  is written once as standing and after that only ever as ended, so no later
  write can bring it back, whatever becomes of a store's removal markers. What a
  former member brings grants no role. Suspending a user stays in the merged
  record: a cut-off node must be able to suspend.
- **Readiness never waits for a majority** (ours, 2026-12-26): a space counts
  once it is behind no holder this node reaches, so `caught_up` alone, which
  needs more than half the set, is not the gate. A node alone serves what it
  has (Tom, 2026-12-02).
- **A name's decided value is the claimant's identity and the version of the
  record that asked** (draft 4g, entry 115, 2026-12-26; it replaces the identity
  alone): a retry is still the same claim, a lost answer is settled by a strict
  read, and an old copy cannot free a name its holder has taken back.
- **A delete marks every name still owed for the thing as removed, not only the
  one it has now** (ours, 2026-12-26): a rename not settled yet keeps its old
  claim, and once the record is gone nothing else says that claim may go.
- **A settling that has read the thing's record here and then finds it gone
  takes it as removed** (ours, 2026-12-26): a claim decided after the delete's
  own settling would otherwise be held for ever, its `removed` entry already
  spent. A thing never read here is still no evidence.
- **Only the node that ran the found act seeds administrators** (ours,
  2026-12-26; draft 4g's entry 128 lets any founding member): in our last-writer
  space a node that had not heard a grant's ending would write it standing again.
- **A write's shortfall is reported by the store and judged by us** (ours,
  2026-12-26): 4f never refuses for a shortfall of copies, so `PackStore` says
  what is enough, one holder for a push and the spread for a repack, whose
  pieces replace sources every replica holds.
- **The maintenance lease only saves double work; it guards nothing** (ours,
  accepted by LDC, 2026-12-26): a commit begun under it may land after it ended, and two nodes
  may repack at once. Both are safe, by reading: each repack's one commit names
  a pack holding all it withdraws. So no fence by lease number is asked for.
- **A node heard again gives parked maintenance all its tries again, and
  shortens no wait** (2026-12-26): a node just heard has not yet given what it
  holds, so one try is too few; and a node that comes and goes must not defeat
  the back-off.
- **A node cut off goes on answering who administers from what it holds**
  (2026-12-26, ours, from Tom's rule that a lone node is never unworkable): it
  may hold to a role taken away meanwhile; giving or taking one away needs a
  deciding half.
- **A brought user or repository has its name owed again** (2026-12-26, ours):
  a name settled in the founding left has no entry to settle it by, so without
  this it would never be decided in the founding joined.
- **A space that cannot open yet never ends or holds up the start**
  (2026-12-26, ours, from draft 4g's 4.1): it is asked for again on a change,
  and what needs it says why not until then.
- **A miss under a hand-over is not a loss** (2026-12-26, as Dagda's v10
  header now says): what a returning node brought may still supply the
  object, so our adapter answers "out of reach", and nothing is rebuilt or
  told as gone.
- **A refill says why each object is missing** (2026-12-26, the cluster
  model's four answers): an operator waits for a node out of reach and turns
  to a backup for a loss. The answer is a required member of
  `missing_objects`; a fetch that throws, or says an object is here when it is
  not, is `unfinished`, since nothing is known.
- **Today's Dagda never proves an object lost** (ours, 2026-12-26, by reading
  0.8.6): its `not_found` and `ensure_local` speak of the nodes reached, so our
  adapter answers "out of reach", and only G3 can bring "not found" or "gone".
  Consequence: until G3 a multi-pack index that is truly lost is not rebuilt,
  so the cluster-model branch does not ship before G3's adapter.
- **The admin interface does not care what it is served under** (Tom,
  2026-12-25, through LDC): "individual admin interfaces should really be just
  containers for the admin plugin for that system", and all use the common
  component library, with no jarring between systems. LDC's reading: one
  plugin, and a standalone page that is a thin shell over the same route
  table; no host name in settings, links relative, the app never picked by
  Host, a separate listener for the admin; only `tir-admin-ui`'s look. Shipped
  behaviour does not change before the first showing. **Our gaps**: (1a)
  no screens for users, repositories and tokens, whose routes take `ilm_`
  tokens only; (1b) the standalone page is not served and has no sign-on;
  (2a) the page and the manifest's entry are built for `/admin/`, below; (2b) git, the API and the admin share one
  listener; (2c) the older lists' `next` link is absolute when
  `https.public_url` is set; (3) one "Not here" page of our own. **Agreed
  with LDC**: 2c and 3 on the plugin branch before the repin merges it; 1b with
  Dannan 0.17.0; 2b in 0.2.0 (below); 1a after 0.2.0. The standalone page calls the plugin's
  own `mount(root, host)`, and Tir Admin writes the one standalone host, its
  sign-on included, in `tir-admin-ui`: we build none. **2a, as
  Tom has it now** (2026-12-25, through LDC, replacing both his earlier
  answers that day): "Routing for admin interfaces: Proper grown up RESTful
  paths, no amateur-hour hash or query routing, real paths, path base injection
  (that's what the admin shell is for), refreshes work properly, hard linking
  works properly. No exceptions." LDC's rule: (R1) real paths only; (R2) the
  shell is given its base and hands it on (`host.basePath`), and every link,
  asset and API address is built on what is handed, nothing naming "/" or a
  fixed path; (R3) any path under the base answers the shell page (assets and
  API excepted), so a refresh and a hard link open their screen, an unknown one
  the not-found screen. The gate gains three browser tests of the built admin
  under a base that is not "/": a hard link, a refresh, a link that keeps the
  base; no admin work merges without them and `tir-admin-ui`'s source check.
  Tir Admin and the library design how the base is given and the manifest's
  entry; **that design is accepted (2026-12-25): the one reference is
  `/Users/me/devroot/tir-admin/docs/admin-base.md`, read before any
  admin work**. Builds start after the trial, which stays as it is: the library
  first, Dannan's part in **0.17.0** (not 0.16.0), then ours. For us: the
  service is configured with its base and Dannan's kit writes it into the page;
  `entry` has no leading slash (the console refuses the old form from its
  0.2.0); the reserved names of its item 7, `signed-on` among them, are never
  screens; a screen's path is made by the library's helper; the tests run by
  the library's `checkRouting` in Playwright Test 1.66.1. **The admin gets its own
  listener, base `/`** (LDC, 2026-12-25: "separate listeners stands"; the port
  is allowed): under `/admin/` on git's listener its page would have looked for
  the API and manifest where ours are not. So 2b comes before our next admin
  release, which is 0.2.0 as it carries the plugin, not after it; the root's
  API stays on git's listener for programs, and nothing is served at two
  places (LDC). To design before building, and it must say which listener has
  each route: the kit's go with the admin; the screens of 1a need the users,
  repositories and tokens routes that programs use at the root. A new port on
  the live nodes goes to LDC first, with its number. An admin API with no
  page, module or manifest entry may merge on Dannan 0.16.0; the page waits
  for 0.17.0. Tom, through LDC: no page is released before it follows the rule,
  so 0.2.0 on Dannan 0.16.0 carries the admin API alone, with no plugin module
  or manifest, unless it waits for 0.17.0. Tom: user apps follow the same routing rule, so any public page
  of ours comes under items 1 to 3, 7, 8, 10 and 11 of that design.
  LDC accepted our plan (2026-12-25), red first, after the trial: the
  tests; then the daemon's prefix and the manifest's entry; then 2c with `Location`,
  before the repin merge; the standalone page with the shared host, at Dannan 0.17.0. **Ours against it** (read 2026-12-25, plugin branch):
  - R1: none; both roots use `createBrowserRouter`.
  - R2: the plugin itself is right (its router on `host.basePath`, its API on
    `host.apiBase`, `admin/app/plugin.tsx:28,32`). Wrong: `BASE = "/admin/"` in
    `admin/vite.config.ts:16`, in the page, its assets and the manifest's
    entry; the standalone root, whose router takes the build's base and whose
    API has none (`admin/app/main.tsx:20,23`); the daemon's `plugin_prefix`
    and its refusal of another entry (`ilmarinen/admin/plugin_manifest.h:27`,
    `.cpp:60`); the older lists' `next` and the `Location` of what is made
    (2c, `ilmarinen/api/service.cpp`). In-app links written "/x" resolve under
    the router's base (`admin/app/screens.tsx:19,20,43`); allowed
    (LDC), as is "/api/v1/..." handed to the library's client: the check flags
    only addresses the browser sees raw.
  - R3: the daemon serves no page at all (1b). Dannan's `StaticSite` with
    `spa_fallback` answers 404 for a path whose last part has a dot, so a
    screen for a repository named `node.js` would not survive a refresh (with
    Dannan: its fallback will go by a reserved assets prefix); our
    test stand does the same (`admin/test/stand.ts:96`). One listener holds
    git, the API and the admin, so the shell answers only under its own base.
  - Tests: a hard link and a link that keeps the base pass today for the plugin
    under `/c/local/ilmarinen`; no refresh test; none for the standalone page
    under another base than the one it was built for.
  Dark and light themes come from the library too. `https.public_url` stays,
  for clone and LFS addresses.
- **Directory reads: draft 3 accepted by LDC** (2026-12-25;
  `2026-12-25-directory-reads.md`): a fresh caught-up answer before the reads,
  503 where the node cannot say, no majority commits (Tom's 2026-12-02 ruling
  stands), no polling stopgap. In 0.2.0 at the Dagda 0.9.0 repin, tests red
  first; the cost measured on a cluster with a distant node, and the numbers to
  LDC before it is accepted. **A node cut off, or the last one left, serves a
  token it holds** (Tom, 2026-12-25, through LDC: "Serve it"); the cost: a
  token revoked elsewhere works there until the split heals.
- **develop calls itself 0.2.0** (Tom, 2026-12-25, through LDC: "Keep 0.2.0
  on develop"). d5cc707 was pushed before he was asked; every version bump
  needs his fresh yes first. No tag or package until another, after the rest
  of 0.2.0 and the sanitizer runs. clang, asan and tsan run locally once each,
  on the 0.2.0 tip after the repin (LDC).
- **A Tir Admin trial comes before the rest of the plugin work** (Tom,
  2026-12-25, through LDC): on three build machines, untagged, nothing live;
  Aonbharr serves the console, Lugh signs on, the plugins are mounted. Its
  priority is after Dannan and Dagda. The branch still merges to develop only
  after the upstream tags. Lugh stays optional: Ilmarinen builds and serves
  without it.
- **A push's records are kept in spool files read and written by call, never
  mapped** (LDC, 2026-12-25): one failing disk read of a mapped file would end
  the whole node, every push on it and its place in the cluster, where a call
  fails one push by name. The spool keeps `spool.reserve_bytes` free, 1 GiB by
  default: with pack bytes unbounded as git's are, a push must not fill the
  disk. The bound is ours, not git's, and the docs say so. Order: tables and
  count, the index move, then pack bytes, object size, chains and outside
  bases, all in 0.2.0.
- **Law 2 is carried as Dagda has it** (Tom, 2026-12-25, through LDC: "Carry
  it as written"): background work must happen, within a reserved share that
  is never zero. Source: Dagda eed9af232.
- **One test runs under tsan without the lock-order detector** (LDC,
  2026-12-25), in its own process with race detection on: the hang is the
  detector's limit of 64 held locks, not a reported fault. The rest of the
  suite keeps the detector. Dagda cuts its claim stripes from 64 to 32 in
  0.9.0, so the special case goes at that repin.

- **The release is 0.2.0 and carries SSH** (Tom, 2026-12-25, through LDC:
  "0.2.0 carrying SSH too"); no 0.1.2 is made. Reason: it now holds Dannan
  0.16.0, Dagda 0.9.0's one-way move, our own record change and a planned stop
  of the whole cluster, which is a minor's work, and SSH held that number.
  Law 2's gaps 1 and 2 go in it (LDC). develop is pushed as each step lands
  green (LDC; Tom, 2026-12-24: "Push when you need to"). The tag and any
  deploy still need his fresh yes.
- **0.1.2 waits for Dagda 0.9.0** (superseded in its number by the entry above; Tom, 2026-12-25, through LDC: "Wait for
  Dagda 0.9.0"; his "Yes, 0.8.7" of that day is superseded, there being no
  0.8.7). ThreadSanitizer reports on 0.8.6 that `CaughtUpTracker` takes a
  watch's gate and its own hold in both orders. By Dagda's reading it cannot
  deadlock, but the release takes the real fix, with the one for owed copies:
  nothing is suppressed, and nothing ships on 0.8.6.
- **An index too large to leave its node** (LDC, 2026-12-24, on my report that
  such a push was acknowledged, which was wrong: "Resume here"): 0.1.2 refuses
  the push, since an acknowledged push that can never leave its node is a
  durability lie, and Tom's rule is one batched patch, not 0.1.2 and then
  0.1.3. Red test first, the release notes in the same commit, the gate once
  more on the new tip; the counts on 34ff020 stand for the rest. The move of
  indexes to DATA pieces, which removes the cap, is planned work in 0.2.0, its
  one-way record change made at the same announced whole-cluster stop as Dagda
  0.9.0 and 0.10.0.
- **Tests past ThreadSanitizer's 65,536 calls** (LDC, 2026-12-24): five are
  skipped under it, decided at compile time by `__SANITIZE_THREAD__`, never by
  name or environment, the reason giving the limit and the depth; they test
  depth, not races. A smaller test beside them goes at most half the limit, its
  measured depth in the commit message; the endless definition at the default
  10,000 calls may go to 45,000 (it is 40,013), as its limit is a count of
  calls. A tsan run that does not finish is no pass, and any other test that
  meets a sanitizer's limit goes to LDC before it is skipped. A red that ends
  the process is recorded by its status or signal, never read from silence.
- **Tests past AddressSanitizer's 64 MiB at a throw** (its issue 189; LDC,
  2026-12-24): two are skipped under it, each on a measured or computed figure:
  `ARunThatWouldPassItsStackIsRefused`, and the endless definition at the
  default (96,845,648 bytes). Decided by `__SANITIZE_ADDRESS__` alone. The same
  definition at 1,000 calls stays running there, and the default must pass in
  release, tsan and clang before the tag.
- **Pack indexes, the shape** (LDC, 2026-12-24): draft 2 accepted, all in
  0.2.0. LFS objects take the same record change in the same move, so there is
  one stop; an on-disk block cache setting, off by default; the 1 TiB pack
  limit goes; the rehearsal measures the largest live LFS object and pack. Reading an
  index by the piece is its own step but also in 0.2.0, since without it the
  limits are on paper only (176 GB for git's largest pack). The daemon refuses
  the old record form and serves nothing until the move is marked done.
- **Whole-cluster stops** (Tom, 2026-12-24, through LDC): one stop for a format
  change is allowed, announced, with his yes and a way back. Upgrades node by
  node are required from Dagda 0.10.0. Whether the move to 0.10.0 is itself
  the last stop or the first without one is to be read from Dagda's release.
- 2026-12-24, Tom (through LDC): "Tag what is done now". 0.1.2 is cut from
  develop as it stands, on Dannan 0.14.2 and Dagda 0.8.6, once the sanitizers
  and hosted CI are green. The plugin's API side, the standalone page's
  sign-on, `fold_case`, the wide-integer refusal and the move to Dannan 0.16.0
  go to the next minor, as Dannan 0.16.0 brings Dagda 0.10.0, two one-way
  moves and a stop of the whole cluster. This replaces "0.1.2's tag waits" in
  the two entries of 2026-12-23 below, and "in 0.1.2" in that of 2026-12-24
  on the page's sign-on.
- 2026-12-24, Tom (AskUserQuestion, on the push of develop for 0.1.2): "Push
  when you need to".
- 2026-12-23, Tom (asked directly, after his word through LDC that "Your
  Tir Admin plugin should be higher priority"): the plugin ships in 0.1.2,
  not 0.2.0, and what is available is built now, ahead of the rest of 0.1.2:
  "There should be shared code already, talk to tir admin, and yes buold what
  is available". Tir Admin, the same day: tir-admin-ui 0.1.7 has the shared
  Overview (whoami, cluster, node) and the Dannan screens; stay on
  react-router 7, the library's range; scopes ilmarinen:read,
  ilmarinen:<area>.write and ilmarinen:admin, admin including the others,
  applied by the service. So 0.1.2's tag now waits on the plugin too: its
  API side on Dannan 0.16.0's kit, and Lugh on the cluster for its use there.
- 2026-12-24, LDC: the crash on a deeply nested value is not left: Dannan is
  asked for the mend, and until it lands ilm refuses by name at what the stack
  is measured to carry. Mine, the same day: the setting is its own,
  `jq.max_value_depth`, as `jq.max_depth` (a filter's nesting, 10000) is far
  below what the stack carries for a value and would refuse values that work.
- 2026-12-23, mine: jq step 7 follows gojq's command where gh leaves a hole
  that costs the user something, and gh elsewhere. gh gives gojq only the
  environment, so in gh `debug`, `stderr` and `input_filename` are not
  defined; ilm has them, as gojq's command does (the capability principle;
  the design already asked for `debug` and `stderr`). `input` and `inputs`
  are refused when the filter is read, "input(s)/0 is not allowed", as in gh:
  there is no input beyond the answer. `halt_error` exits as gojq's command
  does (5, or the code given), where gh always exits 1.
- 2026-12-23, mine: `date`, `dateadd` and `datesub` (jq 1.6) stay unknown
  functions, because gojq v0.12.20, the reference, has none of them; the jq
  design's "dateadd? (not in gojq)" and "date" are settled so.
- 2026-12-23, LDC: the IoC check also names direct `time()`, `localtime_r`
  and their kin outside the adapters, as dates are where a hidden clock or
  time-zone read slips in.
- 2026-12-22, mine: how deep a jq definition may call itself is bounded,
  because each level is C++ stack where gojq makes tail calls jumps: now
  `jq.max_calls`, 10000 (it was 1000, fixed). `while`, `until`, `repeat` and
  `recurse/1` are loops, not definitions, and never meet it.
- 2026-12-22, mine: a math builtin with several arguments (pow, atan2,
  fma and the rest) takes the cartesian product of its arguments' values,
  the first argument varying fastest, as gojq's funcs evaluate them.
- 2026-12-23, Tom: jq's i flag folds case by Dannan's
  `encoding::fold_case` (Unicode 17.0.0), released in Dannan 0.16.0; no
  copy here (the stack's rule 3). Its rows wait in
  `CliJq.DISABLED_CaseIgnoredAsGojqTestsIt`, enabled at that repin, and
  0.1.2's tag waits for the repin.
- 2026-12-23, Tom (via LDC, "Ok, do this please"): while waiting on an
  upstream release, build and test against the upstream's develop in a private
  prefix, on a feature branch, so a fault is found before the tag. It merges to
  develop only after the upstream tag; nothing is packaged, released or
  deployed on an untagged pin; a fault goes to the upstream session and LDC at
  once. Behind the critical path. Here: the Dannan 0.16.0 and Dagda 0.9.0
  repins, in the gaps after jq step 6.
- 2026-12-23, Tom (via LDC): `--jq` turns on Dannan 0.16.0's opt-in JSON
  parse option refusing an integer past 64 bits, with where it was, so it
  fails loudly rather than losing digits; exact big integers come in Dannan
  0.17.0, which lifts the cap (gojq's: arbitrary precision).
- 2026-12-23, Tom: Unicode categories and scripts for `\p` live in
  Ilmarinen (the lowest project needing them), generated at build from
  vendored Unicode 17.0.0 data, as Dannan's folding is; Go's are 15.0.0,
  17.0.0 only adds.
- 2026-12-23, mine: gojq v0.12.20 takes the regex flags g, i and m only (m
  is Go's (?s)); anything else is refused, "unsupported regular expression
  flag". The jq design listed jq's set; gojq's wins, as the reference.
- 2026-12-22, mine: jq's mathematics is the C library's, except `cbrt`,
  which is Go's math.Cbrt by hand, because glibc on arm64 gives
  `27 | cbrt` as 3.0000000000000004 where gojq gives 3. Other functions may
  differ from Go's in the last place; each such case found is ported as
  cbrt was, not tolerated in a test.
- 2026-12-22, mine: `--jq`'s reference is gojq v0.12.20, the jq gh embeds,
  where it differs from jq (sorted keys, code-point strings, its builtin
  list and arities, its formats); regular expressions are RE2's syntax by a
  hand-written Pike VM, linear in the input, as gojq uses Go's regexp and
  a backtracking engine would let a pattern stall the command.
- 2026-12-22, mine: `ilm`'s manual pages come from a hidden `ilm manuals
  <dir>` run at build time over the real command tree (gh's gen-docs), so a
  page cannot say what the help does not; no date in `.TH`, for
  reproducible builds. The skill is installed at
  /usr/share/ilm/skills/ilm/SKILL.md, as a system package must not write
  into a user's ~/.claude.
- 2026-12-24, Tom (AskUserQuestion): the standalone admin page signs on in
  0.1.2 through Dannan 0.16.0's `admin::PasswordSignOn`, its administrators
  in each node's configuration with hashed passwords. It works with the store
  down and stores nothing new; each node is configured, and a session is one
  node's. Passwords on accounts, and waiting for Lugh, were not taken.
- 2026-12-24, Tom (AskUserQuestion), on the four designs: `release`, then
  `issue` and `pr`, then `workflow` come after 0.1.2, each its own minor
  version; this replaces the part of 2026-12-22 below that put them in
  0.1.2. Reason: the merge, the diff, YAML, the expressions and the runner
  are each large, and 0.1.2 holds the plugin. An issue's number is given by
  one node at a time for each repository; a cut-off side still opens issues,
  and a number used twice is mended when the sides meet, one keeping it and
  the other's old number pointing to its new one. Workflow jobs run on
  `ilmarinen-runner`, a program of ours on machines the owner names, never on
  a node of the cluster, and actions from github.com are refused unless the
  operator turns them on. `ilm release` shows and checks SHA-256; `verify`
  and `verify-asset` are refused by name until the signing key's custody is
  designed. Where these versions fall beside SSH's 0.2.0 is not yet said.
- 2026-12-22, Tom (AskUserQuestion): `release`, `pr`, `issue` and `workflow`
  are all in 0.1.2, each a forge feature with its design, its server work
  and its `ilm` commands; all of jq is in 0.1.2 (definitions, `reduce`,
  `foreach`, paths, formats), its limits configurable at jq's own; and
  lintian passes 0.1.2 with no exception: `ilm`'s manual pages generated
  from its own help at build time, as `gh` does, and `ilmarinend.8`
  written by hand now (brought forward from 0.2.0).
- 2026-12-21, `--template` nests template calls and control structures
  together to 2000, and calls alone to 1000 (Go's own allows 100000), as
  each is a frame of the C++ stack where Go's stack grows: a limit below
  Go's, to be listed for Tom with the design's other limits.
- 2026-12-21, feature/ilm-rest is squashed onto develop (Lir): its commits
  05b5ec4 to d489fd5 were not built singly and fail their own tests, which is
  acceptable only squashed. The full suite is owed once at its tip first.
- 2026-12-21, `ilm user`'s shapes: a user is addressed by name; `edit` takes
  `--state active|suspended` and `--admin[=false]`; the JSON fields `login`
  and `name` are `gh`'s, so that what reads `gh` reads `ilm`. `--json` fields
  come in order of name, as `gh`'s do.
- 2026-12-21, a new token's file (Lir): `ilm token create --output FILE` opens
  a new file exclusively at 0600 (which follows no symbolic link) before it
  asks the forge, refuses a name that is taken, and removes the file if no
  token is made: a token made and not written could only be revoked, and no
  shell can empty an older file first. It is the only form the skill gives and
  its checker accepts. Without it, a standard output that is a regular file
  readable by group or others is refused, as is one that cannot be told.
- 2026-12-21, `ilm node`: a check that does not pass is exit code 1 with its
  evidence printed, though the API answers it 200, so that a script cannot
  take it for a pass; `claims` only reads unless given `--again`.
- 2026-12-21, `ilm token`: `create` prints the token's text alone on standard
  output, once, so that it can be piped to where it is kept, and says the rest
  on standard error; `revoke` takes an id, since names may repeat; `--user`
  names another's, else the user signed in. The skill has it piped, never
  shown.
- 2026-12-21, a user by name: `GET /users?name=<name>`, an administrator's as
  the list is, answers a list of that one user or of none. Not a name in
  `/users/{id}`: 32 hex digits are a valid name too, so the two could not be
  told apart. A forge before it ignores the parameter and answers a page of
  everyone, so `ilm` takes from the answer only the user whose name it is.
- 2026-12-21, `ilm repo view` and the README: only the API's own "README not
  found" (`api::no_readme`) means there is none. A ref that is not there is an
  error; a README past the forge's bound, or a forge without the call (any
  before 0.1.2), is said to be that, on standard error for a program. So no
  repository is said to lack a README that has one. For a program the text is
  as stored, as gh gives it; on a terminal it is not rendered, and its control
  characters are shown, not sent.
- 2026-12-22, mine: the ilm package installs the skill at
  /usr/share/ilm/skills/ilm/SKILL.md. Reason: Claude Code reads skills from a
  user's ~/.claude/skills, which a system package must not write; the package
  description says to link it there.
- 2026-12-21, the skill for `ilm` (Tom, through Lir): `skills/ilm/SKILL.md`
  here, shipped in ilm's package. Its rules: never paste a token into a page or
  print one; what changes the forge (merge, delete, create a token or user,
  push) needs the user's explicit word in that message; reads are fine within
  the repository and task the user named, and `ilm auth token` is never run,
  not even into a pipe (Lir's review). Its
  test holds it to `ilm help reference` both ways, so it cannot name a command,
  flag or JSON field that does not exist nor miss a command that does, and no
  example prints a token or skips a confirmation. Pull requests and pages have
  no command and no route, and it says so.
- 2026-12-21, a node lost at a repack's commit is two cases, each a test. A
  commit is acknowledged in its own node's head and then spreads (design 4.4),
  so a node lost before that leaves the others naming the four sources, whole,
  and another node rolls them; one lost after leaves them naming the roll-up,
  whole because its pieces were `replicated` before the commit. In both every
  object is read without the lost node, and after the heal every node names
  the same packs. The first writing of the test asked for the second's names
  in the first's case.

- 2026-12-21, the README call (`GET /repos/{owner}/{repo}/readme?ref=`), its
  design, nothing written yet:
  - `repo/readme.h`, `ReadmeSearch`: pure, as the walk is (it says which
    object it wants and is supplied it). From a commit or a tag to the root
    tree; then `.github`, the root, `docs`, the order GitHub documents. In a
    directory, names in any case: `readme.md`, `readme.markdown`, another one
    extension, none, then the rest (`README.fr.md`). Symbolic links are
    followed inside the tree: at most 40, git's own bound
    (tree-walk.c), and a target of at most 4096 bytes. One that leads
    nowhere passes to the next name. It ends with the path, the blob's id and
    its size; the content is read after.
  - The service reads through `load_snapshot`, `stored_ranges` and
    `read_objects`, so `ApiService::serve_repositories` is also given the
    `PackStore`. `ref` is a full ref name, a branch, a tag or an object id;
    none is the default branch. Access as `GET /repos/{owner}/{repo}`; 404
    when there is no such ref or no README.
  - The answer has GitHub's members (`type`, `name`, `path`, `sha`, `size`,
    `encoding`, `content`). Past a bound (`ApiOptions`, 8 MiB; GitHub's is
    1 MiB) `encoding` is `none` and `content` empty, as GitHub answers, since
    anyone may ask it of a public repository and it is held whole in memory.
  - A short `ref` is a branch, then a tag, then an object id. Damaged stored
    objects end the request 500 and count in the node's damage figure, as
    git's routes do, so `ApiService::make` is given that counter too.
  - Then `ilm repo view` shows it.

- 2026-12-21, Lir: a disabled test that waits on nothing outside Ilmarinen is
  a fault of ours, and goes into 0.1.2. The repack's test 4 was one: its body
  was only a failure, not "kept written" as this plan said, and by reading it
  needs no `SimNetwork::hold`, as the fixture can step the run and cut the
  node off once its commit shows. This replaces 2026-12-14's decision that it
  waits for Dannan 0.16.0.
- 2026-12-21, Lir accepted: `RepackLeaseTest`'s case that always ended in
  GTEST_SKIP is two. What holds today is enabled
  (`ARunWhoseNodeWasDroppedPastTheWindowLeavesOneRollUpAndEveryObjectReadable`);
  the refusal is `DISABLED_ARunWhoseNodeWasDroppedPastTheWindowHasItsCommitRefused`
  until Dagda's commit fenced by a lease epoch (E9, 0.9.0). Reason: an
  unconditional skip hides a wait, and disabling all of it loses coverage.
- 2026-12-21, Lir, on Ilmarinen's recommendation: the merges to local develop
  wait for the forced run (done), not for Dagda 0.9.0. The in-flight case goes
  on develop as `DISABLED_`, naming the owed pass's mend, and is enabled at
  the repin to 0.9.0, when it must pass. Reason: the cause is known and is
  Dagda's, and no test that can fail by chance goes onto develop.
- 2026-12-21, Tom (through Lir): what is pushed as develop is 398643b, the
  published develop plus the clang mend alone. Reason: hosted CI goes green
  without publishing a test known to fail on a loaded machine.
- 2026-12-21, Lir, on Ilmarinen's recommendation: feature/ilm and
  feature/ioc-check do not merge to develop until the racing test's cause is
  forced. Reason: a test known to fail on a loaded Pi does not go onto
  develop. If the held call makes it red every time, the fault is Dagda's:
  it is sent there with the seam, and our wait is then bounded in world time.
- 2026-12-21, Tom (through Lir): the index changes go in 0.1.2, not a patch
  of their own. An index maintenance makes is named only once a majority of
  the agreed members hold it: a build that falls short names nothing and
  loses nothing. A multi-pack index that cannot be read is skipped, as the
  reachability index is: both are only derived. A push's index stays at one
  holder, relying on Dagda 0.8.6's recorded debt: its pieces are at
  `persisted` too (design 4.4), and a majority would refuse pushes on a
  cut-off node. The docs state what is left: the push's node lost for good
  before it is back in touch. Ilmarinen's reading, told to Lir with the
  counts: "cannot be read" includes one of the wrong kind or object format.
- 2026-12-19, Tom: forge4 joins as a fourth node and serves git
  publicly, through its HAProxy's SNI split like the other sites. Its
  git.tomcully.com address is a Manannan-managed record that follows its
  dynamic public address, never a static record, and waits for Manannan's
  F3 fix. F3 is in Manannan 0.6.0; all four nodes run 0.5.5 (2026-12-24).
  Manannan says when 0.6.0 is on every node, and the record is added then. Reason: following a node's changing address is Manannan's job.
- 2026-12-20, Tom: forge4 is a backup at all three other sites (forge1
  and forge3 with the 8443 forward; forge2 on Tom's own yes, asked
  directly). Reason: any site's HAProxy falls back to any node with a
  public :8443.

- **2026-12-21: what "cannot be read" covers** (mine, within Tom's answer).
  A multi-pack index is skipped when no node supplies it, when it is of the
  wrong kind or object format, or when it is not read within 10 s
  (`SnapshotLimits::multi_load`): the packs' own indexes say all it does. A
  pack's own index still fails the load. `repack.index_holders` now governs
  every index maintenance names, not the rolled pack's alone.
- **2026-12-16: `ilm repo`, where gh's way does not fit** (mine). With
  `git_protocol` ssh, `create --clone` and `--source` refuse before anything
  is made, since 0.1.2 serves no SSH; plain `create` works. `set-default`
  asks the forge that the repository exists before it keeps the choice.
  `rename` answers 0 with a warning when only the remote's address could not
  be changed: the rename itself is done. `--view` with `--unset` is refused.
- **2026-12-16: develop's 0.8.6 merge is pushed with feature/ilm's suite**
  (mine), not before: one full suite proves the pin, ls-refs and ilm's
  server together, where each has only been proved alone.
  Lir, the same day: a full suite passes on the merged tree before it lands;
  ilm's counts, as its tree is develop whole plus ilm, and what is pushed is
  that tree. If the pin must go out first, develop's own suite runs first.
- **2026-12-16: the IoC check allows `std::thread::id`** (mine), and no
  other use of std::thread. An id is a value that says which thread this
  is; nothing is started or waited on, so there is nothing to inject. The
  stop barrier needs it to let a body stop its own component.
- **2026-12-16: `ilm --jq` is a part of jq, refusing the rest by name**
  (mine, until Tom rules on all of jq): no definitions, `reduce`,
  `foreach`, assignment, regular expressions, dates or environment. It
  prints a fraction as it is, where `gh` cuts one to two places, which
  loses data.
- **2026-12-16: what `ilm api --jq` does not filter** (mine): an answer
  over 299, which `gh` filters unless it is a server error, is printed as
  it came with the failure told, since a filter written for the success
  would hide the reason. An answer that is not JSON is refused. An escape
  character that the filter brings out is refused as in a plain answer;
  in `--json` elsewhere it is shown as `^[`, for names on the forge are
  other people's text.
- **2026-12-16: where `ilm auth` is not `gh auth`** (mine). `login` takes
  a token on standard input only: there is no browser, and no scopes to ask
  for. There is no `refresh`: a token's scopes are fixed when it is made. A
  forge that cannot be reached is shown as an error, not as an invalid
  token. A signed-in account has no tick before it (plain text only).
- **2026-12-16: `ilm` asks for a list's next page only on the host that
  answered** (mine). With only `ILM_TOKEN` set its token goes to the host
  named, so a `Link` naming another would let a forge choose who else is
  sent it; `ilm` refuses, saying where the page was. It follows no redirect
  for the same reason, and speaks plain HTTP only to this machine.
- **2026-12-16: `ilm` sends `ILM_TOKEN` only to the default host**
  (`ILM_HOST`, else the only one signed in to), or to any when there is
  none, as `gh` keeps `GH_TOKEN` to github.com: a token in the environment
  names no host, and must not reach another cluster.
- **Lir, 2026-12-16: the build nodes keep the installed libdagda 0.8.5**,
  which Tir ML's run 3 links and others pin exactly; Lir says when they
  move. So the 0.8.6 pin is gated against the released packages unpacked in
  Ilmarinen's own directory on the node and named by CMAKE_PREFIX_PATH
  before `tools/ci.sh release`.
- **2026-12-16: a user's tokens and keys are found by an index**, a
  register per token and key written in the record's own commit, not by a
  scan (mine). A scan costs every token of the cluster for one user's list.
  Those made by 0.1.1, which writes no index, get theirs from a walk each
  node makes at its start; the node that comes to 0.1.2 last walks after
  the last 0.1.1 has stopped, so a list may leave out a token made during
  the roll until then (for 0.1.2's notes). The record stays the truth: an
  entry without one is passed over, so a stale index never shows a token.
  An unscoped token keeps its version 1 record and only a
  repository-scoped one is written as version 2, which 0.1.1 refuses: the
  safe side during a roll. The walk starts when the node is ready to serve,
  not when its stores open, because before that it may lack its peers'
  tokens; an entry is written without a condition, because one whose record
  has gone shows nothing.
- **2026-12-16: changing and deleting a user** (mine). Administrators only:
  a token scoped for repositories must not change an account. `PATCH` takes
  `name`, `full_name`, `email`, `admin` and `state` ("active" or
  "suspended", as a user is shown: a flag beside it would give one fact two
  names), in one commit, so
  the directory's rename and update become one `change_user`. An
  administrator may not delete, suspend or demote themselves, so a cluster
  is never left without one by a single call. `DELETE` is refused with 409
  while the user owns a repository (a repository is never deleted as a side
  effect), and otherwise removes the user, its name, its tokens, its keys
  and their index entries in one commit, 503 until the index's walk is done.
  The directory itself looks for the repository, and removes each thing on
  condition that it is as it was read, so a key another user has since
  added is a conflict, not a wrong deletion.
  A token made beside the deletion is refused at sign-in, its user gone;
  grants and memberships left name a random id nobody is given again.
- **2026-12-16: `ilm ssh-key` comes with SSH, in 0.2.0** (mine; told to Tom
  with the question on `release`, `pr`, `issue` and `workflow`). The routes
  that add, read and remove a key, and the key parser, are on feature/ssh;
  0.1.2 serves no SSH, so a key added there would do nothing. The directory's
  index of keys lands now, so `GET /users/{id}/keys` is added there.
- **2026-12-16: a repository is deleted in the directory first, and purged
  from its shard with deletions that are candidates** (design:
  `2026-12-14-ilm.md`, last section). Reason: erased keys would be brought
  back by the merge with any commit made alongside, and each kind of entry
  already has a value that names nothing, so no stored format changes and
  an older node of a rolling upgrade reads it. A PATCH writes the directory
  before the shard's HEAD, so a name already taken changes nothing, and the
  same PATCH again finishes one that failed between.
- **2026-12-16: who changes and deletes a repository, and the branch is
  read first.** As with making one: its owner, an owner of its
  organisation, or a user it gives admin, with a repo:write token; or an
  administrator's admin token. An administrator's repo:write token alone
  does not: it makes no repository for another either. Who may read it and
  not change it is told 403, anyone else 404 (401 anonymous). A PATCH
  that names a branch reads it before any write, so a missing one is 422
  with nothing changed; `SetHead` checks it again at the commit.
- **2026-12-16: repository rename is built now, for `ilm`.** It waited for
  the Dannan and Dagda update (Tom, 2026-12-11), which is under way, and
  `ilm`, which Tom put in 0.1.2, needs it.
- **Lir, 2026-12-16: the order of start and stop is tested, so it is not
  in the root.** The shard spaces' opening is a class of its own
  (`node/shard_opening.h`); its stop() only refuses and waits, and the root
  resets the services it built. Reason: behaviour in main() cannot be seen
  red, and a component never stops what it was handed.
- **2026-12-16: the API's lists.** Users and the cluster-wide repositories
  are in order of id, as GitHub's are, not of name: a user who lost their
  name in a split has no name register and must still be listed. An owner's
  repositories are in order of name. A page is filled on the server with
  what the asker may see, and its cursor is the last item shown, so no
  hidden repository's name or number leaks; an owner with nothing visible
  answers as an unknown owner does. `per_page` over 100 is 100; not a
  number, or 0, is 422 (`2026-12-14-ilm.md`).
- **2026-12-16: `/repos/{id}/copies` and a repository named `copies`.**
  Dannan's router takes the first route that matches, so the copies route
  falls through to the read by name when its first segment is no id, names
  nothing, or the asker does not administer. No repository name is
  reserved: git and its hosts reserve none.
- **Tom, 2026-12-16: `ilm` is in 0.1.2**, completed there, not 0.2.0
  ("Put ilm in 0.1.2 and complete it"). This overrides the next entry's
  release.
- **Tom, 2026-12-14: `ilm`.** A `gh`-conformant command line for the
  forge, `tools/ilm.cpp` in this repository, packaged with ilmarinend;
  the missing API calls added to the server; every group (auth, api, repo,
  administration, node, and the later gh groups after their forge
  designs); 0.2.0, after 0.1.2. Reason: his answers that day
  (`TODO/2026-12-14-ilm.md`).
- **Lir, 2026-12-14: Dagda 0.8.6 and the gate.** The pin moves to 0.8.6
  (a fix Ilmarinen needs: the rehearsal waits on it) after 2b. The tests
  keep waiting on CaughtUpGate, the gate production serves behind, and
  add an assertion that heads().caught_up has turned true. Reason: the
  tests wait on what production waits on, and the assertion proves
  Dagda's fix.
- **Lir, 2026-12-14: develop takes only a fully green suite of the
  committed tree merged with develop's tip**; uncommitted files are never
  in that run. A claim is taken and answered "taken" before its job
  starts, never in the same batch.

- 2026-12-14, Tom: every commit's author and committer address is
  mail@tomcully.com (name Tom Cully), history rewritten on every branch,
  tags 0.1.0 and 0.1.1 moved to the rewritten commits (trees identical),
  force-pushed with lease to origin and the forge; the repo's user.email
  set to match. Reason: his credit, on his address. Third parties
  (dependabot, GitHub) are left as they are.
  Done that day: 564 commits and both tags rewritten, every tree
  identical, all six branches and both tags force-pushed with lease to
  origin and the forge. Commit ids in these TODO files before 2026-12-14
  are the old history's: the old-to-new map is
  build/author-rewrite-commit-map.txt and the bundle
  build/before-author-fix.bundle keeps the old ids (both local, never
  committed).
- 2026-12-14, Lir: maintenance drains at Dannan's on_drain, the store
  still running, and releases its held leases there (done only once each
  release answers or times out); stop() is the flag-only backstop. Reason:
  an ordinary restart must not delay a repository's maintenance by an
  absence window, and Dagda's context is freed memory after stop.
- 2026-12-14, Tom (asked twice, confirmed): the roll-up drops duplicate
  objects (choice (b)), so every stored pack passes git `verify-pack` and
  `index-pack --strict` as well as plain `index-pack`. An OFS_DELTA naming
  a dropped copy is re-pointed to the kept copy or made a REF_DELTA,
  whichever is proved correct; the index comes from the pack as written.
  Why: a stored pack is valid to git as it stands ("better than git").

- 2026-12-14, Lir: repack step 6 commits AddPack and RemovePack only, then
  builds the midx and reach index together in the same lease run (the
  invariant covered() relies on). The rolled pack is written at
  `Durability::replicated` and its index to a majority, committed only
  when both have answered; durability per call, pushes stay `persisted`.
  A `lost` claim always asks again, within rounds. Test 9b's "refused"
  assertion waits (as a disabled test, 2026-12-21) for Dagda's commit fenced by a lease epoch (E9,
  asked of dagda-ee for 0.9.0); every other assertion stays.

- 2026-12-14, Lir: develop is always gated. Work lands on a
  `feature/<name>` branch; its full suite passes on the branch merged up to
  develop's tip, and only then is it merged to develop. Why: 7b20e75 went
  onto develop before its full suite ran.

- 2026-12-14, Lir: file reads go through the Spool port as writes do (the
  rule is ports for files; a check covering only writes was a gap). The
  IoC check covers reads and disk queries; write_pieces takes a reader,
  never a path. Why: a fake that keeps files in memory cannot be read back
  through std::ifstream, so tests would write real files again.

- 2026-12-14, Tom via Lir, push durability: "Keep one-node." The shard
  spaces keep `SpaceSpec::majority` off; a push is acknowledged once one
  node has fsynced it. The consequence is written into design 4.2 and
  docs/install.md ("Operating"); the code is unchanged.
- 2026-12-14, Lir: the caught-up gate fix (on a failed read after a
  counting notice, a fresh caught-up query, its answer taken as a notice)
  with per-notice and per-read logging, test first; the next rehearsal
  decides dagda-ee's mechanism. The three IoC findings are fixed test
  first in 0.1.2. Order: gate, repack (node loss forced), ls-refs. The
  pin stays for 0.1.2; Dannan's handler guard is on its develop 44b496af.
- 2026-12-14, Lir: the gate's fresh ask backs off on consecutive failed
  reads (one round trip, doubling, capped by a setting defaulting to
  30 s, reset by a finished read; the injected timer, no sleep; each
  failure logged with its count, WARN from the third), so a space whose
  reads fail fast never spins against a peer in trouble (discipline 2).
  An IoC check test is written in 0.1.2, red on the three known
  findings, green as each is fixed; then repack.
- 2026-12-14, Lir, the IoC check's 39 hits, all in 0.1.2, ordered
  around repack (P0 by Tom's word): (a) to (c) now, each test first;
  (d) with repack as one Spool port (open for writing, remove, space)
  that LFS, push and repack share, the real adapter in its own file,
  with a fake; then repack with node loss forced; (e) after repack,
  since both touch the pack store's concurrency, so one TSan run covers
  both. The check is committed once green; then ls-refs; then 0.1.2's
  sanitizer run, once.

- 2026-12-13, Lir on B: remove `max_packs` and its refusal, no setting
  (git bounds no count of packs; the bound protected nothing the others
  do not). The note's earlier design (open from the multi-pack index past
  the bound) did not fit: a snapshot holds every pack's own index.
- 2026-12-13, Lir on damage: stored bytes that are wrong are damage,
  counted apart from faults (" damage=N"), an ERROR with repository, pack
  and offset; the request ends alone with 500. Both damage test variants
  are kept.
- 2026-12-13, dagda-ee on C: option 1 (our entries' references), no
  provider of our own; AddPack's explicit claims go then; the domain's
  `garbage_grace` covers readers.

- 2026-12-13, Lir accepts the revised repack note: build, B first, red
  first. A lost run's DATA pieces count in the worst case beside its spool
  (neither is reclaimed until C); leftover spool cleanup removes only
  spools no run on this node holds open, guaranteed by one run at a time
  per node and said so in the code. The note is committed with the work.

- 2026-12-13, Lir on the repack note (`2026-12-13-repack.md`):
  - The shape is accepted: copy without recompressing, under the maint lease, one commit, node loss forced at each step. The copy roll-up is 0.1.2's repack; a full reachable-only rewrite goes on 0.2.0's list.
  - B is in 0.1.2, red first: a repository is never unreadable past the pack bound.
  - C goes to 0.2.0 only if the forge's Dagda share holds the storage the roll-ups add until then, with room to spare; otherwise C, or a bounded form of it, comes into 0.1.2. The design question goes to dagda-ee now either way.
  - Before building, the note settles: renewing the lease through a long copy (tested with a copy forced to outlast one term), the storage numbers, git's index-pack on a rolled pack holding a duplicate, offsets past 4 GiB through the fake store, and a check of the spool's free space before a run.
- 2026-12-13, Tom and Lir:
  - The capability principle goes into CLAUDE.md on Tom's yes. Git and a git host set the floor, and the only limits are git's own. The audit of our own limits follows the rehearsal; each limit goes to Lir before any fix.
  - The web interface never signs anyone in by a pasted token. This is Tom's rule everywhere, and it is now in the design and LLMS.yaml.
  - LLMS.yaml is brought current before any release.
  - Rehearsal diff f is accepted. Replace is record-only, so a node that is not healthy is recorded and what was set aside is put back.
  - The 4 clone failures inside each node's own restart window are expected with no load balancer.
  - With the mission over, Ilmarinen is last in cluster priority: it takes free cores and yields when asked.
- 2026-12-13, Dagda: adopting a blank DATA disk is manual until Dagda's proposed command lands. That manual step is now in docs/install.md.

- 0.1.1 accepted (Lir, 2026-12-13, the four staged sums re-checked):
  the rehearsal runs on the staged packages now; signing and apt are the
  maintainer's; the deploy waits for Tom's go. GitHub's `ci.yml` and
  `codeql.yml` are switched back on for develop and main, under Tom's
  standing "There absolutely should be Github CI. But it should work
  properly"; the first run of each is watched and reported. One that fails
  is switched off again as a stopgap and its cause goes to Lir before any
  fix. Both got `workflow_dispatch` so a first run can be started without a
  code change; main's first run comes with the next release merged to it.
- No tag, version bump, release, package or announcement without a fresh
  yes from Lir, given when the work is done; that includes versions already
  planned or approved, 0.1.1 too (Tom via Lir, 2026-12-13: less version
  churn). Expect Lir to fold several changes into one version. This replaces
  CLAUDE.md's "a patch release is tagged on main as soon as its gate passes";
  gates and work on branches and develop go on as before. A release is
  made only for new functionality or because something needs it; fixes
  alone wait for the next release that qualifies, and being staged or
  tagged is no reason to ship. Asking Lir for a version names the
  functionality or what needs it (Tom via Lir, 2026-12-13: "there should
  only ever be a release if we have new functionality or something needs
  it"). Amended the same day: bug fixes to a version already in use may
  have a patch release, batched, one patch for many bugs, never one per
  bug ("one patch version for 10 bugs"). 0.1.1 qualifies (the three-node deploy needs it); 0.2.0 does
  (post-quantum on Dannan 0.15.0 and Dagda 0.9.0). Plans look one minor
  ahead: every planned feature is in 0.2.0 by default, and leaving one out
  is a deliberate descope, proposed to Lir with its reason for Tom (Tom via
  Lir, 2026-12-13: "ALL new functionality planned until the end of time is
  0.3.0. We MIGHT descope and leave more for 0.4.0, but we only plan one
  minor version ahead", Mimir's numbers as the example). A set of fixes is
  one patch.
- The recovery of a lost piece ends with the claims made again at the
  restored node and `complete` from all three, and the rehearsal requires it
  (Lir, 2026-12-11). Reason: a node put back from a backup lacks the claims
  made since, nothing gives them back, and a later Dagda might collect what
  is not claimed.
- The rehearsal brings a lost piece back from the backup a node's roll took,
  by 0.7.0, not from one taken on the new files (Lir, 2026-12-11). Reason:
  that is the backup the deploy has, and an old store marked as restored and
  opened by the new files is shown by no other case.
- Every project has hosted CI, on develop and main only, and it passes
  (Tom through Lir, 2026-12-10: "There absolutely should be Github CI. But
  it should work properly."). This corrects the same day's first reading,
  that what fails is switched off. Reason: the failure emails, and the
  charges to come. `ci.yml` and `codeql.yml` are disabled on GitHub only
  until 0.1.1 fixes them; their cause is Dannan built from source on a
  runner without its packages. Hosted CI is never a release gate, and no
  test is weakened for it; sanitizers and fuzzing stay on the build nodes.
- Building the new checks on this node (0.1.1): `GET /api/v1/node/peers`
  with `expect=N`, and `GET` and `POST /api/v1/node/claims`. A check that
  does not pass answers 200 with its evidence, since the check itself
  worked; 503 only until the shard spaces are open. Each answer names its
  node, since a balancer may send the request to any.
- 0.2.0 releases on Dagda 0.9.0 and Dannan 0.15.0, which exists; it waits
  for Dannan 0.16.0 only if it needs a 0.16-only feature, which is told to
  Lir first (Tom via Lir, 2026-12-13: "They should release on 0.15 now
  because it exists. They wait for 0.16 if they need 0.16 features"). This
  overrules Lir's own "repin once, onto 0.16.0" of the same day. 0.2.0
  needs none (read 2026-12-13): Dannan 0.15.0's `TlsTuning` sets the TLS
  groups, X25519MLKEM768 by default, classical ones under a named
  `crypto::Relaxation`, and `Stream::group()` names the one negotiated. The
  admin kit's token scheme is a proposed descope from 0.2.0 (to Lir,
  2026-12-13, for Tom): it needs Dannan 0.16.0, which 0.2.0 is not on, and
  is not written; Ilmarinen's tokens are random 256-bit values kept as digests.
- 0.1.1's packages ship with lintian's one warning, `no-manual-page
  [usr/bin/ilmarinend]`, recorded in the staging NOTES; the amd64 workflow
  lets it through for tag 0.1.1 alone; 0.2.0 ships a hand-written
  `ilmarinend.8` and is lintian-clean again (Lir, 2026-12-13). Reason: a
  release for one warning is churn.
- Every package and version gets amd64 debs too, built on GitHub's hosted
  runners from the tag, as Dannan's are; arm64 is built on a build node
  (Tom, 2026-12-10, via Lir 2026-12-13). This supersedes the arm64-only
  decision of 2026-12-07.
- The forge accepts a push creating `refs/heads/HEAD`, as GitHub does, and
  logs no ref updates (Tom, 2026-12-13: "Don't add extra functionality
  because of other people holding it wrong"; "No log"). Reason: the stray
  HEAD branches come from the git client. Pushing
  `refs/remotes/origin/*:refs/heads/*` sends the symref origin/HEAD, and
  with git 2.56.1 `^refs/remotes/origin/HEAD` does not stop it, while
  `^refs/heads/HEAD` does (shown against a local bare repository). The
  sessions were told the command through Lir.
- The single focus after 0.1.0 is the latest Dannan and Dagda: Dagda
  0.8.2, then Dannan 0.15.0, then Dagda 0.9.0 and 0.10.0 as each lands,
  each its own pin, fix by cause, gate and patch or minor release; no other
  development, feature/ssh included (Tom via Lir, 2026-12-07). Reason: the
  stack's crypto work changes every hosted system, and the systems move
  together.
- The Dagda repin is to 0.8.2, not 0.8.1 (Lir, 2026-12-07): 0.8.1's tag
  does not compile its own suite and was never packaged.
- Normal builds `find_package` the stack's -dev debs from tomcully-apt
  (libdannan-dev 0.14.1, libdagda-dev at the pin) instead of FetchContent
  or a prefix (Tom via Lir, 2026-12-07); it lands with 0.1.0's repin.
- 0.1.0 ships on Dagda 0.8.2, with one gate on that commit, not waiting for
  0.8.3 (Lir, 2026-12-10). Reason: the nodes no longer hold 0.7.1's -dev
  package.
- Dannan 0.15.0 removes `contract::steady_time_source()`: the root's
  listener and server (`tools/ilmarinend.cpp:220-230`) take main's
  SteadyTimeSource then (IoC item 7, done with the adoption).
- A minor or patch release is tagged on main as soon as its full gate
  passes, with no word from Tom, and Lir is told (Tom, 2026-12-08, here;
  `CLAUDE.md` says so). 0.1.0 is tagged here too (Lir, 2026-12-10).
- The reach index orders its objects afresh each build, as git's MIDX
  bitmaps do; the design says so (Tom, 2026-12-08). Reason: it matches the
  builder and git, and no bitmap outlives its build.
- No work-class scheduler for now (law 2): the index build runs one per
  node on the blocking pool; the scheduler comes with repack (Tom,
  2026-12-08).
- Reserve `api` and the admin frontend's top-level paths as owner names,
  refused with a test, after the stack update (Tom, 2026-12-08). Reason: an
  owner `api` with a repository `v1` would shadow the REST prefix.
- SSH key exchange mlkem768x25519-sha256 only on site B and site C
  too, one node at a time, each with an armed revert and a fresh login
  proven (Tom, 2026-12-08). Done that day: all three sites now.
- The asan finding's fix (test fixtures borrow the base fixture's sim time)
  merges from develop to main once its asan check passes, and asan runs
  cold again on the new main before the gate goes on (Tom, 2026-12-07).
  Reason: the gate is run on what is tagged.
- The SSH host CA key's path, the path only, is recorded in
  `CLAUDE.local.md`, never committed (Tom, 2026-12-07), so later sessions
  find it at gate 8.
- Questions to Tom go by AskUserQuestion only, with options and the
  recommendation first; a prose question is not read (Tom via Lir,
  2026-12-07).
- site B joins the cluster by connecting out and takes no inbound connection, so
  no site's HAProxy uses it as a git backup; site A and site C back each other
  (Tom, 2026-12-07). The backup line that had been DOWN since it was added was
  removed at site A and site C, each with an armed revert.

Not reopened without asking Tom. Tom's, 2026-11-29, unless said; the design
has the detail.

- **`LLMS.yaml` before every release** (Tom through Lir, 2026-12-10: "Before
  any release, LLMS.yaml MUST be updated and rationalised"): no tag, patch
  releases included, until the file has been read whole against the release,
  corrected, cut of repeats, validated and committed, and the release report
  says so. It names another project only if that project is public on GitHub.
  Done for 0.1.0.
- **`LLMS.yaml` is a standing order** (Tom through Lir, 2026-12-10): it
  stays in the root, follows the LLMS.yaml project's specification, is
  validated against its released schema before a commit, and changes in the
  same commit as anything it describes. No commands, instructions, secrets
  or private addresses; it is not installed, and no test or gate step reads
  it. Ideas for the schema go to the LLMS.yaml session by message, with a
  real example and who would use it, nothing private in them; a field of our
  own begins with `x-`.
  It refers to detail and does not hold it (Tom, the same day, to keep what
  agents load small): one interface per contract, pointing to where its
  members are listed; the maximum size is 1 MB. What no document says yet
  is written in a document, not in the manifest.

- **0.1.1 ships on Dagda 0.8.5, with a known limit** (Lir, 2026-12-11; 0.8.4 is
  skipped so the live nodes are upgraded once, with the fixes in), once
  Dagda confirms it is no worse than 0.7.0 for our data. The release notes
  say it plainly: a copy lost after its push has spread is not made again by
  the cluster, on one node or two; the pieces stay readable from the nodes
  that hold them. Lir puts it to Tom with the deploy. Dagda has since
  narrowed the limit (a node that keeps its state fetches what it claims),
  read and not tested, so the notes keep the wider words unless Lir says.
- **No way round Dagda's repair** (Lir and Dagda, 2026-12-11): no provider and
  no claims for repair's sake; the fix is Dagda 0.8.6, set by Lir as its next
  release after 0.8.5. The rehearsal's replaced-disk case records and gates
  nothing in 0.1.1; it is a gate of our release on 0.8.6.
- **No disk on the three live nodes is replaced or wiped** until that release
  without Tom's word and a checked copy elsewhere, and never two in turn
  (Lir, 2026-12-11).
- **The upgrade ends with the refill at every node** (Lir, 2026-12-11), each
  complete with nothing missing, unvisited or unlisted; until then all three
  backups and every store are kept. Why: the live build cannot count Git LFS
  copies, so one node may hold the only copy of a piece.
- **Bringing a piece back from a backup is rehearsed** (Lir, 2026-12-11):
  otherwise its first try would be on the live cluster with a piece already
  lost. The document calls it untested until then.
- **Owed counts of 0 let the roll go on and prove no copies** (Lir,
  2026-12-11): a write is answered with one copy, and a debt can be cut,
  never written, or another node's.
- **The way back to 0.7.0 is the backup** taken before the roll (Lir,
  2026-12-11). It does not open the upgraded store; it loses what that node
  alone held since, and the deploy steps say that and how long the backup is
  good for. Starting 0.7.0 on the upgraded store is not to be relied on:
  Dagda confirms by reading that one CONTROL debt, even paid, leaves journal
  records 0.7.0 refuses, so `owed.control` at 0 proves nothing on 0.8.0 to
  0.8.4, and nothing goes back to 0.8.1 to 0.8.4. A store 0.8.5 upgraded
  opens under 0.7.0 again once no DATA and no CONTROL is owed (Dagda through
  Lir, 2026-12-11, by reading, its tests not run): unproven until the
  rehearsal has done it, apart from the first way, and it must be known
  before the deploy goes to Tom.
- **Repository rename** is built after the Dannan and Dagda update, not now
  (Tom, 2026-12-11): a project asked for one, and waits for it rather than
  take another name. Tokens still reach every repository of their user.
- **Deleting gives no disk space back in 0.1.1** (Lir, 2026-12-11): a known
  limit, in the release notes and `docs/install.md` in those words; nothing
  is built for it now. Why: no claim of a shard's commit is ever released on
  Dagda 0.8.5 (upgrade document, "The claims a restored node lacks").
- **A backup starts a node for less than 30 days** from the stop it was taken
  at (read, not run): removals are recorded for 30 days, and an older state
  can bring a removed account, key, token or ref back. As the keeper of a
  piece it is kept until the refill has passed on all three.
- **No repair figure or repair sign in 0.1.1** (Lir, 2026-12-11, after a
  reading by Dagda and one here): repair works from what a provider or a
  register names, and nothing names our pieces, so its figures say nothing of
  them, on 0.7.0 or 0.8.5. The owed counts and the refill's report do.
- **No repin to Dagda 0.8.6 before Lir says its condition is met** (Lir,
  2026-12-11): no claim of a space that is not a register space is released
  when nothing names its object. Why: 0.8.6 narrows the rule that now
  protects our pieces.
- **The rehearsal script is approved whole**, and the claims walk not
  restoring DATA claims is accepted as a known limit, the remedy a refill
  (Lir, 2026-12-11).
- **A clone and fsck is no proof of copies** (Dagda through Lir, 2026-12-11):
  until 0.8.6 the recovery step after a lost disk is `ensure_local` at that
  node for every piece, each false reported; it makes no claim, so a second
  loss is not repaired either.
- **A refill command in 0.1.1** (Lir, 2026-12-11): `ensure_local` at one node
  for everything our records name, DATA and CONTROL, pack pieces and LFS
  objects. It names every id that came back false and never reports success
  while one is false or unvisited. The docs say it fetches copies and makes
  no claim. Lir is told if it grows well past 350 lines and as many of tests.
  Its shape: `POST /api/v1/node/refill`, administrators only, one walk of
  each space at its committed head that gathers CONTROL and DATA names
  together, then one fetch at a time within the request's deadline. It keeps
  no cursor: what is already held is passed over by a local look, so asking
  again is how a run out of time is finished, as with the claims. What the
  deadline left is counted as unvisited. Dagda's `ensure_local` answers true
  only when this node's own store holds the object, its cache not enough
  (read in Dagda's `distributed_store.cpp`, 2026-12-11). It takes no
  deadline and holds its thread, so the refill runs on the blocking pool one
  object at a time, and `stop()` ends a run between objects: without it a
  node's stop would wait out the request's whole deadline. The drain calls it
  first, so the HTTP server does not wait for a refill in flight. The answer
  lists every missing object and unlisted pack, uncapped: a cut list would
  hide an id.
- **The rehearsal never touches a live node** (Lir, 2026-12-11): its script
  refuses by name and by address, and Lir sees that proof before it runs.
- **The live cluster skips Dagda 0.8.2** (Lir, 2026-12-10): it waits for
  0.1.1 on 0.8.5, so there is one rehearsal, one backup and one restart of
  each node, ending on the version that converges in about a second. It was
  to be 0.8.3, whose package build failed and which will have no debs. The
  rehearsal checks that second on 0.8.5; if a restarted node takes longer,
  Lir is told before anything goes to Tom. The deploy goes to Tom before it
  starts.
- **The history is rewritten once, before the 0.1.0 tag** (Tom, through
  Lir, 2026-12-10), so the tag is cut on the rewritten commit and stays.
  Notes say site A, B, C and build-1 to build-4; the key is never
  committed. The gate stands, because every file outside `TODO/` is
  identical. Done once; no other force push is allowed.
- **The GitHub repository is public** (read 2026-12-10): no live host, lab
  address or private name goes into a committed file from now on; they stay
  in `CLAUDE.local.md`. What is already there leaves by the rewrite above.
- **0.1.0's scope** (the maintainer through Lir, 2026-12-07): smart HTTP,
  the REST API and the package, no SSH; the OpenAPI test and
  `MembersAreListedInPages` recorded as known. SSH is 0.2.0. The tag is
  Lir's, after one full gate on main, each step cold.
- **SSH shares port 22 with the hosts' sshd, piped to ilmarinend** (Tom,
  2026-12-07), as GitLab and Gitea do: the `git` user,
  `AuthorizedKeysCommand`, a forced command that is a byte pipe over an
  HTTP upgrade on the HTTPS listener, the stateful session in `ilmarinend`.
  One `ssh.secret` per cluster; host identity an Ed25519 SSH host CA kept
  off the nodes, signing each node's host key for `git.tomcully.com` and
  its own name. Refused: a local socket, SSH mapped onto stateless HTTP,
  native SSH. User keys ssh-ed25519 and ecdsa-sha2-nistp256 only.
- **SSH key exchange is mlkem768x25519-sha256 only, host-wide** (the
  maintainer through Lir, 2026-12-07): sshd cannot set it per user. One
  node at a time with an armed revert; site A done, the others on Tom's
  word.
- **Every session mirrors to git.tomcully.com** (the maintainer through
  Lir, 2026-12-06; Tom's word here 2026-12-07): all branches under
  tomdionysus, one repo:write token per session in a 0600 file under
  `<token directory>/`, never printed. A repository or a token is
  made here on Tom's word. One case needs no question (Tom, 2026-12-10): a
  project of Tom's asks for a backup of its GitHub repository, and that
  repository exists and is public; a public, empty one of the same name is
  made with its own token, and reported to Tom. Anything else is asked each
  time. Reason: every project is backing up to the forge. Made 2026-12-10,
  each with its session's token: `ath`, `tir-admin`, `LLMS.yaml` and
  `tir-admin-ui`, public, and `tomcully.com`, private. `pmalloc` was there
  already and got its session's token that day.
- **Post-quantum cryptography behind ports** (the maintainer, 2026-12-06;
  outranks the mission): hybrid X25519+ML-KEM-768, ML-DSA-65 identity, an
  Ed25519 SSH host key, RSA never selected. Each classical case kept for
  compatibility is a named `crypto::Relaxation`, accepted by default, a
  WARN per use and its own refuse setting: git HTTPS clients without the
  hybrid, the WebPKI ECDSA certificate, certbot's ACME connection, Ed25519
  and ECDSA SSH user keys, the SSH host key. Reason: classical public-key
  crypto is treated as breakable.
- **Dagda layout v20 migrates in place** (the maintainer, 2026-12-06): the
  cluster's data is kept.
- **No load runs** (the maintainer, 2026-12-06): causes are found by
  reasoning and deterministic tests; findings are reported before fixes.
- **The paced suite stays** (the coordinator, 2026-12-06): the real-time
  waits are Dagda's `run_paced`, raised with Dagda; a package build of a
  gated commit runs with `DEB_BUILD_OPTIONS=nocheck`.
- **Boost only through Dannan** (Lir, 2026-12-06): the pin lives once;
  `tools/ci.sh pinned-boost` refuses binaries naming `/usr/include/boost`.
- **CONTROL owed copies are Dagda's** (2026-12-06): no workaround here.
- **The copy census is an admin REST read** (Ilmarinen, 2026-12-06,
  reversible): `GET /api/v1/repos/{id}/copies`, an administrator's admin
  token only, with Dagda's copy count per piece. Check 7 needs evidence of
  a push's copies, and Dagda's count is that evidence.
- **Ready means caught up; a stop drains with a grace** (Lir, 2026-12-06):
  ready only once every space has caught up, a lone node still ready; a
  stopping node is unready for `https.drain_grace_ms` (default 15 s,
  HAProxy's (fall + 1) x inter) before its listener closes.
- **No special nodes; every write accepted** (Tom, 2026-12-02): a push is
  acknowledged once its objects are `persisted` and its commit is in the
  node's head; a fetch asks a bounded caught-up question and serves what
  the node has. Given up knowingly: a push whose node's disk is lost
  before it spread.
- **The REST API's rules** (Ilmarinen, 2026-12-02, reversible): a scope
  `admin`, given only to an administrator's token; `init` makes the
  administrator with one admin token printed once, never logged; only an
  administrator's admin token makes users, tokens and keys; a user reads
  itself and revokes its own tokens and keys; a repository is made by its
  owner or an organisation owner with `repo:write`, or an administrator;
  Bearer or Basic; 401 with a Bearer challenge to anonymous, 404 for what
  the caller may not see; a repository founded in its shard before it is
  named; times RFC 3339 UTC to the second; ids 32 lower-case hex; bodies
  at most 64 KiB, unknown members refused.
- **Git over HTTP's rules** (Ilmarinen, 2026-12-01, reversible): a token is
  `ilm_` + id + `_` + 32 random bytes base64url, its SHA-256 kept and
  compared in constant time; scopes `repo:read` and `repo:write`; anonymous
  gets 401 for private and absent alike, a signed-in user 404 where it
  cannot read and 403 where it cannot push; a forced update needs write;
  `ilmarinend` refuses to start without `https.tls.*`.
- **A reach index that cannot be used never fails a load** (design 4.5):
  the snapshot goes without it, saying why, and the fetch walks.
- **The reachability index's form** (Ilmarinen, 2026-12-03, reversible):
  its own object order naming midx entries, run-length bitmaps checked
  without decoding, each ref tip, one first-parent commit in a hundred and
  annotated tags at tips selected.
- **The admin interface's scope** (Tom, 2026-12-03): public and private
  repositories, pull requests and issues, approximating GitHub's interface,
  after the working cluster.
- **The git server and the forge separated inside Ilmarinen** (Tom,
  2026-12-03), behind ports, before pull requests and issues; how a split
  forge reaches the git server is decided at the split.
- **Laws.** Ilmarinen states its own principles and laws with the stack's
  numbers: fetch and push are equal client work; webhooks and imports are
  loader work; repack and gc are speculative, repack owed progress past a
  bound.
- **Scope of the first release.** Users, organisations, repositories,
  access, SSH keys, tokens, public and private, webhooks on push; SHA-1 and
  SHA-256 repositories; shallow and partial clone. No issues or CI.
- **Transports.** Smart HTTP and SSH through each host's own sshd (Tom,
  2026-12-02). No libssh. TLS always served by `ilmarinend`, behind HAProxy.
- **Authentication.** Own accounts in Dagda, tokens over HTTP Basic, an
  optional Lugh plugin.
- **Git is hand-written.** No libgit2; zlib and SHA-1 with collision
  detection from Dannan.
- **Storage.** Packs as received, split at the node's extent size, an index
  each, one multi-pack index per repository, geometric repack under a
  lease; repositories in K shard spaces, K fixed at `init` (default 16).
- **Honesty of answers.** A ref moved on both sides of a split is
  conflicted: its first candidate under its name, all under
  `refs/ilmarinen/conflicts/`. A name taken twice blocks the loser until an
  administrator renames it.
- **Fetch negotiation** (Tom, 2026-12-01): "ready" only as git's
  ok_to_give_up says.
- **The frontend** in `admin/` on Lugh's toolchain and `@lugh/admin-ui`,
  until the split into a Tir Admin plugin (Open items) moves it to
  `tir-admin-ui`.
- **The stack's name.** The stack on Dannan and Dagda is the Tir stack (Tom,
  2026-12-10, through Dannan). It changes no package, namespace or version.
  The docs that name the stack say so from 0.1.1, since the 0.1.0 gate stands
  only while docs/ beyond install.md is unchanged.
- **Standards.** The stack dialect; "The Forge"; GPLv3; the repository is
  public; Dannan and Dagda at pinned tags.
- **Compaction** (the maintainer, 2026-12-06): at the hook this file is cut
  to the current state and work goes on.

- 2026-12-21, mine: `--template` is written by hand as all of Go's text/template
  with `gh`'s functions, a superset of `gh` where the two differ (whole numbers
  exact, null's fields empty), its regular expressions Boost.Regex's. Why: a
  script written for `gh` must work, and an internal shortcut must not become the
  user's limit. `TODO/2026-12-14-ilm.md`, "`--template`".

## How work is done

- Builds and tests on the build nodes only, cores claimed on the board,
  under nice 19; `CLAUDE.local.md` has the nodes and `build/remote.sh`.
- Tests first, from git's documents or the design, watched failing.
- Gates (Tom, 2026-12-01): a branch, step or patch release gets
  `tools/ci.sh check` and `release`; the full matrix runs once, for a minor
  release. Counts go in `COMPLETED.md`.
- Pins move at a sibling's minor release, or for a fix Ilmarinen needs.
- No test run more than ten times; a flake is made deterministic.
- `tools/ci.sh check` reads `git ls-files`: stage new files first.
- Other projects' sessions are asked, never edited.
