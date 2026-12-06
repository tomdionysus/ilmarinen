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

**State.** Branch `feature/repo-store` at 28c068c (pushed). In progress:
item 2, the restart 503. Written, uncommitted: (a) `node/caught_up_gate.{h,cpp}`
and its tests; (b) the Loader's one converge in `repo/snapshot.cpp` and its
test in `repo_serve_test.cpp`; (c) `node/service_drain.h`, the setting
`https.drain_grace_ms` and their tests; all wired in `tools/ilmarinend.cpp`.
The first build (build-4, before fix b) passed 528 and failed one:
`CaughtUpGateTest.ANodeBackFromAwayIsReadyOnlyWithWhatItsPeersCommittedMeanwhile`
(node_caught_up_gate_test.cpp:79), being read. All three nodes run opt-new7
(ilmarinend aa34e5fb, the piece-cache fix), deployed 2026-12-06 06:22Z;
site C at log level debug (`/etc/ilmarinen/config.yaml.before-debug` is
the original). The verify through all three on opt-new7 passed 120 of 120
at every site (`build/verify-opt7.out`), against opt-new6's site A 115
and site C 57 ok then 12 failed. 4b timings on opt-new6: srsRAN_4G
GitHub 6.1 s, site A 8.4, site B 29.0, site C 138.1; docker 9.6,
7.3, 34.3, 185.0; first pack byte 1.3-2.0 s everywhere, from 218-436 s.

