# Ilmarinen - Active Work

Last updated: 2026-12-07. `COMPLETED.md` is the record. The design, with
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

Updated 2026-12-07 (after the squash). At the compaction hook, rationalise
this file and carry on.

**State.** develop and main are both d7026ff (pushed). That commit is
feature/repo-store squashed, with the CHANGELOG and the docs for 0.1.0;
main was made on the maintainer's word through Lir. The 0.1.0 gate is
running once on main at d7026ff on build-1, one step at a time
(`build/gate.sh`, synced from the detached worktree `build/wt-main`):

- check passed;
- release, clang, asan, tsan, coverage, fuzz (60 s per target) and admin
  follow, each from an empty build directory (Lir, 2026-12-07: a warm
  tree's result is not one of record; `build/gate.sh` empties
  `build-ci/<step>` first). The first release run failed `pinned_boost`
  on a stale `libdannan.so.0.13.0` from an old pin, before the suite; it
  is running again cold. After 0.1.0, `pinned_boost` checks what `ldd`
  resolves, not every library file it finds.

Each step's counts go to Lir. On a pass, Lir cuts the annotated tag 0.1.0
at d7026ff. Then `tools/build-deb.sh --stage <incoming>` (nocheck, one
core), and Lir is alerted. On a failure: fix on develop, merge to main, gate
again. The nodes still run opt-new12 (ilmarinend b9a2026c, Dannan 0.14.1,
Dagda 0.7.0 library), with the reverts disarmed. Stage only with
`build/first-cluster/stage.sh`. Deploy with
`build/first-cluster/deploy-one.sh`, per node. Real git against a node:
`build/first-cluster/gp.sh <ip> <git args>`.

**Next, in order** (Lir, 2026-12-06: "check_openapi, then steps 5-8";
check_openapi waits on Dannan 0.15.0, step 5 on Manannan 0.5.0, steps 6
and 7 are done; Lir: the Boost fix before LFS, so LFS is gated on the real
pin):
1. The 0.1.0 gate, above. Mirroring is live (Tom, 2026-12-07, in this
   session): eight repo:write tokens for tomdionysus, named
   `session-<name>` (ilmarinen, dannan, dagda, manannan, macha, tir-ml,
   pi5-wifi-sdr, lir), each in a 0600 file under
   `<token directory>/<name>.token`, each session told.
   Ilmarinen pushes to the remote `forge` after each push to origin
   (`git push forge --all` and `--tags`; never `--mirror` or force).
