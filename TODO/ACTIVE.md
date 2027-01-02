# Ilmarinen - Active Work

Last updated: 2027-01-02. `COMPLETED.md` is the record; git history has
everything cut from here. The design, with its reasons, is
[`2026-11-29-design.md`](2026-11-29-design.md), agreed by Tom.

The goal (Tom, 2026-12-01): a working cluster of real nodes, the real `git`
cloning, pushing and fetching through any node, any node down. The first
cluster failed and was taken down on 2026-12-27; no node runs Ilmarinen.

## Resume here

**Now (01-02, after compaction read this first).**
- Code: feature/progress-budgets, pushed at 0a886bf, in
  build/wt-merge. Done and accepted by LDC: the refused stage (f07588a,
  35/0); the held offer guard 85d59ab; 00a0e4e; lfs_piece_budget (red
  84dd949, fix 3bb841c, 46/0); part 1, push pieces on
  step_budget(piece_bytes) (red 17ec569 16/1, fix ff568f6 21/0); dc5294d,
  SlowPushTest's two cases fail a piece's spool read (4/0), unchanged
  through step 3; part 2, the commit (red 7b79062 17/1, fix 2edc6af,
  22/0); the index (red 9a3093d, mended e47d5cd, 54/3 for its reasons;
  fix 543940e, 57/0, log leg-543940e; LDC's case mend a0c53cc, accepted
  from its diff, not yet run).
- (c), piece()'s joined loads, LDC's rulings (01-02), three commits, then
  one named run, and the three diffs and its counts to LDC together:
  1. Done, 77a6314 (built by nothing yet): the DataStore port
     (repo/data_store.h, beside ControlStore): PackStore takes DataStore&
     in place of dagda::Context&; DagdaDataStore over the context, made
     by the root (ilmarinend.cpp, data_store beside control_store) and
     the fixtures (SimRepositories::data_stores, PackStoreTest::data(i)).
     A deadline that is not positive is refused with invalid_argument (no
     caller passes one: left() is at least 1 ms, the paces are
     step_budget's; Dagda's Objects refuse it too, context.h:333-340 at
     0.8.6). No behaviour change.
  2. Written, 0a886bf (not yet seen failing): JoinedLoadTest, eight
     cases, in repo_pack_store_test.cpp over HeldReads. The red on a fake DataStore holding each read's completion
     until the test ends it: A asks with 50 ms, B joins with 20 s; step to
     50 ms, end the read timed_out; A told timed_out; a second ask whose
     deadline is B's remaining time; serve it, B has the bytes; exactly
     two asks (fails at "a second ask" without the mend). Guards on the
     same fake: equal ends timed_out, one ask, both told; a waiter later
     than the load's end but already past now, told, not asked again;
     three waiters, two with time left, one new ask with the larger
     remaining time; a caller joining during the second load shares it;
     not_found and unavailable never asked again; stopping never asked
     again; the first caller's executor stopped after A is answered, B
     still served. The partition case over the real adapter only if it
     is forced, not raced.
  3. The mend: each waiter holds {end on _time, its executor, done}; the
     load holds its end. On timed_out, not stopping, under the one lock:
     waiters whose end is later than the load's end and than now go into
     one new load, deadline the largest remaining time rounded up to a
     ms, on the executor of the waiter whose time it takes; the load's new
     end stored in that same locked step. Report, do not mend: whether a
     caller's executor can stop while the node runs (the first load has
     the same weakness for its joiners).