**The site A failures' cause, fixed in 6ab6b33 (deployed as opt-new7).**
PackStore's piece cache kept Dagda `ObjectBuffer`s, each holding the lease
Dagda's `read_memory` took for a whole extent (16 MiB) whatever the
piece's size; about 43 small pieces held site A's ledger at 726 of 768
MiB (reclaimable 0), so foreground reads waited and cancelled, peers
redialled, pushes timed out and clones were cut. Now a cached piece is a
copy charged to `piece_cache_owner` (hosted_first + 16) as speculative and
reclaimable, shed for a higher class; Dagda's buffer is let go at once; a
piece the ledger refuses is served uncached. Gates: release 523 passed,
check clean (build-3). Staged as `build/first-cluster/opt-new7`
(ilmarinend aa34e5fb; the libraries are opt-new6's, hashes checked).
Dagda will right-size its read lease after 0.7.1; the copy stays right
after. Owner ranges: Dagda +1 to +15, Ilmarinen from +16 (Dagda is asking
Dannan to record them).

**Next, in order.**
1. Finish 4b: the opt-new7 verify passed; one report
   to Lir (three sites plus GitHub, site C's close reasons, site C may
   fail until Dannan 0.14, the commit-graph's effect, the piece-cache fix
   and the verify results, and the gap: a single first-parent line with no
   index still reads one commit per round trip until the lazy build has
   run). Send Dannan the counter lines over the redials
   (`build/counters-6.out`). Restore site C's log level.
2. The restart 503 (Lir approved all three, 2026-12-06). site B's
   restart under opt-new7 answered a fetch 503: readiness turned ready
   when the shard spaces opened (tools/ilmarinend.cpp:257), the fetch was
   told caught up at a head not yet decoded, and the meta read there
   failed ("no head of this space is decoded here yet"); HAProxy is TCP
   mode and passes it on. And a stop closes the listener with no
   not-ready window. Fixes, test first, no timers but the drain's:
   (a) readiness only once every shard space and the directory's space
   has been caught up (watch_caught_up) and read converged once; a lone
   node with no peers holding a space comes ready (its own test);
   (b) a snapshot load caught up at an undecoded head converges instead
   of failing; (c) the drain sets not-ready, serves on for a grace
   setting, default (fall + 1) x inter of HAProxy's check = 15 s,
   commented in both places, then stops the server (stepped-clock test:
   readiness falls first, the listener closes only after the grace);
   HAProxy `option redispatch` and `retries 2` in the `ilmarinen` backend
   on all three, armed reverts, with opt-new8. Prove it: restart one node
   under a loop of clones through each site, zero 503s and zero refused
   connects, in the 4b report.
3. Send the git HTTPS client list to Lir and Dannan:
   `TODO/2026-12-06-git-clients.md` (Debian 13's git, GnuTLS without
   leancrypto, proved unable to reach a hybrid-only listener; the proposed
   named relaxations).
4. 4d, the repin to Dannan 0.14.0 and Dagda 0.7.0, removing
   `pieces_in_flight` in that commit.
5. Dannan 0.15.0 and Dagda v20 together (both below), at the
   restart-together.
6. IoC conformance with the git/forge separation (After the cluster).

**Who waits on what.** Lir and Dannan: which git HTTPS clients
X25519MLKEM768-only would cut off (macOS, older curl and OpenSSL, Windows
Schannel, Actions runners), whether to propose a named exception, and the
external cases (the ECDSA WebPKI certificate, certbot's ACME connection;
the maintainer, 2026-12-06: hybrid-only, no classical fallback, except
toward a named external system). Lir: the 4b report; the debs' location and
architectures when any exist. Dannan: the counter lines. Dagda and Lir: the
v20 sequencing (below). Tom: "Waiting on Tom". Ilmarinen waits on Dagda
(owed copies, 0.6.0), Manannan 0.5.0 and inbound 53 (the name and
certificate).

**P0, post-quantum crypto (the maintainer through Lir, 2026-12-06;
outranks the mission).** All cryptography behind ports, each algorithm an
adapter chosen in the composition root; RSA and ECC kept as adapters, RSA
never selected. Ilmarinen has no primitives of its own; it uses Dannan's
identity (token SHA-256 at `auth/token.cpp:45`, CSPRNG at :55,
constant-time compare at :68; SSH fingerprints SHA-256 at
`directory/records.cpp:339,362`) and Dannan's TLS listener
(`tools/ilmarinend.cpp:172,197-205`). Dannan's design: `../dannan`
feature/crypto-ports, `TODO/2026-12-06-crypto-ports.md` (0.15.0, one ports
struct from the root, handshake v3 only, `identity::` crypto removed in
0.16.0). Agreed with Dannan: tokens Entropy plus SHA-384 with a record
version bump; SSH fingerprints stay SHA-256 (OpenSSH's format); the HTTPS
listener's groups from the Suite (X25519MLKEM768); SSH later with
`mlkem768x25519-sha256` and an Ed25519 host key. Git and LFS hashes are
content addressing and stay. No code before Dannan's port design lands.
The maintainer's rules (through Dannan and Lir, 2026-12-06): listeners are
X25519MLKEM768 and ML-DSA-65 only, no classical fallback; classical is
accepted only toward a named external system; "each time external
security is relaxed for compatibility, it shall be logged WARN, and there
shall be config to reject it". So each case (git HTTPS clients that cannot
do the hybrid, by name and version; the WebPKI ECDSA certificate; certbot's
ACME connection; Ed25519 and ECDSA SSH user keys; the SSH host key) is a
named `crypto::Relaxation` in the root, accepted by default, with its own
refuse setting; classical Verifiers are wrapped in
`crypto::RelaxedVerifier` (Dannan's design at 206db4c). Interfaces only so
far: `../dannan` feature/crypto-ports cca2988, `dannan/crypto/{algorithm,
ports,certificates,suite}.h`, `dannan/http/requester.h`,
`dannan/ports.h`. Owed to Lir and Dannan after 4b: the git-client list.

**Dagda storage layout v20 (the maintainer, 2026-12-06).** Dagda's ids go
to SHA-384 (32 to 48 bytes), migrated in place, cut at Dannan 0.15.0's
restart-together (`../dagda` TODO/2026-12-06-layout-v20.md). Ilmarinen
stores Dagda object ids only: pieces in `PackBytes.pieces`
(`git/pack_index.h:81-86`, packs and LFS), PackId in `<repo>/pack/<id>`, the
midx slot, the multi-pack index's pack names and `<repo>/reach`
(`repo/records.h:68,142,149,155`), and the reach index's midx
(`repo/reach_index.h:89`); no space or head ids. Proposed: map pieces
through `Objects::migrated_id`, write each pack index anew (its content
changes, so its id does), rewrite pack keys and midx in one commit per
repository, drop reach indexes for maintenance to rebuild; formats to
version 2 with 48-byte ids. Settled with Dagda (2026-12-06, Lir copied;
Dagda's TODO/2026-12-06-layout-v20.md): the rewrite runs at the first
v20 start, after the cut, before serving; prepare only checks that every
stored id resolves. `Objects::migrated_id` answers until Ilmarinen calls
`Objects::migration_done()` (it registers as a consumer); a migrated
object's bytes are kept under its v20 id; claims and retention migrate
through the same map. `Dot.author` is `dannan::identity::NodeId` itself
(`repo/records.h:66,93`), 16 random bytes, and Dannan 0.15.0 keeps it
(Dannan, 2026-12-06): no map and no record version for it. No code until
it is in Dagda's plan.

**IoC audit (2026-12-04, sent to Lir).** Under "IoC conformance" below.
Fixes after the mission, except breaches in code a mission step rewrites.

**In progress: the large fetch (Lir for Tom, 2026-12-03).** "Remove the
keepalive and fix the real problem. We're not writing a toy." Done and in
`COMPLETED.md`: the keepalive and node piece cap removed, the pack
streamed in stored order; `ReaderLimits::pieces_in_flight` (2), **a
temporary** held only for Dannan 0.13's reassembly bug and removed in the
4d repin commit; band-2 progress, counted while the walk runs; the
reachability index (format, builder, `<repo>/reach`, Maintenance under
the `repo/<id>/maint` lease, the snapshot's load, `ReachSelect`, the lazy
build for a fetch that finds it behind). Deployed as opt-new4. Left:

4. Done (4499542, deployed as opt-new6): the commit-graph answers a
   walk's commits, and commits read are asked a generation per round trip.
   Left: a single first-parent line with no index still reads one commit
   per round trip until the lazy build has run. The reach index's order
   question waits on Tom (below).
5. Measured (opt-new6; figures in "State" above). Before (the keepalive build), seconds to
   first byte / total (`build/first-cluster/gh-copy/measure-before.tsv`):
   srsRAN_4G GitHub 1.6/6.0, site A 436/443, site B 271/293, site C
   failed at 120; docker GitHub 0.9/9.5, site A 358/363, site B
   218/240, site C failed at 240. Report to Lir; large fetches on
   site C may fail until Dannan 0.14: say so, do not work around it.
   Shard spaces are not majority spaces (`spec.majority = false`);
   Dagda's stalled-heal fix ships in 0.7.0, which the 4d repin takes.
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

- **Ready means caught up; a stop drains with a grace** (Lir, 2026-12-06,
  the restart 503: "These are cause fixes"): readiness only once every
  space has caught up with its peers and read converged, no timer, a lone
  node still ready; a stopping node is not ready for `https.drain_grace_ms`
  before its listener closes, by default HAProxy's (fall + 1) x inter,
  15 s, commented in both places so a change to the check points at the
  grace; HAProxy redispatches (`option redispatch`, `retries 2`).
- **Post-quantum cryptography behind ports** (the maintainer through Lir,
  2026-12-06; outranks the mission): pure ML-DSA-65 node identity, hybrid
  X25519+ML-KEM-768, an ML-DSA-65 CA, handshake v3 only with the cluster
  restarting together, an Ed25519 SSH host key; RSA and ECC kept as
  adapters, RSA never selected. Reason: classical public-key crypto is
  treated as breakable.
- **Dagda layout v20 migrates in place** (the maintainer, 2026-12-06): no
  fresh cluster; Ilmarinen rewrites its stored Dagda ids through Dagda's
  migration map. Reason: the cluster's data is kept.
- **Compaction** (the maintainer through Lir, 2026-12-06): sessions work
  long and alone; at the hook this file is rationalised and work goes on.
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