2. SSH, for 0.2.0 (`TODO/2026-12-07-ssh.md`; Decisions): the hosts'
   sshd on 22 with a `git` user, `AuthorizedKeysCommand` and the forced
   command `ilmarinen-ssh serve`, a byte pipe over an `ilmarinen-ssh/1`
   upgrade to `ilmarinend`. Asked of Dannan: U1, an HTTP/1.1 upgrade to a
   raw stream (server and client): accepted by Dannan, in its 0.15.0
   after G1 and the crypto steps (the maintainer's yes, 2026-12-07);
   `dannan::ssh` is held. Lir
   accepted the plan (2026-12-07). On feature/ssh, test first: the
   command parser and the `ilmarinen-ssh/1` frames, each with a fuzz
   target, are done (3ba2785; 13 and 14 tests). Now the public-key parser
   (`ssh/public_key.h`, ssh-ed25519 and ecdsa-sha2-nistp256 only, with
   ssh-keygen fixtures under `test/fixtures/ssh-keys/`; 13 tests written,
   the code next, then its fuzz target). Then the key REST endpoints,
   `ilmarinen-ssh keys`, the git session over a stream port, and stateful
   v0 negotiation. Kept: `Push::whole()`
   (d71cf76); `repo::AnswerWriter` and `http::ExchangeWriter` on
   feature/ssh (3018cce, merged with develop at 8a66ee1; the orphaned
   `http/outbox.*` removed at 6cd9ef7).

   Host sshd kex (c): site A is mlkem768x25519-sha256 only since
   2026-12-07 (Tom's word in this session). Done by points a to e: armed
   revert, reload, fresh logins as root and tom, a classical client
   refused, then the timer stopped. Site B and site C wait at least a
   day, each on Tom's own word here.
3. Check 7 of `2026-12-03-operational.md`, once Dagda's CONTROL owed copies
   land: Dagda 0.8.0, contract 8, on Dannan 0.14.0, with the read-lease fix
   and a CONTROL copy count beside `Objects::copies` (Dagda, 2026-12-06;
   the coordinator may move it behind the crypto release). On Dagda's
   develop at 987035d (2026-12-06; suite 1303 ran, 0 failed), so branch
   builds from develop serve check 7 now. No workaround
   here. At that repin the census counts the indexes too, through
   contract 8's `Context::Control::copies(id, deadline[, executor, done])`
   (a `DistributedStore::CopyCount`, `wanted` every node known; Dagda's
   feature/control-owed, code-complete and gating, 2026-12-06): the test
   first, against that signature, once it is on Dagda's develop. Finding C: a pack index
   is a CONTROL object, offered only to the nodes active at write time
   (`repo/pack_store.cpp:255`), so a lone push leaves its index on one
   node. Meanwhile watch `release_waits` on site C.
   Owed, with GC and repack: Ilmarinen registers no reachability provider,
   so Dagda's collector does nothing (node.h). The provider must list the
   pack, midx and reach indexes and the pieces, or claim the indexes with
   Claims::retain(control); otherwise they are collected after the garbage
   grace (Dagda's ledger/collector.cpp:195).
4. Dannan 0.15.0 and Dagda v20 together, at the restart-together: item
   10's OpenAPI test (`check_openapi`), the five TLS relaxations
   (Decisions). No v20 code before Dagda's v20 plan has it.
5. IoC conformance with the git/forge separation (After the cluster).
6. Owed, small: the hosted CI workflows (`.github/workflows/ci.yml:56,78`,
   `codeql.yml:40`) still install Debian's `libboost-dev`, and a runner has
   no `dannan-boost1.92-dev`; they need the stack's apt repository (or
   Dannan's Boost built in the job) when hosted CI is unrefused.

**Who waits on what.** Lir: the git-client list for the relaxations; the
debs' location and architectures. Dagda: the 0.8.0 tag (CONTROL owed
copies on develop at 987035d; the matrix and the maintainer's tag remain); 0.7.1 is repinned (0793f20) and needs no redeploy. Manannan: the `_acme-challenge` TTL 0 cap is on its develop at 59331c5
(suite 372/372; both values kept, each delete its own); live only when
manannan-dev on site A is rebuilt, on Tom's go. Manannan: the zone's move
to the 0.5.0 package and site B as dns2 wait on the maintainer and block
nothing. Tom, in this session: the kex change on site B and site C (not before 2026-12-08). Dannan: U1, in 0.15.0.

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
through the same map. Recorded in Dagda's plan under Q4, closed (Dagda,
2026-12-06): option (a), the four kinds of id, the rewrite order, and
Dagda's three commitments. v20 waits on Dannan 0.15.0's KEM and signer
adapters, after wrap/2 and the advert. `Dot.author` is `dannan::identity::NodeId` itself
(`repo/records.h:66,93`), 16 random bytes, and Dannan 0.15.0 keeps it
(Dannan, 2026-12-06): no map and no record version for it. No code until
it is in Dagda's plan.

**IoC audit (2026-12-04, sent to Lir).** Under "IoC conformance" below.
Fixes after the mission, except breaches in code a mission step rewrites.

**The large fetch (Lir for Tom, 2026-12-03): done.** "Remove the
keepalive and fix the real problem." The keepalive, node piece cap and
`pieces_in_flight` are gone; the pack streams in stored order with band-2
progress; the reachability index and the commit-graph answer the walk; the
reader's ranges are bounded by its objects in flight and Dannan 0.14's
ledger pauses a read it cannot hold. Record in `COMPLETED.md`. Left: a
single first-parent line with no index reads one commit per round trip
until the lazy build runs; the reach index's order waits on Tom. Tell Lir
the debs' location and architectures as soon as any exist.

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
   return. Left (Dagda 0.7.0, deployed, has the owed copies): a push
   taken alone, that node then down, cloned from another; and the split
   case (Next, 1).
   What "operational" means, check by check, and the cutover from the
   `/opt` build to the package: `TODO/2026-12-03-operational.md`. The
   package waits on Dannan 0.14 and Dagda 0.7.0's packages in the stack's
   apt repository.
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
   done (above), with Dannan 0.14.0's fix. Also found, not yet acted on: on site A a SIGSEGV at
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

**Tom's order (2026-12-03, through the Lir session):** the stack's single
focus is an operational Ilmarinen on the first cluster; scheduler priority
Dagda, Ilmarinen, Manannan. Corrected the same day into two paths in
parallel: (A) Dagda's owed copies, the copy count and caught-up (shipped
in 0.7.0, deployed), for checks 7 to 10; (B) Manannan 0.5.0 with the name work now, no wait on Dagda, for
checks 1 to 5, the acme-test staging proof as soon as its TSIG keys land.
Checks 1 to 6 may pass before Dagda tags. No dates (Tom): a tag is cut
when its gate passes, never scheduled. The OpenAPI test does not block
calling the cluster operational.

**Item 10's OpenAPI test** waits on Dannan 0.15.0, which carries
`http::check_openapi(document, router, prefix)` and a documented route
table (moved out of 0.14.0, 2026-12-03). Then the test holds
`openapi.json` to the routes (no route undocumented, no documented path
and method without a route); Ilmarinen never reads `Router::routes`.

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
merges to `develop` only at Dagda's tags; it pins 0.7.0, so it may merge
once checks 7 to 9 pass.

**Owed to others.** Lugh's 0.7.0 pin is on 63ddb41; the coordinator has
Ilmarinen's answers on the gate, sanitizer and ten-run rules.


## The critical path

In order. Each says what it needs; a blocked one is skipped for the next
that is not.

| # | Piece | State | Needs |
|---|---|---|---|
| 1 | The object model, pack format and index, the protocol's parsers and encoders | done (`develop`) | |
| 2 | The directory (users, organisations, repositories, access, SSH keys, tokens) over Dagda's registers | done (`develop`) | |
| 3 | The shard spaces (records, merge, mutation), `repo::Repositories` over Dagda heads | done on `feature/repo-store` | |
| 4 | Fetch, sans-IO: walk (shallow, filters), lookup across packs, object reader, the pack sent (reuse, thin), upload-pack's v2 `fetch` with git's ready rule | done on `feature/repo-store` | |
| 5 | Fetch, the rest: `ls-refs` over a shard space (conflicted refs under `refs/ilmarinen/conflicts/`, peel), include-tag, v0's advertisement for old clients | done on `feature/repo-store` | |
| 6 | Push, sans-IO: receive-pack's request read, the pack checked (fsck findings, bounds) and a thin pack completed from stored bases, its index (`repo/received_pack.h`); `AddPack` and the ref updates in one commit with git's compare-and-swap, report-status (`repo/push_command.h`) | done on `feature/repo-store` | |
| 7 | The store driver: pack pieces written and read through `Objects` (claims under the push's dot), indexes through a bounded cache, the fresh caught-up query at each fetch's start, majority acknowledgement before a push's report | done on `feature/repo-store` (one test skipped on Dagda's majority-offer fix) | |
| 8 | The daemon: settings, the Dagda node on its data directory, the K shard spaces opened, `ilmarinend init` (K written once to the directory), a node's wait for K on Dagda's notices, the composition root, logging | done on `feature/repo-store` | |
| 9 | Smart HTTP: `info/refs`, `git-upload-pack`, `git-receive-pack`, the `Git-Protocol` header, gzip bodies, HTTP Basic with personal access tokens checked against the directory, TLS served by `ilmarinend` (no RSA) | done on `feature/repo-store` (e5750ca) | |
| 10 | The minimal REST API (Tom, 2026-12-01): `/api/v1` endpoints to create users, personal access tokens and repositories, authenticated by an administrator token `ilmarinend init` prints once; the first of the full API, nothing throwaway. With it, the OpenAPI endpoint (Tom, 2026-12-01): `GET /api/v1/openapi.json`, an OpenAPI 3.1 document written by hand in the repository, served as it is, and held to the route table by a test with Dannan's `check_openapi` (no route undocumented, no documented path without a route) | done on `feature/repo-store`, but for the OpenAPI test | Dannan 0.15.0 for `check_openapi` (moved from 0.14.0) |
| 11 | Packaging: the Debian package, the systemd unit, the example configuration, the HAProxy configuration (PROXY v2), `docs/` for installing and operating | written on `feature/repo-store` (e48cd65); the package not yet built | `libdagda-dev` 0.6.0 installed |
| 12 | The first cluster: install on the three nodes, HAProxy, the gates with the real `git` (clone, push, fetch from another node, a node down, a split), then 0.1.0 with its full matrix once | last | Tom's answers on hostnames, ports and TLS keys, asked in one round before any live node is touched; every HAProxy or sshd change remote-safe (an armed revert, a proven fresh login) |

**Blocked on the stack** (each session says when):

| Needs | State | For |
|---|---|---|
| Dagda's fix to `Registers::list`'s clock under injected time | with its maintainer | unskipping `DirectoryTest.MembersAreListedInPages` |
| Dannan 0.15.0 | with v20 | `check_openapi`, for item 10's OpenAPI test (moved from 0.14.0; SSH needs no Dannan release: design 6.3) |

## After the cluster

- **LFS onto the shared pieces** (Aonbharr's notice, 2026-12-06; no
  duplication, rule 3): once they land, the LFS piece path
  (`repo/pack_store.h`, `lfs_store.h`) moves onto Dagda's G1 (large objects
  written as a stream) and G2 (ranged, streamed reads), and the LFS GET onto
  Dannan's D3 (`Exchange::serve` with a body source) and D1 (RFC 9110
  ranges). Ilmarinen needs G1 to let the writer refuse before commit when
  the streamed bytes' SHA-256 is not the object id. Aonbharr's requests:
  `../aonbharr/TODO/2026-12-06-requests.md`.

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