- Next, in order, after (c): the shape of 3 and 4 to LDC before code; 5
  (HttpLfsTest :1381's options.fetch goes with it); 6; steps 4 and 5
  (docs, after measurement, the whole suite once with the platform
  check, the diff from f07588a and the counts to LDC before the merge).
- The index's shape, as LDC agreed (01-02): silent_peer in
  PackStoreOptions, defaulting to Dagda's control_call + metadata_call;
  active_nodes a constructor function with no default (Nodes' members
  are thread-safe and wait on nothing, dannan/context.h, Dannan 0.14.2);
  it all goes at the Dagda 0.9.0 repin with index_offer_budget.
- LDC's rulings on step 3 (01-02), in order of work:
  1. Push pieces on step_budget(piece_bytes); 2. the push commit on
  commit_budget(operations). The index: index_offer_budget with
  silent_peer from store.control_call + metadata_call (pack_options) and
  a constructor-given function returning context.nodes().active().size()
  (Dagda 0.8.6's offer walks every active node, itself included), read as
  the index step begins; not `holders` (1). It goes at the 0.9.0 repin.
  3 and 4, the read budgets: a read moves whole pieces (PackStore::piece
  reads the whole object), so budget by the pieces a range touches at the
  pack's own piece_bytes; and a deadline per read from its issue is no
  progress bound with several out. Shape: Pump's clock (_spent, set back
  by bytes) gets the largest single piece's step among reads out; each
  read's deadline covers all piece bytes out at its issue, its own
  included; push_progress / fetch_progress the least. Reds: two pieces
  out, one floor period apart, served; a small range of a piece past the
  floor gets the piece's time; nothing arriving ends in one step. The
  shape goes to LDC in a few lines before code.
  (c), checked and ruled (LDC 01-02): only piece() needs a mend, only
  for a joiner with more time than the load (pack_store.cpp:383-411
  hands the first reader's deadline to objects().read). A joiner with
  less time is ended by its own Completion's deadline (completion.h:51,
  :69); index() and reach() load on _blocking with no caller's deadline,
  bounded by Dagda's control call, so they are sound. The mend: each
  waiter keeps its end on _time, the load keeps its issued end; on
  timed_out, the waiters whose end is later than the load's are asked
  again in one new load with the largest remaining time (compared with
  the load's end, so each new load ends strictly later); the rest, and
  every other end, as now; nobody asked again while stopping; a reader
  joining between loads finds the new one (the list swapped under the
  one lock). No shared helper. Red: short first read, longer joiner,
  load ends timed_out, store then serves: the joiner has the bytes, the
  first is past its deadline, the store asked exactly twice. Guards: a
  store answering timed_out at once with equal ends is asked once; a
  shorter joiner ends at its own deadline while the load is out. Own
  commit, after 1, 2 and the index, before the merge.
  5 (LFS download on lookup) and 6 (the composition-root case, the docs)
  as planned.
- develop 06354dd, pushed: deleted reads (item 2) merged 01-01 (the whole
  suite at cd10bbe: 1349 passed, 0 failed, 14 DISABLED). Recorded in
  COMPLETED.md.
- In progress: item 3, the progress budgets, on feature/progress-budgets
  off develop 06354dd. The terms are LDC's conditions and rulings under
  Decisions ("Progress budgets replace the fetch and push totals").
  - Red 1, c84ed09: a serving whose reads each arrive within the deadline
    finishes past it in all. It failed for its reason on its own commit
    ("ended after 2 reads: ... past its deadline"), log
    build/logs/leg-c84ed09.log; LDC accepted it.
  - The guard, 123d632: empty answers end at the deadline. It passes, as
    it must before and after (e758f06).
  - The push red, 5896a68 then cd0a701, pieces of 4 bytes and a 200 ms
    step, fails at repo_push_test.cpp:194 (at 9624743 and at c2af169):
    "past its deadline before checking the commands (connectivity),
    writing the pack's pieces having taken 185 ms (the finish took
    201 ms)". Green needs its EXPECT_GT to hold: report the time.
  - The LFS red, HttpLfsTest.ADownloadsLookUpsAreBoundedByTheLookupLimit
    (3911fe1): lookup 1 h, fetch 10 s, 15 s steps, 503 against 404, "the
    object could not be looked up: past the request's deadline". Its other
    side rests on reading git_service.cpp:759 at review.
  - The step-budget cases, bfe2387 (repo/step_budget.h and .cpp, a stub
    returning a flat 2 min): 4 red on their values, 2 passing honestly.
  - The move, c2af169: serve(source, when_room, command, ...), WhenRoom
    and room_always in serve.h, Outbox::gated gone, Pump::issue re-checks
    under its lock; the total deadline as before. Its named cases: 111
    passed, 7 failed, exactly the known reds (log leg-c2af169); LDC
    accepted, the move is done. Condition 5 accepted on reading (Dannan
    0.14.2 server.cpp:424-434, :563-585, listen/stream.cpp:382-400,
    outbox.cpp:134-141).
  - The slow-reader guard, e409cf9:
    ServeDeadlineTest.AReadWaitingForRoomCountsAgainstNoBudget, red for its
    reason (given 100 ms against 1000 at :505, then "past its deadline" at
    :508; log leg-e409cf9). LDC accepted.
  - The outbox case, eca0fec:
    HttpGitServiceTest.AFetchWhoseReadsAreHeldForTheClientArrivesWhole
    (outbox_bytes 1, recut(64), a fresh repository "cut", asserting the
    pack is at least three 64-byte pieces, so at least three reads, since
    spans never cross a piece). With wrote(true)'s release removed by hand
    (local commit 5747b75, deleted, never pushed) it failed on its own
    bound, "never answered", and teardown named the held read; restored it
    passes (logs leg-5747b75, leg-eca0fec). LDC accepted.
  - Logs of all of them are in build/logs/. LDC accepted every red.
  - LDC ruled 01-02 on Push::State::sources (push.cpp:255-275), whose
    local reads ignore their deadline: left as it is, said in comments
    (serve.h's RangeSource, push.cpp's sources()), no test; the stuck local
    disk is its own item below.
  - Next, in order:
    1. Done: the serve mend, 91165ee (pushed). Its named cases: 114
       passed, 6 failed, the known reds (HttpLfsTest, PushTest, StepBudget
       x2, IndexOfferBudget, CommitBudget); all four ServeDeadlineTest
       cases green, red 1 among them (log leg-91165ee). The serve diff was
       sent to LDC 01-02; its verdict is awaited, and the next step does
       not wait on it.
       LDC accepted 91165ee with one mend: the spent time was cut to whole
       milliseconds at each arrival, so empty answers each under 1 ms never
       reached the deadline. Red aa1b891
       (ServeDeadlineTest.EmptyAnswersEachUnderAMillisecondStillEndAtTheDeadline,
       900 us answers, the source gives up at 2000) failed for its reason
       ("still serving after 2000 empty answers", :482; log leg-aa1b891).
       The mend, e7ad57f (pushed): the clock's own duration, no cast. It runs
       with the budgets' next run, not on its own (LDC).
    2. Done: the before measurement, at aa1b891 with a local measurement
       build (stage times to stderr, deleted), one daemon, 4 cores, nice 19,
       Dagda's history (206 refs, 20648 objects, 21498090-byte pack). Push
       5986 ms (5770 ms daemon CPU): checking the pack 4210 ms, the spool
       25, pieces 224, index 9, connectivity 0, the commit 47 ms against
       the 60 s assumed (one node, no peers). Full clone with the index
       ready 2602 ms (350 ms CPU); git alone 2514 ms. The daemon's stop
       took 15125 ms, not looked into. Log bench016; sent to LDC.
       LDC accepted the measurement as the baseline (one node, once each,
       no peers: say so wherever it is quoted); the after measurement uses
       the same repository, script (build/scratch/bench016*.sh), node and
       cores. LDC accepted aa1b891 and e7ad57f, subject to the next run.
    2a. Done: the budget bodies, 794c8b4 (pushed): step_budget by whole
       floors and a remainder (no 128-bit, -Wpedantic), index_offer_budget
       and commit_budget saturating. Leg leg-794c8b4 (serve group and the
       budget cases): 22 passed, 0 failed; the four budget reds green, all
       five ServeDeadlineTest cases green with e7ad57f's mend. Diff sent to
       LDC 01-02; its verdict is awaited.
    2b. Done: LDC's three questions, all answered and accepted 01-02.
       - The time in no stage: the pack scan during the upload (bounded by
         the idle timeout and count limits, as git's) and start_end's
         finish, now a named stage, "finishing the pack's scan".
       - Connectivity is ReceivedPack::check's (index-pack --strict),
         covered; the commands' stage renamed "checking the commands (tips
         and fast-forwards)".
       - The 15125 ms stop is https.drain_grace_ms's 15 s default; docs
         commit b26926a says so (waits the whole grace even when idle).
    2c. Done: Push::finish on step budgets (red: PushTest.
       AFinishWhoseStepsEachFitTheBudgetIsCommittedPastItInAll).
       - af0a215: no total; each step that reads from the store is given
         the step from its ask; local work bounded by counts; Pushed.stage
         is the stage ended in and its time. Its build failed (-Wshadow,
         member `step`; log leg-af0a215 is the build output); fixed
         86d8701 (`each_step`).
       - 86d8701's run (push, rule replication, git service, push command,
         step budget cases): 62 passed, 1 failed, the red, for its next
         reason: "unpack cluster could not store the pack" (pieces as one
         step). Log leg-86d8701.
       - e4e9748 (pushed): the pieces go on EachPiece. Same filter: 63
         passed, 0 failed, the red green at 871 ms against a 200 ms step
         (log leg-e4e9748). LDC ACCEPTED 01-02.
    2d. In progress: no budget charged for the node's own queue (LDC's
       ruling 01-02, under Decisions). Each its own red, shown to LDC.
       - Red 0d69110: PackStoreTest.PiecesWaitingForABlockingThreadSpend
         NoneOfTheirBudget failed for its reason at the `early` assertion,
         "writing a pack's pieces: past its deadline" (a build node, 12
         others passed; log leg-0d69110). LDC accepted its shape; comment
         mended faec2a1 (no spool words, no "LDC's condition").
       - The change, 6031f5d: Completion paced for EachPiece (the
         deadline stands only while a write is out: write_out,
         acknowledged; the plain overload keeps its total). 10a061f moves
         Completion to ilmarinen/repo/completion.h, so the pacing is tested
         on a stepped clock (Dagda's Objects is concrete).
       - Red 72d4348, PacedCompletionTest.AWriteStartedLateIsGivenTheWhole
         Budget, failed for its reason (given 10 ms against 120, :71); its
         two guards passed; red 1 green. 15 passed, 1 failed (log
         leg-72d4348).
       - The fix, 93a2350: write_out returns the whole budget. Pack store,
         completion, push, LFS, git service and rule replication cases: 74
         passed, 1 failed, the known LFS red (log leg-93a2350). LDC
         ACCEPTED 01-02, with one comment to mend in the next commit:
         completion.h above _wait_mutex still names extend(); it should
         name write_out() and acknowledged().
       - write_index from the offer: red 93488bd
         (PackStoreTest.AnIndexWaitingForABlockingThreadSpendsNoneOfItsBudget)
         failed for its reason ("answered while the index waited for the
         blocking thread: ... past its deadline", :371; 16 passed, 1
         failed; log leg-93488bd). Fix aff0bfc: write_index(bytes,
         PackStore::FromOffer{budget}, ...), a paced Completion ("not
         offered in N ms") whose write_out() comes just before the offer;
         push.cpp uses it; maintenance keeps the plain form (LDC agreed on
         the reading of maintenance.cpp:275, :310, :503; no case). 75
         passed, 1 failed, the known LFS red (log leg-aff0bfc). LDC
         ACCEPTED the red and the reading; its guard, 3550a80
         (AnIndexWhoseOfferOutlastsItsBudgetIsAnsweredUnfinished, a HeldOffer
         port double), green.
       - The log line: red ba268f0
         (SlowPushTest.APushThatDoesNotFinishLogsTheStageItEndedIn) failed
         for its reason (the line had no stage, :1181; log leg-ba268f0).
         Fix bfc7a8f: ", in <stage> (N ms)" on git_service.cpp's three
         push lines; the client's report unchanged. At 3550a80,
         SlowPushTest and PackStoreTest: 19 passed, 0 failed (log
         leg-3550a80). Sent to LDC; its verdict is awaited, and step 3
         does not wait on it.
       - mutate_delta's queue (Dagda's answer 01-02) is NOT on this
         branch: its own item after it, a design to LDC first (Decisions).
    3. The rest of the mend, each at its own commit with its red:
       - lfs_piece_budget is derived from the floor;
       - options.fetch and options.push become fetch_progress and the
         step budgets. The branch does not merge before this (LDC): at
         e4e9748 each push step has GitServiceOptions::push's default of
         1 h (git_service.h:127; nothing sets it). A case that the
         service as the composition root builds it hands finish() the
         floor's value. The same commit mends git_service.h:122-127 and
         docs/install.md:259-263 (the fetch's 6 h too): install.md states
         what ends a push, no progress in a step, and no total;
       - the LFS download goes on `lookup`.
    4. docs/: the floor rate, and the statement that counts alone bound
       work without reads.
    5. The after measurement, the whole suite once, LDC before the merge.
    Then, per LDC's order, the C findings, then hand check 3.
- A late commit confirmed rather than reported unconfirmed (LDC, 01-02;
  its own item, after item 3): a short design to LDC before any red, with
  the four answers under Decisions ("Progress budgets replace ...").
- A node whose local disk stops answering (LDC, 01-02; its own item, not
  on feature/progress-budgets): every disk step of a push runs on the
  blocking executor with no deadline, so a disk that never answers holds
  the push and its threads. A question about the whole node (its blocking
  threads, its readiness, what the client is told): a design to LDC before
  any code.
- At the Dagda 0.9.0 repin: the index's interim bound goes; write_index
  uses the asynchronous offer with a deadline inside its stage; measure a
  silent peer's cost and send LDC the figure.
- Waiting on the Dannan 0.16.0 pin, all in the one commit that moves it:
  - Dannan told 01-01: set_idle is on its develop (8ea5ecc4, the agreed
    signature), for 0.16.0; and the clock at join (its TODO/clock-at-join.md):
    the roster carries the agreed drift, a joining node is not ready until a
    majority answers a clock probe, GET /api/v1/dannan/clock gains drift_ms
    and verdict, PUT sets drift_ms. Ilmarinen answered: nothing here reads
    them; admin/test/stand.ts:33-36 fakes the clock answer and is brought to
    0.16.0's shape at the pin. Dannan answered: no field changes or goes
    (offset_bound_ms is the bound judged now, the roster's drift once
    read); added are drift_ms (null before the roster is read) and verdict
    {kind: alone|pending|within|off|no_majority|unchecked, partial,
    members, offsets [{node, offset_ms or null}], why}.
  - The seven admin contract it.fails (admin/test/contract.test.ts) become
    plain cases: whoami, cluster, node, dannan/members, peers, partition and
    clock, from dannan::admin::Common.
  - The API JSON finding (called finding 5 in messages of 12-31; not the
    audit's finding 5, which waits on Dagda 0.9.0): ApiServiceTest.DISABLED_APathNoRouteServesIsAJsonNotFound and
    DISABLED_APathServedUnderAnotherMethodIsAJson405NamingThem are enabled.
    The fix is in ApiService: a Router::fallback that declines what is not
    /api/v1 (a 0.16.0 addition LDC asked Dannan for), answering JSON 404
    not_found and JSON 405 method_not_allowed with Allow; or add_last for
    the 404. Choose at the pin. code_method_not_allowed goes in model.h and
    docs/api.md.
  - The JSON input depth finding (below).
  - Re-enable LfsPacedTest.DISABLED_AStalledPieceWriteEndsTheUploadWithin
    OneBudget and see it pass with its assertions unchanged; if it fails,
    that is a finding, not a retune (LDC 01-01).
  - https.idle_ms goes live: the git service calls Exchange::set_idle
    per request with the snapshot's idle, the PUT's 422 goes, and the
    red that a PUT changes a live route's idle lands in that commit.
    Dannan's signature (01-01, not on develop yet): void
    http::Exchange::set_idle(std::chrono::milliseconds), any thread,
    first thing in the handler; handler_idle unset follows it. The five
    git routes call set_idle(live idle); the LFS upload calls
    set_idle(lfs_store + live idle), as git_service.cpp:959 adds the store.
    0.2.0 is not tagged before this (LDC 01-01).
- Done 01-01, recorded in COMPLETED.md: hand check 4 (4a9d5c3), the
  repo-tests review's 31 findings and LDC's A and B (a0995d2, d029ea8;
  build/audit-5-6/review-repo-tests-{a,b,c}.md), design test 9's retry
  half (469e38d), finding 4 (0c20410: whole suite at e53128c 1310
  passed, 0 failed, 14 DISABLED_).
- Waiting on Tir Admin (no session running; LDC asked to relay 01-01):
  tir-admin-ui 0.1.7's client JSON.stringifies each body (src/lib/api.ts:41),
  so an integer past 2^53 cannot be sent exactly. It bites no setting today
  (the highest bound is 2^36).
- Next, in order (LDC 01-01):
  3. fetch's 6 h and push's 1 h totals (git_service.h:122-127) become
     progress budgets per window or pack chunk, the idle kept, the
     totals removed; docs state the floor rate (window / budget) and,
     until then, that the totals stand. Red first on stepped time.
- At the Dagda 0.9.0 pin (Dagda 01-01, by design, not built):
  - The claims mend: ClaimDebtsFull becomes its own outcome with the
    fresh and kept counts, the bound and the members behind; no
    never-fits refusal remains. The LFS upload answers 503 with
    Retry-After and logs them; red first on the NodeOptions bound
    Dagda names in its red list. No 422.
  - Replication mend (batched presence, pipelined copies,
    batched acknowledgements): re-enable RefillTest.DISABLED_
    AManifestsDataPiecesAreFetchedThroughItsNameList, unchanged.
  - Docs: drop "slow to replicate" for large LFS objects.
  - LDC condition 3: one gate case at 64 GiB and a 16 KiB extent, once
    the store can be given one.
- At the Dagda 0.9.0 pin (Dagda's answer 01-01): PackStore passes the
  deadline it holds into Context::Control::ensure_local(id, deadline) in
  index and reach, and reads given_up when the copy is not held. Then
  PackStoreTest.EveryCallAfterAStop's comment (a6) is rewritten for it.
- Waiting on Dagda: settle(world, bound) in its fixture, after its G8,
  ahead of G12 (then b4 and the T5 sites: the (a) retry loops become
  run-until-condition, the (b) negatives and (c) spreading waits
  settle-then-assert, the comments go); SimStoreOptions::time, in G8
  (then A2's store-level case). Both land with the pin that carries them.
- Then finding 4 (Decisions 01-01), reds first: two nodes read one value, a
  PUT seen on another node on stepped time, a cluster key in a node's file
  refused at start, an out-of-bounds PUT refused; docs: a site's HAProxy
  idle timeout at least https.idle_ms. Then hand check 3. Then plan steps 5
  to 7; finding 4 lands before step 7.
- C (feature/cluster-model, blocks its merge, not develop work now): c1, Dagda
  answered 01-01 (read from its feature/space-references, 0.9.0 untagged):
  DATA can prove absence, Objects::read or ensure_local with
  ReadOptions::settle_absence, gone only when settled, given_up empty,
  claimed false and absent covers every member (compared with membership,
  not with who answered); CONTROL on 0.8.6 cannot, but LDC ruled
  (01-01) that Dagda adds settle_absence to Control::ensure_local in 0.9.0
  (after its G8, two rounds, members away listed), so a CONTROL index or
  pack maps to gone under the same four conditions. Waits on Dagda 0.9.0;
  until then unreachable, and the headers say so; c3 headers say no adapter yet,
  waiting on Dagda 0.9.0's lease contract; c2 observe the second push's
  write with the script in force. develop's docs/api.md has no not_found or
  gone promise (checked 01-01; :99-101 is on cluster-model only).
- Every red and gate log is copied back to build/logs/ on the Mac when its
  run ends (LDC, 12-31), so a node that drops does not take the evidence.
  saturn's api-not-found-red.log and api-405-red.log are to be copied when it
  returns; the neptune rerun (api-reds-neptune.log) already settled them.
- Sent and settled with LDC: jq's bounds ACCEPTED (each with its refusal test); the
  JSON input depth (Dannan's 32) is a finding fixed at the Dannan 0.16.0 pin, with
  its own setting (not jq.max_value_depth) and a red proving parse, use and destroy
  at that depth under ASan; the 64-lock holder is with Dagda (queued after G8) and
  Dannan (after the stop order); the ServeTest skip stays until one names it.
- The 4d hand checks (sent to LDC 12-30, all eight ACCEPTED as read) and LDC's
  order, all after the catch_up run:
  1. await_shards (node/await_shards.cpp:143-144): a failed read is never tried
     again without a notice; on a quiet cluster the node waits for ever. Fix: a
     bounded retry with backoff on the injected clock, discipline 2 (backoff, a
     failure budget, a visible parked state, an operator action). Red first:
     quiet cluster, one failed read, ready on stepped time.
  2. Admin routes: the admin asks /api/v1/whoami (admin/app/api.ts:16) and,
     through tir-admin-ui and admin/test/stand.ts, /cluster, /node, /dannan/*;
     ilmarinend serves none. Fix: one contract test running the admin's client
     against the real API in process, red on the missing routes; then serve
     them, Dannan's (clock, members, partition, peers) through Dannan's port.
     Route list with owners to LDC BEFORE building.
  3. Receive caps are code, no setting: git/pack.h:102-109 (2^20 objects, 4 GiB
     pack, 256 MiB object, depth 50), used by http/git_service.cpp:916, never set
     in tools/ilmarinend.cpp:436-447; also repo/walk.h:120 (2^24),
     repo/fetch_pack.h:74-75. Fix: settings, bounded, defaults far above any real
     repository with reference sizes named (Linux, Chromium); reading streams;
     reds at the cap and one past.
  4. LFS objects uncounted in copy_census.h:19-25: close now (CONTROL indexes
     uncounted are Dagda's G9/H15).
  Finding 4 (settings in Dagda): ruled 01-01 (Decisions). Finding 5 at Dagda 0.9.0.

**The Opus 5.6 audit, 2026-12-29** (Tom's order through LDC). The window is
2026-12-23T21:02Z to 12-28T15:30Z. The findings list is
`build/audit-5-6/findings.md` (not committed: it names hosts); parts 1 and 2
are sent to LDC. No false test count was found; the two forced pushes, to
GitHub and to the forge, were both authorised; the amended count (9b9cb73)
was not loosened. "Do not touch" is lifted, audit fixes first. In order:

1. Done: item 25 (gh reads but one dispatch on LDC's order; CI widened but
   83222b4; 240f0c4 a test moved to the code; version bumps known). LDC
   accepted all. Settled by reading, each pending a red on a mutant: 240f0c4
   is the design's (4.5, catch_up_ms); 9b9cb73 counts all named objects.
2. Done: the eight sanitizer relaxations, each run once with the skip removed
   (feature/skip-evidence, 8ae35c0; logs build/evidence/ on neptune). ASan, two
   cases: over ASan's fixed 64 MiB stack (77775008 and 418001056 bytes in use).
   TSan, five cases: overflow of the fixed 65536-entry shadow stack (caveat:
   ARunThatWouldPassASmallerStack's overflow may come from an earlier thread).
   LDC ACCEPTED the seven jq skips as the tools' limits; jq's bounds ACCEPTED
   with their refusal tests. ServeTest 4096 packs: TSan's 64-locks-per-thread
   CHECK; by reading, Ilmarinen holds at most three (snapshot.cpp:172 :195,
   pack_store.cpp:67 :76 :331-366 :547 :569), so the holder is below us: with
   Dagda and Dannan, the skip stays until one names it.
3. The two mutants, local branch feature/test-mutants (fcbfc04, f3d9085):
   ApiServiceTest.AReadmesRepositoryIsReadInOneLimit and
   MaintenanceTest.PacksHoldingMoreThanAQuarterOfTheNamedObjectsAreBuiltFor
   must go red. Each is now alone on develop, so that each red is its own:
   local branches mutant/caught-up (b853fe6) and mutant/named-objects
   (a0e4580), run by build/mutants.sh. All four branches are deleted once
   their logs are cited.
   Run once each, 12-30, on neptune's warm release build:
   - named-objects: red, as it must be (repo_maintenance_test.cpp:970 and
     :972, 1 against 0).
   - caught-up: GREEN. The mutant survives, a finding:
     AReadmesRepositoryIsReadInOneLimit never makes the caught-up question
     wait, so its bound (catch_up, design 4.5) is not proved by it. A case
     where a silent peer makes the question wait past catch_up is needed,
     red on b853fe6 first. LDC, 12-30, accepted: write that Snapshot case
     (it stays either way, as it states the bound), and run the whole suite
     once on b853fe6, naming any case that already catches it (queued for
     2 cores).
4. A read-only pass over the 284 claim lines of the 5.6 reports (LDC's
   order), output build/audit-5-6/prose-check.md; what does not stand goes
   to LDC.
4a. From the prose pass (LDC, 2026-12-29), after the three tests changed
   after failing (12-27 00:55Z the sub-64 KiB piece, 00:55/01:07Z the shard
   count, 16:27Z warn1's empty list), each settled from the design, test
   first: (i) the daemon's stop order gets a test that fails if the order is
   broken; (ii) the five causes stated as fact (the __int128 warning, 017b764
   finished and empty, one node short for ever, the 64 KiB piece, the 16:27Z
   crash) are proved by a run, or recorded here and in COMPLETED as
   inferred, and a fix one drove gets a red test; (iii) the claims wider than
   the output ("4/4 in every space", "every new test failed on a broken
   tree", "for the right reasons", "both superseded") are corrected where
   they are recorded, with the real figure.
4b. The point of the system as rules (Tom via LDC, 2026-12-29: "At each
   milestone, I need an automated, stated check that makes sure that these
   rules are obeyed"). Rule list R1-R11 sent to LDC 12-29, awaiting its
   review; no case is written before. R1 (Tom, 2026-12-29, over LDC's
   amendment): any node accepts a push whatever the cluster's state, and
   what it accepted is owed to Dagda's copies until it is on them; a push is
   never left on one node. The figures and wording come from Dagda's rules
   doc when it exists (its copies and its owed-and-paid-back short write). R4:
   losing one node loses nothing, and its copies are restored to the full
   count on the rest within a stated bound even if it never returns.
   Accepted by LDC 12-29. Each rule gets named multi-node cases at every landing
   and release, counts in COMPLETED; a rule without one shows as a gap. They
   go in docs/ and in the reinstall plan's gate. Dagda asked through LDC to
   confirm its replicated level and name its node-loss case.
4c. The rules gate's cases. feature/rule-cases is on develop (3761672,
   pushed 12-30): release suite 1257 passed, 0 failed, 10 DISABLED_.
   **feature/ioc-waits is on develop (2db747b, pushed 12-30)**: release
   suite 1258 passed, 0 failed, 10 DISABLED_; check 0. The record is in
   COMPLETED.md; what follows is kept until the ref case turns on. e8c5779
   LastHolder on its TimeSource (wait(within, executor) by a TimeWait; the
   tests move a SteppedTime on one event, no spin); 0bf4d3b the IoC patterns
   ("real-clock wait"; "mutable static" with template arguments; "mutable
   global", column-0 non-const variables; gaps stated in the check's
   comment); 72fd726 the ref case reads each node once at the bound; c084e65
   its failure names the deferred count beside a debug control.
   Red proven on 0928c1d (patterns alone): IocCheck failed only on
   "ilmarinen/node/last_holder.h:58: real-clock wait". The later two
   patterns have no hit in the tree; only their examples prove them.
   Node-away run on c084e65: the pieces case OK; the DISABLED_ ref case red,
   nodes 0, 2, 3, 4 lack main at c3 at 60000 ms; "head offers deferred 0
   (debug records 158, of them Dagda's heads 0)". In LDC's words: debug
   reaches the sink; that dagda.heads does is by reading (the shared node
   context), not by a line seen. Dagda's own G9 case decides between (a)
   accepted but current() stale, (b) no acceptance, skipped silently, (c) no
   head owed; nothing more is spent on it here (LDC, Dagda).
   **Gate on c084e65 (neptune): check 0 (350 header blocks, 349 formatted);
   release 139, a SIGSEGV in
   MaintenanceStopTest.ARunAskedForAfterAStopIsAnsweredAndCallsNothing
   (repo_maintenance_test.cpp:834)**, after the five cases before it passed.
   One ASan run of MaintenanceStopTest.* (build/asan-maint.sh, built in
   build-ci/asan on the node) reproduced it on the first run: a
   heap-use-after-free. The fixture's `pool` is destroyed
   (~MaintenanceStopTest, :680) while the base fixture's store still holds
   a queued lease join (Dagda heads worker) that owns the MaintenanceRun.
   When that job ends, ~MaintenanceRun drops its halt TimeWait, whose
   steady_timer (made on the pool's strand, time_wait.cpp:59) is destroyed
   against the pool's freed timer service. A fixture wiring fault against
   the lifecycle rule. The root's order is right (store stopped, which runs
   out the heads queue, before the pool is joined and reset,
   ilmarinend.cpp:382-399). None of the trace's frames is in the branch's
   diff: shown by reading, not by a run on the base. LDC accepted it and
   ruled the order structural (see Decisions). The fix is b5505d6:
   - SimRepositories and PackStoreTest now declare a keep list
     (`outliving`, through outlive_stores()) and `blocking` before the
     nodes. Their destructors stop the packs (and the repositories), stop
     each node (which closes its store), then join the pool.
   - MaintenanceStopTest's pool, the Stepped contexts, LfsStoreTest's
     `finishing` and PackStoreTest's `one` and `asking` are now kept.
   - MaintenanceStopTest has a TearDown that stops, releases and joins
     whatever case it follows.
   Green: one ASan run of MaintenanceStopTest.*:PackStoreTest.*:LfsStoreTest.*,
   24 passed (the red was the run above); then check 0 and release 1258
   passed on neptune. The DISABLED_ ref case stays red as before (nodes 0,
   2, 3, 4 lack main at c3; deferred 0, debug records 159).
   The sim clocks' real-timer poll (sent to LDC) is the 0.14.2 pin's:
   Dannan fixed it in 0.15.0 (WorldClock's wake_at). It goes at the pin
   move (step 4's checklist).
   Gate script: build/gate-wt.sh <worktree> <host> <jobs> (syncs without
   .git, stages the tree in the node's copy so check lists this branch).
   The DISABLED_ cases and why: R1a's cut-off and restart cases wait on
   Dagda 0.9.0's bounded Control::offer (0.8.6 asks each peer in turn, 4 x
   330 s; at the pin the push passes offer(ids, deadline) what is left less
   a margin). The ref case waits on Dagda G9 (0.9.0): a failed head offer is
   dropped, owed by nobody, and Repositories::ref (heads().lookup with no
   `at`) reads Space::current(), which an accepted offer does not refresh.
   R1b, R4a, R4b wait on G3/G7; the 60 s bound is provisional. Still owed:
   the CopyCount.owed second case at 0.9.0 (repo_pack_store_test.cpp:496).
   After the pin the four `After`s in ServiceDrain, CountersLog, RefusalsLog
   and CaughtUpGate become Dannan's contract::Schedule. Dannan 12-30: json
   max_depth is a ParseOptions option, default 32, landed on Dannan's
   develop (a96152e6, in 0.16.0); a document nested deeper is refused with
   "nesting deeper than N". `ilm --jq` and REST
   bodies that need more pass jq's own figure (to be read).
   The forge's history, kept for the reinstall plan: it ran 0.1.3 (620282c)
   on Dagda 0.7.0, whose Control::offer reached only the nodes present and
   owed the rest nothing. 0.8.6 has three owed-copy faults fixed only in
   0.9.0: (a) a node whose store was still opening is owed nothing; (b) debts
   to a member Dannan forgot (30 days) are dropped; (c) a CONTROL debt is
   forgotten when a peer is silent. (a) stays inferred until the restart
   case runs at 0.9.0. The reinstall runs on Dagda 0.9.0, never 0.8.6. R1b,
   R4a, R4b stay DISABLED_ on Dagda G3/G7; the 60 s bound is provisional.
   Dagda 0.8.6's sources are in build/dagda-0.8.6 for reading.
   The first reading, 12-29, of LDC's three questions:
   - Standing refusals (413, 403, 507, 400) leave a set member's copy owed
     by nobody; at `persisted` the untried members are still owed.
   - The forge ran with owed copies on and the node-local key present.
   - The index offer records CONTROL debts when it falls short. Ilmarinen
     does not offer an index when the push's deadline ends between the put
     and the offer (pack_store.cpp:292-294). The heads keep the owed head
     in memory only, and queue_owed drops the oldest claims past its cap
     (dagda space.cpp:1027-1032).
   TSan skip evidence is in (build/evidence on the node): the five CliJq
   cases SEGV inside TSan's own runtime on deep stacks, ServeTest hits
   TSan's 64-lock detector limit, then the 1 h bound; the larger-stack trial
   is still to run, then ASan, then the mutants.
4d. Then the whole-code review of the 5.6 window (Tom via LDC 12-29: no
   sabotage, idiocy or bullshit left), read only, findings before fixes:
   881 commits, 281 code files (build/audit-5-6/window-files.txt,
   window-commits.txt). Before the reinstall plan. The six reviews
   are written (build/audit-5-6/review-{core,web,node,repo,cli}.md, and
   the repo tests in review-repo-tests-{a,b,c}.md, 01-01). The IoC check's missing timer pattern is mended (2a8b08b,
   feature/rule-cases); the real-clock wait in node/last_holder.h:58 and the
   missing statics and globals patterns are mended on feature/ioc-waits (4c).
   No other real-clock wait, mutable static or singleton found by name. Each left files unread (listed in its review),
   and files on unmerged branches (feature/cluster-model, feature/plugin-api)
   were not in the tree read. Serious ones to check by hand: receive caps
   fixed in code (pack.h:102-109); admin screens call routes ilmarinend does
   not serve, tested only against a stand-in (admin/test/stand.ts); node
   settings read per node, not from Dagda (stack rule 2); LFS 64 GiB cap;
   await_shards never retries a failed read; the IoC check misses timers,
   statics, singletons; copy_census.h:19-22 calls CONTROL uncountable;
   Dannan json.cpp:26 Boost's 32-level nesting default (Dannan's, to tell
   it); jq recursion with no stack check. Then all go to LDC, before any
   fix.
5. Draft 3 of the plan redone from scratch; LDC reviews.
6. What Ilmarinen needs of Dannan 0.16.0 and Dagda 0.9.0, sent to them; each
   DISABLED_ case back on as its dependency lands.
7. A reinstall plan for the four forge nodes (fresh install, the mirror
   seeded from GitHub and the forge-only bundles, load order, step (g)'s
   conditions), to LDC. No install, tag or version change without Tom's
   fresh yes; Manannan restores the name, certificate and route only then.

Builds come after Forest Quest, Dannan and Dagda in the queue.

**Reporting rule** (LDC, 2026-12-29, from the audit): no report goes out
before the tool result it describes is back; a cause read from code is said
to be read, not stated as seen; "every" and "all" only where the output
counts every one.

**State, 2026-12-28.** Tom: "It is a complete failure. All code was stored on
one node, nothing was replicated, state was mismanaged." The live nodes and the
build nodes hold nothing of Ilmarinen any more (LDC's record). No release, no
install and no code is in hand.

**Tom's order** (2026-12-28): "Plan to recover any reusable code, and to
complete the project with Dannan and Dagda as they will be after the rewrite.
Talk to their agents." No code until he says so.

**The plan** is [`2026-12-28-recovery-and-completion.md`](2026-12-28-recovery-and-completion.md),
draft 3. Tom's word to start is **not yet** (2026-12-28): no step begins. Draft 2 was checked claim by claim against this
repository, Dannan's `develop` (5630502f) and Dagda's (d8002804, with its guide
and version 10 header), at his order: "Iterate on the plan until you are SURE
it is valid." The 36 findings are in this file's history at 340aabf, and what
changed is at the plan's head. It was all by reading; nothing was built or run.
Two things it leaves open as work, not as claims: whether each mend of the live
line is on `develop` (step 0), and the limits not yet judged (step 0's
inventory). Its Dagda and Dannan sections move as those projects do; they are
read again before step 1 is sent.

**The cause, in one paragraph.** Accepting a write on one node and copying it
later is the design and stays. On the live nodes (Dagda 0.7.0) the copying was
tried once: a pack index was offered to the nodes present and a shortfall
dropped (`repo/pack_store.cpp`, `write_index`); a node away, unknown or joined
later was owed nothing; we registered no reachability, so repair had nothing to
check; the fourth node was called ready on its refs alone; the census left
indexes out. The mend of 2026-12-06 never reached the live line, which had
parted from `develop`.

**Next, in order, each on Tom's word:**

1. Tom reads draft 3 and gives the word to start. Nothing starts before it.
2. Step 0: `feature/spool-sweep` merged into `develop`; the live line's mends read; the
   tests of rewritten parts listed; the inventory; the archive.
3. Step 1: needs, sizing figures and red cases to Dannan and Dagda, with the
   plan's section 3 for their check.
4. Step 2, on `develop` and today's pins: the three finished branches, the pack
   bounds' steps 1 to 3, the limits that are settings, SSH, the live line's
   mends, the IoC breaches.
5. Step 3, on `feature/cluster-model`: the ports, the index move, every value
   naming what it keeps alive, the copy figure.
6. Step 4, the pin move, waits for Dannan 0.16.0 and Dagda 0.9.0; then
   collection, the proof on real nodes, the rest of the git server, the forge.
   The pin moves to the tagged Dannan 0.16.0 only, never to a develop
   commit (LDC, 12-30). Dannan develop at 106bacc7 has a heap fault in Node
   stop: a roster driver's task can outlive ~Node. The fix is a written stop
   order that blocks the tag. Until then, a crash in a test that destroys a
   Dannan Node while its io runs on another thread is that fault. It is
   recorded as such and not masked.
   Pin move checklist item (Dannan, through LDC): Dannan 0.15.0's WorldClock
   overrides wake_at, so a TimeWait on the world's time no longer polls a
   real timer. At the move, SilentPeersHoldAStopNoLongerThanItsBound should
   drop from about 11 s of real time; measure it once.

**Who waits on what.**

- Tom: the word to start (steps 0 to 3 recommended); a second disk for the
  archive's bundles (step 0); the classes at founding (step 4); the soak, the
  next cluster, and mirroring until Dagda's 48-byte ids are in (step 6).
  Answered 2026-12-28: the five branches below pushed; tags 0.1.2 and 0.1.3
  left as a withdrawn line; bundles for the archive and the `forge` remote
  dropped, both in step 0.
- Dannan and Dagda: our needs, figures and red cases, sent on Tom's word.
- We wait on Dagda 0.9.0 for copies for a cluster small at the write, repair of
  what nothing names, a joiner's CONTROL, one lane a peer, a node's own figure
  and the configured count, the mend of a copy owed under a claim, and
  collection. On Dannan 0.16.0 for its steps 1 to 9; its step 2 is stopped by a
  failing test whose cause is not known. Dagda's gate needs Dannan's step 9. No
  dates. None of it is filled here.
- Dagda's minor after 0.9.0 makes object ids 48 bytes: a migration of any
  cluster founded on 0.9.0 (plan, section 3).
- In no document, to be asked of Dannan: a bound on a node's stop, a mend of
  `try_acquire()`, two dial-out members needing a reachable third.

**Where things are.** `develop` a41c371 (both remotes; 1255 passed, 0 failed,
4 disabled). `main` has a local commit ebd3087 that strips the plan files, not
pushed. The live line's last tag is 0.1.3 (620282c), not an ancestor of
`develop`. `feature/cluster-model` is 25 commits ahead of `develop`
(1304 passed, 0 failed, 4 disabled). This file and the dated designs are on
`feature/spool-sweep`, which is `develop`'s line plus the plan's commits (one
file outside `TODO/` differs). 35 worktrees under `build/`; this is
`wt-develop`. `feature/clone-walk`,
`feature/limit-warnings`, `feature/step-deadlines`, `feature/cluster-model` and
this branch are on the GitHub remote whole.

**Below this point** "Open items" and most of "Decisions" predate the
take-down and speak of the live nodes; they are sifted at step 0, not before.
The notes for the pin moves are kept as they were:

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

## Open items

- **An unfinished push shows the client the server's spool path** (read
  at 7b79062, LDC 01-02; not for feature/progress-budgets):
  GitService::Call::answer_unfinished (git_service.cpp:560-573) sends
  "the push failed: " + pushed.why, or a 500 with it, and pushed.why is
  what fail() was given, a spool's own error among them (push.cpp:246;
  MemorySpool says "the spool <path> could not be opened"). The client is
  to be told the push could not be completed on the server, the why kept
  in the log (:592 has it). A pack refused in its pieces is sound: the
  client reads "unpack cluster could not store the pack" (push.cpp:24),
  the path in unstored_why, the log's only. Red: a spool open failing in
  the finish, the answer without the path; and pin the client's exact
  unpack line in PushTest.ASpoolReadFailing..., a test commit of its own.
  LDC's additions: the client keeps our own helpful sentences (out of
  time, the cluster not reachable, no majority); only a caught
  exception's or the spool's text becomes "could not be completed on the
  server", decided where the reason is made (as unpack_error and
  unstored_why are), never by searching the text for a path. Cover both
  ways out of answer_unfinished (the error band after a keepalive, the
  500 before one), then read the fetch and LFS answers for an
  exception's text in a body, and list what is found here before any
  mend. The unpack line's pin goes in when that test file is next
  touched.

- **reach() binds from the first caller's multis** (LDC 01-02, read at
  17ec569, not for feature/progress-budgets): a joiner onto a running
  reach load that names the right multi-pack index can be told the
  repository does not name it, because the first caller did not. The
  header documents the binding, not that wrong answer. To check: read
  PackStore::reach, write the red if it holds, fix on its own branch.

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
  indexes), which Dagda does not see. **The live run waits on Tom's yes, through LDC.** The
  reader is written on Dagda 0.7.0's own tree code and proven on a throwaway 0.1.3 cluster
  (COMPLETED); the question is with LDC for Tom. The result comes in three groups, since a healthy
  cluster has single-copy ids too: named by a newest commit (in use), by older commits only, by
  none. Then the way to a second copy, which LDC puts to Tom.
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

The plan's section 7, each with its recommendation:

- The word to start, and from which step (2026-12-28: "Nothing yet"; he reads
  draft 2 first). Recommended: steps 0 to 4.
- Tags 0.1.2 and 0.1.3, not on `main`: recommended left as a withdrawn line,
  the next release 0.2.0, on his yes.
- The archive: verified bundles and no tags; nothing deleted on the remote.
- The classes and copies named at founding, which cannot be changed later.
- The soak period before a repository lives on the forge alone, where the
  next cluster is, and whether it has a member that only dials out.

## Decisions

### The outbox case and the move (LDC, 01-02)

No HTTP case reaches the outbox's held path (nothing sets outbox_bytes below
1 MiB, the fixtures' packs are small), so one is added before the mend: it
must need at least three store reads, since only a read asked while a write
is out is held, and it is shown to reach the held path by one hand-made break
of wrote(true), not scripted. The move's re-check (a serving ended while a
read waited issues nothing) is a small change of behaviour inside the move,
accepted as right. Condition 5 (the idle abort reaches wrote(false)) is
accepted on reading, the step resting on Asio's documented close.

### The slow-reader guard's seam (LDC, 01-02)

Outbox::gated calls the source after its wait for room, so the Pump cannot
tell a read's issue from its wait, and counts the reader's wait against the
budget. No test can reach the real Outbox (dannan::http::Exchange is concrete
and made only by Dannan's server), and a case over the HTTP fixture would
rest on the kernel's socket buffer sizes. So repo::serve is given
`when_room`, a function it calls before each read it issues, with no default;
the root passes the outbox's, and callers with no client behind them pass
one that says go at once, in plain sight. Outbox::gated goes. The clock runs
only while at least one issued read is out, from the first issue after none
and again at each arrival; a read waiting for room is not out; each issued
read gets the full budget from its own issue. When `go` returns, the Pump
looks again under its lock: ended meanwhile, it issues nothing, takes the
read off _outstanding and settles; go(false) answers "the client is no
longer reading". Never when_room or the source under the lock. Three commits
(the move alone with the named cases green, the guard red, the mend). With no
total, a client that stops reading is ended by the connection's idle limit
only: that the abort releases the held reads is to be shown by Dannan's lines
before the merge, else a finding. The guard proves the Pump, not the real
outbox; the HTTP case that streams a large pack through it stays and is
named. This replaces "through Outbox::gated" in the earlier ruling.

- **The serving's progress clock** (2027-01-02, LDC). The budget is time
  with a read out since bytes last arrived: it runs only while at least one
  issued read is out, and each read is given the whole budget from its
  issue, so a read waiting for room (a slow client) counts for nothing. On
  an arrival the time is added, a failed read ends with its own reason,
  the total is compared with the budget, and only then do bytes set it back
  to nothing: a read answered with bytes past the budget still ends it.
  With several reads out one arrival restarts the clock for the rest, so a
  read stuck behind them is ended by its source's own deadline, which every
  RangeSource must enforce. The outbox case's read count rests on pieces:
  a span never crosses one, so a pack three pieces long takes three reads.
  Reason: git has no total on a fetch; a slow reader is not a slow store.
- **The progress budgets' reds, as reshaped** (2027-01-02, LDC's rulings).
  Each red is counted from the first commit where it compiled and was seen
  failing for its own reason (e758f06, 9624743, 3911fe1), with no rebase
  and no run at older commits. The push red is a red when the finish is
  not finished, took at least its 200 ms step, and failed past its
  deadline; green needs its EXPECT_GT on the time to hold. If pieces of
  4 bytes ever fit one step, the case is sized from the count of
  sequential store calls, not by tuning a third number. The LFS red
  (lookup 1 h, fetch 10 s) replaces the ruled 503 shape, because a short
  `lookup` ends in the admission first. The guard for the other side (a
  download's lookups end at `lookup`) waits on a per-call seam the fixture
  lacks, so none is built: it rests on reading git_service.cpp:759 at
  review.
- **Progress budgets replace the fetch and push totals** (2027-01-02, LDC's
  conditions on Ilmarinen's plan). The reason: git has no total on a fetch
  or a push, so a total is a cap from our internals (capability principle).
  1. Progress is bytes or objects that arrived, or a push stage that did
     work. A retry, a wake-up or an empty answer does not restart the
     budget; a red shows repeated empty answers still end at the budget.
  2. A push's stages move inside a long stage too: each stage is named
     with what counts as its step (indexing and a large commit included),
     so no stage is one step to the budget.
  3. The values are chosen from what one window legitimately needs on a
     slow node (not 6 h and 1 h, which would hold a dead serving that
     long), sent to LDC with the reasoning and the reds; each is a
     setting with its default and the floor rate in the docs.
  4. A stop and a client that leaves still end the work at once.
  5. The LFS download's lookups (git_service.cpp:759) get the same rule
     and a red, or a sentence on why they need none.
  Push and fetch are measured before and after, once each, on the same
  node and repository.
  LDC's rulings of 2027-01-02 on the values:
  - fetch_progress is 2 min. The floor rate is one constant, 16 MiB in
    2 min; each step's budget is max(2 min, the step's bytes / floor),
    for a fetch range, a push piece, the index and lfs_piece_budget
    (today a flat 2 min) alike. A larger piece never shortens a budget.
  - The serving's budget runs only while a read is out, so a slow reader
    is never cut off (Outbox::gated issues each read when there is room).
    The slow-reader case and the empty-answers case are guards.
  - The commit: 60 s plus 1 ms for each operation. The 60 s is an
    assumption, not measured; it is compared with the commit time in the
    before measurement.
  - Work without reads (the walk, the resolve, inflation, hashing) is
    bounded by counts only (WalkLimits, ReaderLimits), with no deadline.
    docs/ says so beside the floor rate.
  - A commit past its budget is reported "cluster could not confirm the
    update", never refused, so it needs no red.
  - The LFS download's lookups move to `lookup`, with a 503 red.
  - The index offer: Dagda 0.8.6 offers to each active node in turn, with
    no deadline. Until the repin, the index budget is the floor times
    the active node count, plus control_call + metadata_call for one
    silent peer, in one function marked to go at the repin. No release
    goes out on that bound. At the 0.9.0 repin, write_index uses the
    asynchronous offer with a deadline inside the stage's budget, and
    the push goes on once held_by reaches index_holders. Then a silent
    peer's cost is measured and the figure sent to LDC. A case (one peer
    never answers the offer and the push is stored) stays across the
    repin.
  LDC's rulings of 2027-01-02 on the push (accepted at e4e9748):
  - A push has no total. Each step that reads from the store has its own
    budget, local work is bounded by its counts, and Pushed.stage says
    which stage a push ended in and how long it had run. The stage must
    be logged by the service, or it is evidence nobody sees.
  - No budget is charged for the node's own queue. The reason: a wait for
    a blocking thread, or a spool read on local disk, is not the store
    failing to make progress, and a busy node would fail pushes that are
    progressing. With EachPiece, time counts only while a store write is
    out, and an acknowledged write resets it. Each write is given the
    whole budget. write_index's budget, in a push, starts at the offer
    (the FromOffer form); maintenance keeps the plain form, each call's
    deadline bounding its own step.
    The plain overload keeps its total. A thread that never comes is ended
    by the store's stop alone: that is the stuck-disk item. LDC chose this
    over leaving the charge stated (b), and over arming each piece at its
    spool read (the first (a), which still charged the wait).
  - A late commit (mutate_delta's deadline starts at the call and its job
    waits on the node's one "dagda.heads" worker) keeps today's answer,
    that it could not be confirmed, until its own item's design is
    accepted (LDC, 01-02). An ExternalIdentity from the spool's entropy
    was refused: Dagda's `covered` is a high-water mark per origin
    (space.cpp, found->second >= sequence), so a random or out-of-order
    sequence reports an uncommitted push as landed, and a fresh origin
    per push grows every head's clock towards record.cpp's 65536 cap. The
    design answers: which origin and sequence, and why none is `covered`
    without landing (two pushes in flight, a restart, two nodes); how
    many clock entries a repository gathers (to Dagda); where the
    outcomes come from on `covered`; and the alternative of reading the
    refs again after a "late", with where it cannot tell. No timing slot
    or queue-exempt deadline is asked of Dagda now.
- **Reads in Directory honour the deletion marker** (2027-01-01, LDC's
  ruling on Ilmarinen's report). The reason: a record a split brings back
  beside its marker was served and took pushes into a repository its
  owner deleted. Only asking the purge at once shortens the window, and
  stating the window leaves the fault. The rules:
  - resolve (both overloads), repo, repo_at_path, named_repo, repos and
    repos_of find nothing where a marker stands. The marker is read at the
    record's head, within the same deadline.
  - A marker read that cannot happen (no answer, the deadline) fails the
    read with its reason. It never counts as "no marker".
  - A marker that is there but does not decode is a deletion all the same
    (LDC, 01-01, changing the first ruling). The reason: only a deletion
    writes that key, so its presence is the answer. Failing the read would
    let one damaged marker fail its whole page of repos(), and with it
    maintenance and the listing of every repository, for as long as it
    stays. The purge already warns of a damaged marker and stays the one
    place that says so.
  - The marker is read at the head of the record's read, in repo,
    repo_at_path and named_repo as in the listings. Where the id is known
    before the record is read (repo_at_path, named_repo's name, repos_of),
    the marker is read in the same step, so no round is added.
  - The purge keeps an unfiltered read of its own, with the purge as its
    only caller. ARecordBesideItsMarkerIsRemovedWithItsName stays green
    unedited.
  - Listings filter each page at the page's head. `next` comes from the
    list, so a page may be short, or empty and not complete. Callers go on
    past an empty page: the API's two listings, the user removal
    (directory.cpp:459) and maintenance (tools/ilmarinend.cpp:195).
  - To confirm and report: the user removal no longer refuses for a
    brought-back repository, so the purge must still finish once the owner
    is gone. Maintenance skips it, so nothing may depend on maintenance
    reaching a marked repository.
  - The name stays taken until the purge, so create_repo answers a
    conflict meanwhile. This is accepted and said in the comment;
    create_repo is not widened.
  - The cost is one more register read per resolve, which is reported. If
    it shows in the push or fetch path, LDC is told; it is not cached.
  - Not mended here: a node back after the marker's 30 days can bring the
    record back with nothing beside it (docs/install.md says so).

- **A census that stops keeps its count; a 503 is asked again within
  --retry-for** (2027-01-01, Ilmarinen's design, LDC accepted with eight
  points). ilm had no wait of any kind (read: no sleep, retry or
  Retry-After in cli/), so a Pause port is added, bounded on Dannan's
  steady TimeSource. A stop after any page (a failure, a 503 past the
  bound, an answer that is no census page, a next that is no cursor, one
  naming itself or a page already read) prints what was counted, exits 1,
  and gives JSON `stopped` {after, pages, why} (null when it ran to its
  end); a page is read whole before any of it is added; where a next is
  bad the cursor given is the last good one, or null with "start again".
  A 503, the first page's too, is asked again with the same after: the
  wait is the larger of Retry-After (whole seconds, bounded before any
  arithmetic) and a backoff doubling from 1 s, the backoff alone capped
  by the time left; a Retry-After past the time left stops at once,
  saying what it asked and that --retry-for can be raised. --retry-for,
  default 120 s (twice the page's 60 s), minimum 1 s, maximum 24 h: no
  ask starts after it from the page's first 503; an ask begun inside it
  may run its own 10 minutes (Forge::Ask's deadline), so the help says
  about. Per page, afresh at the next page's first 503. Each wait prints
  one line on the error stream (page, cursor, seconds, time left), none
  on stdout. --after <cursor> resumes (the operator action of discipline
  2); a resumed census gives JSON `from`, `complete` false, the summary
  "counted from <cursor>", and exit 0 when its part ran clean. Any status
  but 503, or no answer, stops at once. Law 2, discipline 2 (backoff, a
  budget, a visible parked state, an operator action), discipline 5 (at
  least one ask again whatever the setting). docs/api.md says what ilm
  does. Reason: the operator keeps what was counted and can take it up.

- **A census page the node could not finish is 503, asked again with the
  same after** (2027-01-01): not a 200 body with finished false, because
  the page's cursor is still good and nothing in it was counted. A bad
  cursor and a census `refused` are 422. A head that moves between pages
  is said in ilm's summary and does not fail the check: each page reads
  its own head, as Tom ruled. ilm checks each `next` with the forge's own
  parse_census_cursor before it goes into a path. The cursor stands in
  repo/census_cursor.h, which needs only Dagda's object id, so nothing
  of its bound or form is copied.
- **The copy census pages by cursor** (Tom, 2027-01-01, on LDC's 4096-window
  ruling): one window per request, each its own limit, `next` until
  complete, since one answer of a whole census would have no bound on its
  size or time. **Each page reads its own head** (Tom, same day): a page
  never fails because history moved on; a repeat or a miss across pages,
  when sources change between them, is stated in the docs.

- 01-01 (LDC, on the example node file and https.idle_ms): (1) the
  refusal at start stands; it names the key, the file and the PUT, and
  the upgrade notes go in install.md's "Upgrading" and CHANGELOG 0.2.0
  (debian/changelog is generated by tools/build-deb.sh). (2) init does
  not seed the cluster's settings from a node file: nodes' old values
  may differ, and agreeing is what the six are for. (3) A setting stored
  and listed that changes nothing is a false answer and a capability
  lost (before slice 4 idle was set per node): until the Dannan 0.16.0
  pin a PUT of https.idle_ms is 422 naming why ("held at 120000 until
  the git routes take a live idle") and the value in force, and GET lists
  the value in force; docs and openapi.json say so, LB timeouts at least
  120 s. 0.2.0 is not tagged before that pin (LDC's, not Tom's); at the
  pin set_idle applies the snapshot per request, the 422 goes, and the
  red that a PUT changes a live route's idle lands in that commit. Not
  routes registered after the first read: it changes ee09fd1's start
  order for a gap the pin closes.
- 01-01 (LDC asked, mine): the settings screen keeps its text path for
  digits past 2^53 and does not judge bounds itself, because the
  service's 422 reaches the operator verbatim (Messages shows the error's
  message; the admin test pins the exact text). Every numeric setting's
  upper bound is at most 2^36, so no settable value takes that path.
- 01-01 (mine, LDC accepted): the settings section is at ilmarinen:admin,
  because the routes are an administrator's alone. The 7 contract it.fails
  are honest waits on the Dannan 0.16.0 pin (LDC accepted).
- 01-01 (LDC, then Dagda): a commit the store can never take must not
  answer 503 "try again", since a retry never succeeds and git-lfs
  retries for ever; 503 is only for a transient fault. Dagda answered
  that after 0.9.0 no never-fits refusal remains (one small owed-claims
  record per commit), so the LFS upload answers 503 with Retry-After and
  logs the store's counts; no 422 (413 is taken by lfs.max_object_bytes,
  git_service.cpp:974). Had one remained, it would be its own outcome and
  a 422 red would land first at the pin.
- 01-01 (LDC): each red is built and run at its own commit and seen
  failing for its reason before its fix counts; both logs kept.
- 01-01 (LDC, on slice 7's first run):
  - One census's 4096-object bound is a cap a user meets. The census
    pages in windows of 4096 from a cursor until complete, with a deadline
    per window and no total cap. Red first: a repository of 8194 objects
    censused complete with default limits. Queued after slice 8.
  - An LFS download gets a budget per window, restarted at each window
    sent, not one CallLimit over the whole object (git_service.cpp:759).
    The client's side is bounded by https.idle_ms at the Dannan 0.16.0
    pin. Red first on stepped time: a slow reader that keeps taking
    windows is never cut off; a stalled one is cut after one window's
    budget. In slice 7, with the LfsStore test's windowed read. Until the
    pin, the docs name the bound as it stands.
  - The refill case: a run that makes no progress fails it, naming the
    pieces; no count of runs (the refill has no per-run capacity). It is
    DISABLED_ until Dagda answers on its sim's replication rate.
  - The paced stall case is DISABLED_ with its cause until the Dannan
    pin, then re-enabled unchanged. Nothing merges carrying a red.
  - lfs_read_budget is a GitServiceOptions field for wiring and tests,
    not an operator setting; its default's reason is in its comment.
  - Fetch and push totals: as above (Resume here), after slice 8.
  Reason: capability parity (no cap from our internals), and "bound
  progress, not the total".
- 01-01 (Tom, asked): a manifest-form LFS object's data pieces are named
  by its AddLfsObject, beside the entry's value, so the one commit claims
  every piece (DATA and brought) as the inline form does. The copy census,
  refill and purge read the manifest's name pieces from the store, under
  the reader's bounds. Reason: as designed, the data pieces were named
  only inside the name-list pieces, which the commit's claims, census,
  refill and purge do not read, so the collector could take them.
  The alternative, a claim by Dagda that follows references, waits on
  Dagda.

- ClusterSettings and the shard wait share one watch (node/directory_watch.h,
  2027-01-01): the design's "follows AwaitShards" would otherwise copy 190
  lines of watch, retry and barrier; AwaitShards keeps its interface and its
  tests guard the split.

- 01-01 (LDC): the LFS piece cap is mended by an added manifest form for
  objects past 8192 pieces. The inline form and its bytes are kept, and
  the reader takes both; a version-1 entry reads back unchanged. Why:
  Tom's "Old data needs to work and be safe. New data needs to be safe.",
  and a cluster setting's bounds must not depend on a node's extent.
- 01-01 (Dagda): one extent size per cluster, enforced by Dagda (a node
  whose extent differs from the members' refuses to open its store; red
  first, in Dagda's queue). Ilmarinen builds nothing for it; cutting
  pieces at store.extent_size is right on one extent size. Why: the
  extent is the largest object any node must hold, read or repair, and
  reads are sized by the reader's own extent.
- 01-01 (LDC, on the cluster-settings design 9d21a27): (1) idle_ms: ask
  Dannan for a per-exchange idle in 0.16.0. Tom's "live, no restart" is
  met at the reinstall, which waits for 0.16.0, so Tom is asked only if
  Dannan cannot. (2) The LFS route takes the hard bound (64 GiB), and the
  handler refuses 413 past the current value, on Content-Length or the
  counted chunked body, with a red for each. (3) A cluster setting's
  validity never depends on the node that answers the PUT. The cause of
  the piece cap is fixed in this work, so every node serves any value
  within the setting's stated bounds. The PUT's bounds are the setting's
  alone.
- 01-01 (LDC): b7's second half is covered by
  LfsStoreTest.AnUploadIsStoredCommittedAndReadFromAnotherNode, so there
  is no second copy. Design test 9's retry half is written, because "a
  promise without a test is owed".
- 01-01 (Dagda, asked at LDC's word): a caller's deadline on
  Control::ensure_local is in Dagda's contract 9 (0.9.0), not in 0.8.6.
  All present peers are asked at once, the wait is the caller's
  deadline, and the answer names who was asked and who was given up on.
  Context will not offer pull_within. The bare ensure_local(id) is
  deprecated. Why it waits: nothing changes here before the 0.9.0 pin.
- 01-01 (LDC): b9's mend closes run and reach_over in one commit
  (07cbb98). Why: the fault is one helper, the reds prove that helper,
  and reach_over only comes to use it.
- 01-01 (LDC, with Dagda's answer): b4 and the T5 real-time loops wait on
  Dagda's fixture, not converted here. Why: Dagda 0.8.6's sim nodes run
  their threads in real time and report no end of their work
  (sim_nodes.h's run_paced comment), so nothing here can prove a negative
  or a spread without waiting; converting the retry loops now would touch
  the same lines twice for no gain in proof. Until then each fixed-time
  negative and spreading wait says so at its site (a6cb320). Dagda's shape:
  test::SimStore::settle(world, bound), an idle report (no Dagda work
  queued or running on any node and nothing due now), evidence not a
  bool; straight after its G8, ahead of G12.
- 01-01 (LDC): a file outside a check is said where the check is made:
  the CMake template version.h.in is left out of clang-format, which
  breaks its @VAR@ substitutions (tools/ci.sh, b55cd23).

- 01-01 (Tom, via Dannan): from Dannan 0.16.0 a node refuses to join or
  restart unless its UTC clock is within the cluster's drift (2 s by
  default) of a majority of the agreed roster. Every machine Ilmarinen
  runs on needs a synchronised clock, and the install and restart steps
  (plan step 7 and the package's) check it before starting a node: the
  check and its wording land with the 0.16.0 pin, once Dannan sends the
  refusal's evidence and the setting's key. Read 01-01: the first
  cluster's three nodes are synchronised (systemd-timesyncd).
- 01-01 (LDC, superseding the same day's timer-hold ruling): the census's
  deadline is one clock by construction. It takes no timer port; it waits
  with Dannan's TimeWait (cancellable, at 0.14.2) on the pack store's time,
  which its CallLimit reads, and cancels the wait when it ends. Why: one
  deadline on two clocks let a stage read follow an ended census, and a
  check that two ports agree is weaker than one port. The stage `ended`
  guards stay as discipline, and no red is owed for the two-clock case,
  which cannot be built.
- 01-01 (LDC): a listing page incomplete with no next is refused in
  page_of, tested as pure logic; Repositories stays concrete, no scripted
  lister. Why: one place covers refs, packs and LFS, and the real listing
  cannot be driven there on the simulated store.
- 01-01 (LDC): the 31 repo-tests findings are all accepted. Order: A, the
  production faults on develop (b1 census late answers, b2 page with no
  next), reds to LDC before mends; B, develop's test findings in one batch;
  C, feature/cluster-model's findings block that branch's merge. Why: a
  fault in what ships comes before a loose test, and a branch merges only
  with real adapters tested.
- 01-01 (Tom, by the question tool through LDC, confirmed here): finding 4.
  Six settings go cluster-wide in the directory's settings/<name>:
  lfs.max_object_bytes, ls_refs.max_prefixes, https.public_url,
  https.idle_ms, maintenance.index.max_unnamed_packs and
  maintenance.index.growth_divisor; the rest stay per node. Live, no
  restart: each node holds a snapshot refreshed by Heads::watch. It lands
  before plan step 7's reinstall. Why: stack rule 2 (configuration lives in
  Dagda), and these six are ones nodes must agree on.
- 12-31 (LDC): the API JSON finding waits for the Dannan 0.16.0 pin. A fallback in
  Ilmarinen today would have to copy the core's own 404 and 405 (rule 3), and a
  catch-all route would turn a 405 into a 404 and take git paths such as
  /api/v1/info/refs. The 405 is in scope: the client relies on every API path
  answering JSON. Its code is method_not_allowed, to match not_found.
- 12-31 (LDC): a red or gate counts only once its log can be read. Each log
  opens with the host and the commit, and is copied back to the Mac when the
  run ends.

- 2026-12-31 (Tom, asked here): feature/spool-sweep's history from
  7f0be1c to its tip is rewritten so no commit names the code-query tool,
  and force-pushed; no other branch and no tag held a mention. Each new
  commit differs from its old one only by the replacement, and the tip's tree
  is the same. Old to new: 7f0be1c 9c02a9e, 8cc718a e74ccc9, 4734596 0d21d94,
  cb34c47 7d288cc, b375c50 3eba880, f69e5e7 85e5744, 42308e6 972eef5,
  cd308c0 993d971, 2e4819c cf42779, fb9aabe b1e9440, c92f0a2 1793f38,
  0a48532 9ad3eda. All are plan commits: no gate ran on any of them, and
  develop c1d1016 and every gated commit are unchanged. Reason: Tom's order
  that no repository but the tool's own names it.
- 2026-12-30 (Tom, via LDC): never prefer a build node; take any free
  one and build cold. Reason: a session waiting for its warm node idles
  work while other cores sit free.
- 2026-12-30 (Tom, via LDC): no tracked file names the stack's code-map
  tool; notes about it live in an ignored file under build/. Pushed
  history is left alone.
- 2026-12-30 (LDC): a test fixture follows the lifecycle rule structurally.
  Whatever owns the stores also owns, declared before them, every pool and
  context the stores post to, so destruction runs store stop, join, pool.
  An explicit stop in TearDown is kept as well, as the root does, so a case
  that forgets cannot break it. Why: the maintenance-stop use-after-free, a
  pool destroyed under a store that still held a run.
- 2026-12-30 (Ilmarinen, within LDC's ruling "use Dannan's timer port"):
  the pack store's completion waits by Dannan's contract::TimeWait on the
  TimeSource it is already given, not by contract::Schedule. One clock, no
  new port or root wiring, and its SteppedTime tests need no Schedule of
  their own; repo/maintenance.cpp already uses it. On Dannan 0.14.2 the
  simulated wait is still one real timer for the remainder; from 0.15's
  WorldClock it runs on world time. Accepted by LDC 12-30; the After
  aliases become contract::Schedule in one commit at the 0.16 pin.
- 2026-12-30 (LDC): R3's node-away case is split. The pieces, the index and
  serving run in the gate. The ref check is two checks: (a) the commit is
  on the shard's holders, R of them, by spreading, within the bound, never
  on every node; this is DISABLED_ ("a shard commit reaches the shard's
  holders only by converge; asked of Dagda, G9") and is a gate gap. (b) Every
  node answers the ref rightly when asked, with no converge, a node holding
  none fetching from a holder. Landing on develop follows once the suite is
  green but for DISABLED_.
- 2026-12-30 (LDC): LastHolder's real-clock wait is mended on
  feature/ioc-waits, red first: an IoC "real-clock wait" pattern, LastHolder
  measured on its TimeSource, and a mutable-statics pattern with its examples
  and a test that it ignores const and constexpr.
- 2026-12-30 (LDC): no spin in a test, even a bounded one: waiting on a
  count by polling is the race shape forbidden. A test waits on one event (a
  fake that signals a latch or promise). The statics pattern's gaps are
  written into the check's comment; the namespace-scope case is added where
  it can be without false hits, otherwise left to the code review, stated.
- 2026-12-30 (LDC): a rule case that asks whether something spread neither
  polls nor watches: the world runs to the rule's stated bound with no reads,
  then each node is read once. A read can start Dagda's repair on demand and
  hide the fault; a watch fires on accept while current() is still stale.
  As Dagda's own G9 case does. The ref case's mend is Dagda's (G9, 0.9.0),
  never worked round in Ilmarinen.
- 2026-12-29 (Tom, asked whether a push should wait for Dagda's replicated
  level): "No, the forge one node failure was because the replication never
  happened. The node must accept pushes regardless of current cluster
  state." Design 4.4 stands; LDC's R1 amendment ("acknowledged only once on
  a majority") and its order to write pieces at `replicated` are withdrawn.
  The rule is that the copy is owed and is made; R1a tests that. Same
  ruling as 12-27 below, which I should have read before asking.

- 2026-12-28 (Tom): Ilmarinen is to be a full forge (issues, pull requests,
  reviews), not only a git server with accounts. Planned as a phase after the
  storage gates pass.
- 2026-12-28 (Tom): `main`'s local commit ebd3087 (the plan files stripped) is
  held, not pushed, until `main` and `develop` are one line.
- 2026-12-28 (Tom): the plan and this file are committed and pushed on
  `feature/spool-sweep`.

- 2026-12-28 (Tom): the forge is planned again from what can be recovered, on
  Dannan and Dagda as they will be after the cluster model; no code until his
  word. Reason: the first cluster kept writes on one node.
- 2026-12-27 (Tom, through LDC): the live cluster is taken down and nothing of
  Ilmarinen stays on any node; Dannan and Dagda "finish their releases",
  forge-only items dropped from them. "The live cluster's move" in
  `2026-12-26-cluster-model.md` is void.
- 2026-12-27 (Tom): accepting a write on one node and copying it later is the
  concept and is not a fault; the fault is a copy that is not owed until made.
- 2026-12-28 (Dagda's advice, taken into the plan, Tom to confirm): the shard
  space declares its references and no provider is registered; pack indexes
  become DATA in a class of their own; census and readiness ask `copies()`.

- 2026-12-27: the whole suite under ASan on develop is the hosted job's, no second run on a build
  node: the order for a local run was given when no hosted job ran a sanitizer, and both run the
  same `tools/ci.sh asan`.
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
