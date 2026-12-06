# Ilmarinen - Active Work

Last updated: 2026-12-06. `COMPLETED.md` is the record. The design, with
every design decision and its reason, is
[`2026-11-29-design.md`](2026-11-29-design.md), agreed by Tom.

## The goal: a working cluster

Tom, 2026-12-01: "The focus is getting a working cluster up." Ilmarinen
installed on the three live nodes (live-a, live-b, live-c in
Macha's placeholders; the real names are in `../macha/CLAUDE.local.md`),
behind their HAProxy, the Dagda store on their SSDs, and the real `git`
client able to:

- clone and fetch any repository from any node, over smart HTTP;
- push to any node, the push acknowledged by that node and seen by a
  fetch from another node straight after;
- keep working with any nodes down: no node is special, and the only node
  working accepts every write (Tom, 2026-12-02).

Tests may run on those nodes under a user made for them. SSH, the admin
frontend, webhooks and repack come after (below).

## Resume here

Updated 2026-12-06. At the compaction hook, rationalise this file and carry
on.

**State.** Branch `feature/repo-store` at b0a9f24. All three nodes run
opt-new4 (ilmarinend ccb7b286: e1968aa lazy index build plus 83614ca
progress from `Walk::found()`; release 510 passed, check passed), deployed
2026-12-06 04:08Z, Lir told. site C runs at log level debug
(`/etc/ilmarinen/config.yaml.before-debug` is the original; restore after
the 4b rerun). Clones of 1945 after deploy: site A 1.6 s, site B 0.7 s,
site C 0.6 s. Warm-up through site A: ramdisk 0.4 s; srsRAN_4G and
docker cut at 120.6 s (a `-q` clone sends `no-progress`, so only a faster
walk, the index and then the commit-graph, keeps it alive); their index
builds were running.

**4b on 83aa61db, finished:** site A 118 ok, 2 failed (srsRAN_4G,
docker: the 120 s cut the progress fix addresses), 378 s; site B the
same, 636 s; site C 57 ok, 63 failed, 44426 s
(`build/first-cluster/gh-copy/verify-*.tsv`). site C's control lane to
site A redialled about 22 times a minute during its run; the close
reason is logged only at debug (logger `net`), so it is not yet shown to
be Dannan 0.13's fixed bug.

**P0 (the maintainer through Lir, 2026-12-06; outranks the mission):** all
cryptography on post-quantum algorithms, behind ports, each algorithm an
adapter selected in the composition root; RSA and ECC code kept as
adapters, RSA never selected. Inventory sent to Lir 2026-12-06:
Ilmarinen has no primitives of its own; it uses Dannan's identity (token
SHA-256 at `auth/token.cpp:45`, CSPRNG at :55, constant-time compare at :68;
SSH key fingerprints SHA-256 at `directory/records.cpp:339,362`) and
Dannan's TLS listener (`tools/ilmarinend.cpp:172,197-205`). Dannan's port
design is `../dannan` branch feature/crypto-ports,
`TODO/2026-12-06-crypto-ports.md` (0.15.0: ports in `dannan/crypto/`, one
ports struct from the root with no defaults, `identity::` crypto deprecated
in 0.15.x and removed in 0.16.0, handshake v3 only, so the cluster restarts
onto it together). Dannan agreed the plan below (2026-12-06). Plan: token hashing
to SHA-384 through the hash port with a record version bump; the HTTPS
listener's group X25519MLKEM768 selected in the root; SSH (design 6.3)
with `mlkem768x25519-sha256` and an Ed25519 host key. External classical
cases: the WebPKI ECDSA certificate, OpenSSH host and user keys. Git and
LFS hashes are content addressing and stay.

**Next, in order.**
1. Once the srsRAN_4G and docker index builds are logged: rerun 4b and
   time srsRAN_4G and docker from each site and GitHub; send Lir one
   report for all three sites (site C may fail until Dannan 0.14: say
   so).
2. Dannan's ask (2026-12-06): site C at debug shows control-lane redials
   with no close line, which on 0.13 means a silent close (reconciliation
   retiring, a client stop, or an identity reset). Log once a minute, on
   every node, `budget().stats()` (used, peak, capacity, shed) and
   `Node::client_stats()` (dials, connections_created, retired,
   dial_failures), gate, deploy, and send Dannan the counts: `retired`
   rising with `connections_created` is reconciliation churn (a Dannan
   bug); flat means a reset or stop. Ilmarinen's `/health` lists no
   Dannan readiness checks: wire `node.readiness().checks()` into it.