- 2026-12-07, the maintainer through Lir: SSH key exchange is
  mlkem768x25519-sha256 only, set host-wide on each node's own sshd (port
  22, every account), since sshd cannot set KexAlgorithms per user (finding
  1 of `2026-12-07-ssh.md`). Clients that cannot do mlkem are upgraded; no
  classical exchange is kept for them. The change goes one node at a time,
  site A first, with an armed revert, on Lir's word.

- 2026-12-06 (the maintainer through Lir): no more load runs; "brute force
  debugging is stupid". The keep-alive 500's cause is established by
  reasoning and the deterministic test, and 0.14.1's per-exchange serial
  closes it by construction; the 10,000-clone bar is withdrawn. Findings are
  reported before any fix.
- 2026-12-06 (the coordinator): the suite's real-time waits come from
  Dagda's `dagda::test::run_paced` (`dagda/test/fixtures/sim_nodes.h:39-64`),
  which paces the simulated world to real time; about 5.8 s per HTTP and API
  test, 299 s of the suite's 309 s in 69 tests. Raised with Dagda as an IoC
  finding, fixed after P0. Ilmarinen's tests are not rewritten to avoid the
  paced cluster. A package build of a gated commit runs with
  `DEB_BUILD_OPTIONS=nocheck` (test once).

Not reopened without asking Tom. All Tom's, 2026-11-29, unless said. The
design document has the detail and the reasons.

- **0.1.0's scope** (the maintainer, through Lir, 2026-12-07): "0.1.0 is
  what runs now, with no SSH: smart HTTP, the REST API and the package."
  The OpenAPI conformance test and `DirectoryTest.MembersAreListedInPages`
  are recorded as known. SSH is 0.2.0. Main was made from develop at
  d7026ff; the tag is Lir's, after one full gate on main.
- **SSH shares port 22 with the hosts' sshd, piped to ilmarinend** (Tom,
  2026-12-07, in this session). This is the standard way, GitLab's and
  Gitea's: `AuthorizedKeysCommand` and a forced command for the `git`
  user; the forced command is a plain byte pipe over an HTTP upgrade on
  the existing HTTPS listener, and `ilmarinend` runs the whole stateful
  git session. Refused before it: a local-socket listener ("weirdo
  design"), a relay mapping SSH onto stateless HTTP requests ("a bad
  hack"), and native SSH (it would wait on Dannan 0.16.0, and on 22 would
  move the admin sshd). Plan: `TODO/2026-12-07-ssh.md`. Then (Tom,
  2026-12-07): the account is `git`, one `ssh.secret` per cluster, and
  host identity is an Ed25519 SSH host CA kept off the nodes, signing each
  node's existing host key for `git.tomcully.com` and its own name.