3. The commit-graph with batched walk commit reads (Lir's order, below),
   fixing in the same step the IoC breaches in `repo/snapshot.cpp` and
   `repo/pack_store.cpp` (clock and timer reads).
4. 4d, the repin to Dannan 0.14.0 and Dagda 0.7.0, removing
   `pieces_in_flight` in that commit.
5. IoC conformance with the git/forge separation (After the cluster).

**IoC audit (2026-12-04, for Lir's table, sent).** Listed under "IoC
conformance" below. Order: fixes after the mission, except breaches in
code a mission step is rewriting, fixed in that step.

**In progress: the large fetch (Lir for Tom, 2026-12-03).** "Remove the
keepalive and fix the real problem. We're not writing a toy." In order:

1. Done (d37858d, d4712a9, 1e60845, 8319ce1, 3e28d56): the keepalive and the
   node cap on pieces loading (with its 120 s per-piece bound) removed; the
   fetch's pack streamed in stored order (design 4.5, "Streamed in stored
   order"), its memory bounded by its spans. Four tests went with the
   removed mechanisms (listed in COMPLETED.md).
2. Done (dcaa811): ObjectReader bounds the distinct pieces its outstanding
   ranges touch (`ReaderLimits::pieces_in_flight`, 2). **A temporary**
   (Lir, 2026-12-03): the same kind of thing as the cap the maintainer
   ordered stripped, held only for Dannan 0.13's reassembly bug (a data-lane
   frame the ledger cannot hold ends the session), which Dannan 0.14.0
   fixes. Removed in the Dannan 0.14 repin commit (4d), not later; that
   commit is recorded here when it lands.
3. Done (d8baa61): git's progress on band 2 unless `no-progress`
   (repo/progress.h). Gate on build-1: release 463 passed, check
   passed.
4. The reachability index (design 4.5). Done (98fe7c0, 623f41d): the
   bitmap and its one coding, the "ILRX" v1 format with its fuzz target,
   ReachView, and ReachBuilder; gate on build-1: release 480
   passed, check passed. Done (gate on build-1: release
   485 passed, check passed): the `<repo>/reach` key (`ReachValue`, `ReachSlot`,
   entry kind 6); the `SetReachIndex` shard operation claiming the index
   CONTROL beside `SetMultiPackIndex`, so one commit names both;
   `Repositories::reach_index`; and `ReachCommand` (repo/reach_command.h),
   the builder fed through an ObjectReader so `serve(stored_ranges)` runs
   it, with its test against the builder fed directly.
   Done (gate on build-4: release 491 passed, check passed): the
   build under the lease `repo/<id>/maint` (repo/maintenance.h, six tests).
   `Maintenance::maintain` takes the lease (scope `ilmarinen`), loads
   fresh, skips when a MIDX names every present pack beside a reach index,
   else writes the MIDX, runs ReachCommand, writes the reach index, checks
   standing and commits both atomically; loads again after its commit, and
   again after release, taking the lease again for a pack that landed
   meanwhile; builds and takings each at most `rounds` (4). A claim `lost`
   to a record this node had not heard is read by what stands: another's
   claim is held elsewhere, a release is asked for again. `after_push`
   queues per node, one run at a time on a strand of the blocking pool, at
   most `waiting` (1024) repositories; GitService calls it when a push's
   commit is done, and ilmarinend makes it (`ilmarinen.maint`). Design 4.5
   amended for the holder's re-checks.
   Done (gate on build-4: release 494 passed, check passed): the
   snapshot loads the reach index at its head (`Snapshot::reach`,
   `reach_why`): `PackStore::reach` reads, parses and binds it to the
   multi-pack index it names, cached within `reach_cache_bytes`; candidates
   in the cluster's order, at most `reach_candidates` (4), each read within
   `reach_load` (10 s); used only when every pack its multi-pack index
   names is present. Three tests in repo_maintenance_test.
   Done (gate on build-4: release 506 passed, check passed): both
   fetch commands answer from the index when it can (repo/reach_select.h,
   `ReachSelect`). Design 4.5 amended: a have without a bitmap also has
   the gap commits' trees read, as git does.
   Deployed 2026-12-03 to all three nodes (ilmarinend 83aa61db, on Dannan
   0.13 and Dagda as installed; Lir: deploy without waiting for 0.7.0).
   Done (gate on build-4: release 509 passed, check passed): the
   lazy build (Lir agreed): a fetch that finds
   `Snapshot::indexes_behind` asks Maintenance (`after_fetch`) for the
   build, so repositories stored before maintenance existed, and a build a
   lost node never finished, are indexed by their next fetch. A build that
   ended short is not repeated for a fetch until a push asks (bounded by
   `waiting`). Three tests in repo_maintenance_test. Next: deploy it, run
   4b and the timings, and tell Lir at each.
   Next: a shallow fetch or another filter walks, with the commit-graph
   answering its commits. Lir (2026-12-03): the walk's commit phase reads
   one generation per round trip (`walk_commits`), a bug to fix in the
   same work: if the commit-graph removes those round trips for every walk
   that still happens (haves the index does not cover, shallow or
   filtered, a repository whose index is still building), say so; any
   walk that still reads a generation per round trip has its reads
   batched. A repository with no commit-graph built yet is such a walk.
   Open, to settle before the incremental build: design 4.5 says an object
   held twice is taken at its oldest place and adding a pack only appends
   positions; the builder follows the multi-pack index, which takes the
   newest copy, and orders afresh at each build. Either the design moves to
   "a build orders afresh" (simple, every bitmap rebuilt) or the builder
   keeps the previous order and appends (git's own MIDX bitmaps do not). "A walk that
   still comes near the idle limit is a bug to fix, not to cover."
5. Gate, deploy (armed reverts, a board note), then measure after: time to
   first byte and total, srsRAN_4G and docker, from each site and GitHub,
   with the commit-graph's effect. Before (the keepalive build), seconds
   to first pack byte / total, `build/first-cluster/gh-copy/
   measure-before.tsv`: srsRAN_4G GitHub 1.6/6.0, site A 436/443,
   site B 271/293, site C failed at 120; docker GitHub 0.9/9.5,
   site A 358/363, site B 218/240, site C failed at 240. Nearly all
   of it is the walk before the first byte. Report to Lir; large
   fetches on site C may fail until Dannan 0.14 (its reassembly fix): say
   so, do not work around it. Then rerun the clone-from-every-site check and
   report when a large clone streams at once from every site.
   Dagda (2026-12-03): a majority commit could be refused for up to
   `dead_after` (30 s) after a brief cut the roster never saw, the healed
   peer set aside; found by Ilmarinen's
   SimStore.AMajorityCommitLandsWithAnyOneNodeCutOffInTurn failing 1 in 10
   on Dagda's hosted CI. Fixed on Dagda's feature/stalled-heal, shipping in
   Dagda 0.7.0, which is the one that moves to Dannan 0.14.0: the repin
   goes to 0.7.0 with Dannan 0.14. Shard spaces are not majority spaces
   (repo/shard.cpp, `spec.majority = false`); directory writes may be.
   node/init.h's opening no longer says a shard commit is majority-acknowledged
   (b2d30b7).
6. Tell Lir the debs' location and architectures as soon as any exist;
   building a release package waits on Tom.

- Items 3 to 11 gated and committed. Item 12 is under way (below).
- No special nodes (Tom, 2026-12-02; design 4.4, 4.5): shards are not
  majority spaces, pieces are written `persisted`, a push is acknowledged
  by the node that took it; a fetch asks a bounded caught-up question
  (`SnapshotLimits::catch_up`, 5 s) and otherwise serves what the node has.
  A refused pack's reason from the store is logged.
- The node's key custody is a sealed systemd credential
  (`ilmarinen-custody`); the unit makes the default DATA directory.

**Item 12, the first cluster.** The nodes, what each serves and Tom's
answers are in `CLAUDE.local.md`, never committed.

1. Done: Ilmarinen installed under `/opt` on all three nodes from a build
   against the pinned Dagda commit, the hardened unit, its own cluster
   port, `https.listen.port` 8443, DATA on each SSD; the two nodes without
   the forwarded port dial out to the one with it, and the cluster forms.
2. Done: HAProxy SNI pass-through on all three, each change behind an armed
   revert, every other service proved answering (by its name, its SNI rule,
   no SNI) before the revert was cancelled; client addresses preserved.
3. Done: `init` on one node (the admin token kept as a gitignored secret on
   the Mac), a user and a repository through the REST API, and the real
   `git`: clone, push to each node, fetch from the others, a node down, a
   restarted node catching up. All passed on the old (majority) binary.
4. Done: the no-special-nodes build (2186d13) on all three nodes and the
   gates rerun: clone, push and fetch across nodes; a node alone accepts a
   push and serves a clone, and the push reaches the others on their
   return. Owed to Dagda 0.6.0 (build against its branch as soon as the
   owed-copies record is on one, not waiting for the tag): a push taken
   alone, that node then down, cloned from another; and the split case.
   What "operational" means, check by check, and the cutover from the
   `/opt` build to the package: `TODO/2026-12-03-operational.md`. The
   package waits only on Dagda 0.6.0's packages in the stack's apt
   repository (Dannan 0.13.1 is there).
5. The cluster's name (Tom, 2026-12-03, with Manannan): a zone delegated
   to Manannan 0.5.0 on the three nodes, the name a multivalue A set, one
   address per site, TTL 60, no AAAA. In 0.5.0 a site whose Manannan node
   is down leaves the set; a health check of Ilmarinen through HAProxy is a
   later Manannan feature (no release named), so item 6 is what covers an
   Ilmarinen down behind a live HAProxy. 0.5.0 has no date. Each node issues
   its own ECDSA certificate by DNS-01 (certbot dns-rfc2136, a TSIG key
   that writes only the challenge name), chain ISRG Root X2, checked for
   nothing RSA. Tom (2026-12-03): all three sites count as public and
   stay in the record set; the name is delegated with site A alone as
   name server, site B added when its 53 is forwarded; site C never
   serves DNS. Waits on Manannan 0.5.0 and inbound 53 at each site, which
   Tom forwards and Ilmarinen then tests from the other sites. Until then
   the nodes serve a temporary CA's certificate.
6. HAProxy fallback (Tom, 2026-12-03, both this and the DNS above): each
   site's HAProxy checks its own Ilmarinen's `/health` and falls back to the
   other sites' Ilmarinen directly (their HTTPS port, never their HAProxy,
   so it cannot loop). Installed on all three sites (2026-12-03), each
   behind an armed revert, and proved on each by taking its own Ilmarinen
   out of rotation: `/health` through :443 answered 200 from a peer.
   Reachable today: site A and site C. No more forwarding is coming
   soon (Tom, 2026-12-03), and none is needed: Dannan needs one reachable
   node (site A), every site's :443 is already public, and each site's
   fallback goes outward; site B stays a backup that is down.
   For now site A is the cluster's only public site (Tom, 2026-12-03):
   site C's router cannot forward 53, so its Manannan cannot serve the
   name there; site B waits on Tom. Port 53 at site A was tested from
   both other sites, UDP and TCP both ways.
7. A one-time copy of every repository of Tom's GitHub account (Tom,
   2026-12-03, through Lir; gh used only to list and mirror-clone his own
   repositories, private ones after the privacy proof, mirrors only under
   `build/`). Copied, then cloned back from each site and compared ref by
   ref. From site A all but two matched; srsRAN_4G and docker failed: a
   large repository's walk and pack sent nothing for longer than Dannan's
   route idle (120 s). From site C (Tom: "It absolutely HAS to be
   accurate from all connected nodes, under normal operation") a large
   fetch filled the node's retained-memory budget (384 MiB), Dannan refused
   inbound reassembly and dropped the control channel, and later fetches
   hung. Both first got stopgaps (a keepalive; a node cap on pieces
   loading); Lir for Tom ordered them removed and the real causes fixed:
   that is "In progress" above. Dannan has the reproduction; its fix ships
   in 0.14.0. Also found, not yet acted on: on site A a SIGSEGV at
   shutdown after the drain timed out.
8. Git LFS over HTTPS (Tom, 2026-12-03, through Lir; design 4.7, 6.5): the
   batch API with the basic adapter, objects stored in Dagda as pack pieces
   and named by an `AddLfsObject` commit, checked on upload by SHA-256 and
   length. Then miach's LFS objects re-copied from GitHub and an LFS clone
   checked from each site. Written; to be gated and installed.
9. Then SSH (design 6.3): the `git` user, AuthorizedKeysCommand to the local
   ilmarinend, a forced command, LFS over SSH. A host-key recommendation
   (Ed25519 only) goes to Tom before any host key changes; Tom's public key
   is asked of him if the directory does not have it.

**Found on the cluster (2026-12-02), waiting on Dagda:** a push taken by a
node alone writes its pieces `persisted`, on that node only, and Dagda never
copies them when its peers return (nothing records the owed copies; repair
covers only a registered ReachabilityProvider's inventory). The ref spreads,
the bytes do not: with that node down, a clone from another fails "the piece
... unavailable". Dagda calls it a hole for every hosted system and takes a
durable record of owed copies, with a per-object copy count, to its
maintainer. Decided (Dagda's maintainer, 2026-12-03): in 0.6.0, a durable
per-node record of the copies a DATA object owes, drained on a peer's return
and by repair, for every hosted system and durability level, and a per-object
copy-count query on Context::Objects. Then prove on the cluster a push taken
alone being read after its node goes down, and the split case. Not to be
built here: a
ReachabilityProvider is the node owner's, one per domain, and its inventory
also drives the collector, so an Ilmarinen-only one would mark every other
hosted system's objects unreferenced (Dagda, 2026-12-02). With its peers up a
push's pieces reach their copies as before. The split case (a conflicted ref) is not yet
proved on the cluster: it stopped on this.

**Waiting on Dagda:** 0.6.0 (caught-up) for this branch to merge and for
the package; then the nodes move from the `/opt` build to the package.

**Tom's order (2026-12-03, through the Lir session):** the stack's single
focus is an operational Ilmarinen on the first cluster; scheduler priority
Dagda, Ilmarinen, Manannan. Corrected the same day into two paths in
parallel: (A) Dagda 0.6.0 with finding 1, owed copies, the copy count and
caught-up only (the lease-bound secret out), for checks
7 to 10; (B) Manannan 0.5.0 with the name work now, no wait on Dagda, for
checks 1 to 5, the acme-test staging proof as soon as its TSIG keys land.
Checks 1 to 6 may pass before Dagda tags. No dates (Tom): a tag is cut
when its gate passes, never scheduled. Build against Dagda's branch the moment it has owed copies and prove
the minority and split cases there. The OpenAPI test does not block
calling the cluster operational.

**4d, the repin: Dannan 0.14.0 and Dagda 0.7.0.** Dagda 0.7.0 is on
Dagda's develop at 4a0fc67 (`find_package(dagda 0.7.0 CONFIG)`, package
libdagda0.7.0), not yet tagged (its release matrix and the maintainer);
no contract change (version 7). Dannan 0.14.0 is on the apt repository
(libdannan0.14, libdannan-dev 0.14.0, amd64 and arm64). Dannan 0.14 charges
data-lane reassembly to `MemoryOwner::bulk_frame`, not `rpc_frame`: a test
of Ilmarinen's may meet it. The repin removes `pieces_in_flight` (above).

**Dannan 0.14.0 is tagged** (2026-12-03, main 3883f9d; Dannan's message):
`find_package(dannan 0.14.0 CONFIG REQUIRED)` or GIT_TAG 0.14.0; Boost
1.92.0 from `dannan-boost1.92-dev` for everything built against Boost;
until the debs are on apt, `tools/ci.sh install-debs 0.14.0`. The repin
still waits on Dagda 0.7.0 (one minor between them). On it: lift
`ReaderLimits::pieces_in_flight`, and `RetainedMemoryStats::release_waits`
counts the times a data lane paused for memory (worth watching on
site C). What it carries: the reassembly backpressure fix (on Dannan's develop as 1ae2f2c: a data-lane
frame the ledger cannot hold pauses that session's reader instead of ending
it; Dannan messages when 0.14.0 tags; until then few 16 MiB reads in flight,
which the ObjectReader's piece bound keeps), and the OpenAPI check, `http::check_openapi(document, router, prefix)`, with a
documented route table. Then add the test holding `openapi.json` to the
routes (no route undocumented, no documented path and method without a
route); Ilmarinen never reads `Router::routes`.

Decisions taken without Tom in item 10 (each reversible; recorded for him):
- a fourth scope, `admin`: administers through the REST API for a user who
  is an administrator, reaches no repository through git; given only to an
  administrator's token;
- init makes the administrator `admin` (or `init.admin`) with one `admin`
  token of no expiry, printed once on standard output, never logged; run
  again it makes no second token. A lost token has no recovery yet (an
  administrator's other admin token can make another);
- only an administrator's admin token makes users and tokens; a user may
  revoke its own tokens and read itself; a repository is made by its owner
  or an owner of its organisation with `repo:write`, or by an
  administrator;
- the REST API takes the token as Bearer or as HTTP Basic; anonymous is
  told 401 with a Bearer challenge; 404 hides what the caller may not see;
- a repository is founded in its shard (majority held) before the
  directory names it, so a name always leads to a repository; a naming
  that then fails leaves an unnamed shard entry;
- times are RFC 3339 UTC to the second, one spelling; ids 32 lower-case
  hex; request bodies at most 64 KiB, unknown members refused (422).

Found, not yet acted on: an owner named `api` with a repository `v1` would
have its git paths under `/api/v1/...`; the API's routes are matched first,
and no API path ends in `info/refs` or `git-*-pack`, so they do not collide
today, but reserving owner names (`api`, and what the frontend will use)
is for Tom.

Decisions taken without Tom in item 9 (each reversible; recorded for him):
- a token's text is `ilm_` + its id (32 lowercase hex) + `_` + 32 random
  bytes in unpadded base64url, 80 characters, one spelling only; the
  record keeps the secret's SHA-256, compared in constant time;
- scopes `repo:read` and `repo:write`; a token with neither reads only
  what is public;
- an organisation's member reads its repositories, its owners administer
  them; a public repository is readable by all;
- anonymous gets 401 (a Basic challenge) for a private repository and for
  one that is not there alike; a signed-in user gets 404 where they cannot
  read and 403 where they can read but not push;
- a forced ref update needs write, as git's own servers have it;
- a receive-pack request that does not parse is answered 400;
- v2's `info/refs` is the capability advertisement alone, served without
  loading a snapshot;
- `ilmarinend` refuses to start without `https.tls.*`.

Earlier decisions taken without Tom: a push also starts with the fresh
caught-up query (design 4.3, 4.5), a node behind answering 503; `init`
writes K only, no first commit into each shard. `feature/repo-store`
merges to `develop` only at Dagda's tags.

**Owed to others.** Nothing outstanding beyond the two Dagda items above,
which are Dagda's. Lugh's 0.7.0 pin is on 63ddb41; the coordinator has
Ilmarinen's answers on the gate, sanitizer and ten-run rules.


## The critical path

In order. Each says what it needs; a blocked one is skipped for the next
that is not.

| # | Piece | State | Needs |
|---|---|---|---|
| 1 | The object model, pack format and index, the protocol's parsers and encoders | done (`develop`) | |
| 2 | The directory (users, organisations, repositories, access, SSH keys, tokens) over Dagda's registers | done (`develop`) | |
| 3 | The shard spaces (records, merge, mutation), `repo::Repositories` over Dagda heads | done on `feature/repo-store` | merge at Dagda 0.5.1's tag |
| 4 | Fetch, sans-IO: walk (shallow, filters), lookup across packs, object reader, the pack sent (reuse, thin), upload-pack's v2 `fetch` with git's ready rule | done on `feature/repo-store` | |
| 5 | Fetch, the rest: `ls-refs` over a shard space (conflicted refs under `refs/ilmarinen/conflicts/`, peel), include-tag, v0's advertisement for old clients | done on `feature/repo-store` | |
| 6 | Push, sans-IO: receive-pack's request read, the pack checked (fsck findings, bounds) and a thin pack completed from stored bases, its index (`repo/received_pack.h`); `AddPack` and the ref updates in one commit with git's compare-and-swap, report-status (`repo/push_command.h`) | done on `feature/repo-store` | |
| 7 | The store driver: pack pieces written and read through `Objects` (claims under the push's dot), indexes through a bounded cache, the fresh caught-up query at each fetch's start, majority acknowledgement before a push's report | done on `feature/repo-store` (one test skipped on Dagda's majority-offer fix) | Dagda 0.5.1 (heads reads), Dagda 0.6.0 (caught-up, contract 5; built on `feature/caught-up`) |
| 8 | The daemon: settings, the Dagda node on its data directory, the K shard spaces opened, `ilmarinend init` (K written once to the directory), a node's wait for K on Dagda's notices, the composition root, logging | done on `feature/repo-store` | |
| 9 | Smart HTTP: `info/refs`, `git-upload-pack`, `git-receive-pack`, the `Git-Protocol` header, gzip bodies, HTTP Basic with personal access tokens checked against the directory, TLS served by `ilmarinend` (no RSA) | done on `feature/repo-store` (e5750ca) | |
| 10 | The minimal REST API (Tom, 2026-12-01): `/api/v1` endpoints to create users, personal access tokens and repositories, authenticated by an administrator token `ilmarinend init` prints once; the first of the full API, nothing throwaway. With it, the OpenAPI endpoint (Tom, 2026-12-01): `GET /api/v1/openapi.json`, an OpenAPI 3.1 document written by hand in the repository, served as it is, and held to the route table by a test with Dannan's `check_openapi` (no route undocumented, no documented path without a route) | done on `feature/repo-store`, but for the OpenAPI test | Dannan 0.14.0 for `check_openapi` |
| 11 | Packaging: the Debian package, the systemd unit, the example configuration, the HAProxy configuration (PROXY v2), `docs/` for installing and operating | written on `feature/repo-store` (e48cd65); the package not yet built | `libdagda-dev` 0.6.0 installed |
| 12 | The first cluster: install on the three nodes, HAProxy, the gates with the real `git` (clone, push, fetch from another node, a node down, a split), then 0.1.0 with its full matrix once | last | Tom's answers on hostnames, ports and TLS keys, asked in one round before any live node is touched; every HAProxy or sshd change remote-safe (an armed revert, a proven fresh login) |

**Blocked on the stack** (each session says when):

| Needs | State | For |
|---|---|---|
| Dagda 0.5.1 (contract 4: `Heads::lookup`, `Heads::list`) | held for Dannan 0.13.0; built against on `feature/repo-store` (90bd118), pinned only at the tag | 3, 5, 7 |
| Dagda 0.6.0 (contract 5: `caught_up(space, Freshness::fresh)`, `watch_caught_up`) | built on Dagda's `feature/caught-up` (d9fe219), on 0.5.1 | 7: each fetch starts with a fresh query, so a fetch meets the majority that acknowledged a push (design 4.5) |
| Dannan 0.13.0 (HTTP server, PROXY v2 at the listener, HTTP client) | HTTP server on Dannan's develop (74ce991); its interface was read and Ilmarinen's eight points taken (`../dannan/TODO/2026-11-29-http-core.md`, "readings") | 9; the pin then moves from 9c650bf to the tag |
| Dagda's fix to `Registers::list`'s clock under injected time | with its maintainer | unskipping `DirectoryTest.MembersAreListedInPages` |
| Dannan 0.14.0 | mid-December | `check_openapi`, for item 10's OpenAPI test (SSH needs no Dannan release: design 6.3) |

## After the cluster

- **SSH** through each node's own sshd (Tom, 2026-12-02: SSH is shared on
  every host and must keep working normally): a `git` user, an
  `AuthorizedKeysCommand` asking the local `ilmarinend` for the key's user,
  a forced command carrying git's session to it (design 6.3). Waits on no
  Dannan release. Ask Tom then about one name meeting three host keys.
- **IoC conformance** (Tom, 2026-12-03: a hard requirement, the rule in
  his user-level CLAUDE.md, "ABSOLUTE RULE: inversion of control, by plain
  code"). Audited 2026-12-04, sent to Lir; nothing fixed yet. The io
  context belongs to Dannan's Program, passed by reference; no getenv,
  threads, singletons or static mutable state outside the root.
  (1) Static factories: `ApiService::make` (`api/service.h:74`),
  `GitService::make` (`http/git_service.h:155`), `PackStore::make`
  (`repo/pack_store.h:130`), `Maintenance::make` (`repo/maintenance.h:124`),
  `AwaitShards::start` (`node/await_shards.h:54`), and the asynchronous
  `Directory::open` (`directory/directory.h:120`) and `Repositories::open`
  (`repo/repositories.h:108`): constructors, the root building each and
  doing any opening itself. (2) `system_wall_clock()` as a default argument
  (`api/service.h:75`, `http/git_service.h:157`). (3) The steady clock and
  a timer read directly: `repo/pack_store.cpp:35,57,66`,
  `repo/snapshot.cpp:42,84`, `repo/serve.cpp:23,33`,
  `repo/push.cpp:135,505`, `repo/lfs_store.cpp:158`; a clock and timer
  port with a stepped fake (snapshot and pack_store fixed in the
  commit-graph step). (4) Spool files written directly
  (`repo/push.cpp:85,124,144,336`, `repo/lfs_store.h:103`,
  `repo/lfs_store.cpp:51,152`): a files port with an in-memory fake.
  (5) `directory::Directory` and `repo::Repositories` reach Dagda as
  concrete classes, and PackStore, Maintenance and AwaitShards take
  `dagda::Context&`: ports with a Dagda adapter and a fake (the
  separation's ports below). (6) No IoC check test, as Lugh's
  `node_ioc_check_test.cpp`. The domain (walk, pack parsing, protocol,
  ReachSelect, per-request readers) is not abstracted.
- **The git server and the forge separated** (Tom, 2026-12-03), a step of
  its own after the commit-graph and the repin and before the full REST API,
  pull requests and issues, so those are built on the ports from the start.
  The forge (the REST API beyond git's needs, the admin interface, pull
  requests, issues) may become a project of its own later. Found 2026-12-03:
  the git side never includes `api/`, and the API is one `route()` call in
  the composition root, but (1) `api/service.cpp:289` founds a repository
  in its shard itself and keeps the shard-then-name order the git store
  owns; (2) `directory::Directory` and `repo::Repositories` are concrete
  Dagda-backed classes, so nothing can be substituted for them; (3) the
  directory holds the git store's shard layout (`set_shards`, `shards`).
  The work: two CMake targets, `ilmarinen_git` (git, protocol, repo, lfs,
  smart HTTP, and identity and access as a layer it exposes) and
  `ilmarinen_forge`, linking the first and never the reverse; two abstract
  ports the forge depends on, `RepositoryHost` (found and remove a
  repository, refs, objects, diff, merge-base, a merge moving a ref under
  compare-and-swap) and `Identity` (users, orgs, tokens, access decisions),
  implemented on the git side; the forge's records in its own Dagda spaces;
  the shard layout moved to the git side. How a split-out forge reaches the
  git server (a linked library, or a hosted system needing an exception to
  "hosted systems never address one another") is decided at the split
  (Tom); the ports stay neutral to both.
- **The REST API in full and the admin frontend** (`admin/`, on
  `@lugh/admin-ui` at Lugh 0.7.0, its commit pinned): every page backed by
  `/api/v1`, Vitest 4.1.12 as Lugh's. Its scope (Tom, 2026-12-03): public
  and private repositories, pull requests and issues, laid out to
  approximate GitHub's interface (its own name and look, no GitHub
  branding). Pull requests and issues are new nouns: each needs its
  records in Dagda, its `/api/v1` routes in the OpenAPI document, and
  tests from the design before its pages; the design gains a section for
  them first, sent to Tom with a recommendation.
- **Webhooks** on Dannan's HTTPS client, `ClientOptions::refused` on by
  default for internal addresses. Whether a webhook may opt into RSA
  (Dannan 0.13.0's `ClientTls::allow_rsa`, for a receiver that forces it)
  goes to Tom with a recommendation when this starts. Ilmarinen itself uses
  no RSA.
- **Repack and gc** under the repository's lease: the geometric choice and
  the multi-pack index's build are written; the repack itself, the
  `ReachabilityProvider`, the claims released. Repack must keep every
  object a kept pack's objects name, or rewrite that pack too: a push's
  connectivity check trusts the repository's objects to be closed under
  their links (`repo/received_pack.h`; COMPLETED, 2026-12-02).
- **The optional Lugh plugin** (web sign-on, Lugh access tokens for git
  over HTTP).

## Waiting on Tom

- SSH (item 12, step 9): the host-key recommendation (Ed25519 only) and
  his public key, when SSH is reached.
- Building and publishing Ilmarinen's release packages (Lir asks for their
  location as soon as they exist).
- The reach index's object order (step 4): design 4.5 says an object held
  twice takes its oldest place and a new pack only appends; the builder
  follows the MIDX's newest copy and orders afresh each build.
  Recommendation: the design moves to "each build orders afresh" (as git's
  own MIDX bitmaps do); appending is an optimisation for later, measured.
- No work-class scheduler yet (law 2): the index build, speculative work,
  runs one per node on a strand of the blocking pool, never the io threads,
  but shares the pack store's piece cache and the disks with clients.
  Recommendation: accept this for the first cluster, and add the scheduler
  with repack, which needs it more.

## Decisions

Not reopened without asking Tom. All Tom's, 2026-11-29, unless said. The
design document has the detail and the reasons.

- **The admin interface's scope** (Tom, 2026-12-03): public and private
  repositories, pull requests and issues, approximating GitHub's
  interface. It keeps its place in the order of work (after the working
  cluster); see "The REST API in full and the admin frontend".
- **The git server and the forge are separated inside Ilmarinen**
  (Tom, 2026-12-03), behind abstract ports, before pull requests and
  issues are built, so the forge can become its own project later. How a
  split forge reaches the git server is decided at the split.
- **A reach index that cannot be used never fails a load** (Ilmarinen,
  2026-12-03, from design 4.5: "the index only speeds the walk"). One that
  cannot be read in `reach_load`, is refused, names no multi-pack index the
  snapshot holds, or covers a pack no longer present leaves the snapshot
  without it, saying why, and the fetch walks.
- **Standards.** The stack dialect; tagline "The Forge"; GPLv3; hosted on
  Dannan and Dagda, fetched at pinned tags.
- **Laws.** Ilmarinen states the principles and laws for itself, without
  Macha or media, keeping the stack's numbers. Fetch and push are equal
  client work and neither yields to the other; webhook delivery and imports
  are loader work; repack and gc are speculative, with repack owed progress
  past a bound. Each project of the stack states its laws for itself so
  (Tom, 2026-11-29, "new direction for all").
- **The repository is public** (Tom, 2026-11-29), so hosted CI runs on
  GitHub's free minutes; the build nodes remain the gate of record.
- **Scope of the first release.** Users, organisations, repositories,
  per-repository access, SSH keys, tokens, public and private, webhooks on
  push. No issues, merge requests or CI. SHA-1 and SHA-256 repositories.
  Shallow and partial clone.
- **Transports.** Smart HTTP and SSH. HTTP first; SSH through each host's
  own sshd, which stays the hosts' (Tom, 2026-12-02, replacing Dannan's
  listener): a key helper and a forced command, no listener. No libssh. Behind
  HAProxy or any load balancer, with TLS always served by `ilmarinend`.
- **Authentication.** Own accounts in Dagda; personal access tokens over
  HTTP Basic; an optional Lugh plugin (web sign-on by OIDC with PKCE, Lugh
  access tokens for git over HTTP).
- **Git itself is hand-written.** No libgit2. zlib and SHA-1 with collision
  detection come from Dannan, not from here.
- **Storage.** Packs as received, split at the storing node's extent size,
  a pack index each (naming the pack's pieces) and one multi-pack index per
  repository, geometric repack under a lease. Repositories are records in K
  tree-shaped shard spaces with majority acknowledgement, K chosen at
  `ilmarinend init` (default 16) and fixed after.
- **No special nodes; every write accepted** (Tom, 2026-12-02, replacing
  the majority acknowledgement and the refused fetch of 2026-11-29). A push
  is acknowledged once its objects are `persisted` and its commit is in the
  node's head, then spreads; a fetch asks the bounded caught-up question,
  catches up from the peers it hears, and serves what the node has, alone
  included (design 4.4, 4.5). Given up knowingly: a push acknowledged by a
  node whose disk is lost before it spread is lost.
- **Honesty of answers.** A ref moved on both sides of a split is a
  conflicted ref: its first
  candidate advertised under its name, all of them under
  `refs/ilmarinen/conflicts/`. A name taken twice across a split blocks the
  loser until an administrator renames it.
- **The frontend** lives in `admin/`, on Lugh's dashboard toolchain and
  `@lugh/admin-ui` (fetched at a tag into a vendor directory, taken by
  `file:` path); the REST API follows its `ApiClient` conventions.
- **Order of work** (Tom, 2026-12-01, replacing "the directory and REST
  API before the git protocol"): a working cluster first, above.
- **The first cluster's accounts** (Tom, 2026-12-01): made through a
  minimal REST API (users, tokens, repositories) with an administrator
  token from `ilmarinend init`, not a command on a node; the API describes
  itself at `/api/v1/openapi.json` from the start.
- **Fetch negotiation** (Tom, 2026-12-01: "Git checks more carefully
  first - and so should you"): "ready" only as git's ok_to_give_up says.
- **The reachability index's form** (taken without Tom, 2026-12-03,
  reversible; design 4.5). It keeps its own object order, each position
  naming an entry of the multi-pack index it was built with, packs oldest
  first, each by offset, a duplicated object at its first place: adding a
  pack only appends positions, so an incremental build keeps the older
  bitmaps true. No type bitmaps: the multi-pack index has every type.
  Bitmaps are run-length coded with exactly one coding per set and checked
  without being decoded, since a small coding could otherwise ask for a
  huge allocation. Selected: each ref tip, one first-parent commit in a
  hundred, annotated tags at tips.

What the stack said it can carry, recorded as given:
[`2026-11-29-dagda-answers.md`](2026-11-29-dagda-answers.md) and
[`2026-11-29-dannan-answers.md`](2026-11-29-dannan-answers.md).

## How work is done

- Builds and tests run on the build nodes only, with cores claimed on the
  board; `CLAUDE.local.md` has the nodes, the working trees and the script
  that syncs and runs a step.
- A piece's tests are written first from git's documents or the design and
  seen failing against a stub, then made to pass.
- Gates (Tom, 2026-12-01, `CLAUDE-STYLE-2026.md`, "Tests"): a branch, a
  step and a patch release get `tools/ci.sh check` and `release` (the build
  and the suite) on the cluster; hosted CI runs the sanitizers and the
  x86-64 jobs, unwatched. The full local matrix (`clang`, `asan`, `tsan`,
  `fuzz`, `coverage`, the package) runs once, for a release; it is rerun
  only until a problem it found is fixed, and a sanitizer runs otherwise
  only to hunt a bug. The counts go in `COMPLETED.md`.
- Pins move to a new Dannan, Dagda or Lugh only at a minor release of
  theirs, or for a fix Ilmarinen needs; a feature branch may build against
  a sibling's branch, never `develop`.
- No test, case or suite is run more than ten times (Tom, 2026-12-01): a
  suspected flake is found by reading the code and making its cause
  deterministic (injected time, explicit order, a forced interleaving),
  never by repeating runs.
- Long jobs run in the background with one wake-up; no tailing, polling or
  watching CI; the claim is released the moment its step ends.
- `tools/ci.sh check` reads `git ls-files`: stage new files before it.
- Other projects' sessions are asked, never edited: Dannan, Dagda and Lugh
  each have Ilmarinen in their plans.