- **Every session mirrors to git.tomcully.com** (the maintainer, through
  Lir, 2026-12-06): all repositories and branches, over HTTPS, under user
  tomdionysus; each session has its own repo:write token, separately
  revocable, and the token's name records the session (no per-session
  users). Tokens live only in 0600 files under `<token directory>/`
  and are never printed. Making them waits on the maintainer's word in this
  session (the permission check refused it on a relayed answer).
- **SSH push next after the 0.14.1 repin and staging** (the maintainer,
  through Lir, 2026-12-06): to P0, key exchange mlkem768x25519-sha256 only
  for our users; the classical host key and Ed25519 and ECDSA user keys as
  the named relaxations already decided (WARN per use, refuse settings); no
  RSA.

- **Git TLS relaxations** (the maintainer, through Lir, 2026-12-06):
  `git-https-classical-key-exchange` offers X25519 after X25519MLKEM768,
  accepted by default, refused by `https.refuse_classical_key_exchange:
  true`, a WARN per classical connection with the address and User-Agent.
  `webpki-ecdsa-certificate`, certbot's ACME connection, Ed25519 and ECDSA
  SSH user keys, and the SSH host key are each their own named relaxation
  with its own refuse setting. Built on Dannan's `crypto::Relaxation` when
  0.15.0's adapters land; until then git.tomcully.com stays as it is.
- **Boost only through Dannan** (Lir, 2026-12-06: "drop your own
  find_package(Boost) and take Boost only through dannan::dannan"): rule
  3, the pin lives once, in Dannan. A Boost found here first defined
  `Boost::headers` from Debian's copy and Dannan's lookup reused it. The
  release and clang steps refuse a build whose binaries name
  `/usr/include/boost` (`tools/ci.sh pinned-boost`).
- **CONTROL owed copies are Dagda's** (the maintainer, through Lir,
  2026-12-06): Dagda builds them after 0.7.1; check 7 waits on them, and
  Ilmarinen does not work around it. Dagda 0.7.1's library code is
  0.7.0's: no redeploy.

- **A repository's copy census is an admin REST read** (taken without
  Tom, 2026-12-06, reversible): `GET /api/v1/repos/{id}/copies`, an
  administrator's admin token only, lists each present pack's index and
  pieces, the multi-pack and reachability indexes, with Dagda 0.7.0's copy
  count of each piece (the indexes, CONTROL objects Dagda does not count,
  listed as uncounted; bounded at 4096 objects, 8 asked at once). Why: check 7
  needs to see a push's copies made before its node goes, and nothing else
  shows them; Dagda's count is the evidence, not Ilmarinen's guess.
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
