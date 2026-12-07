# Ilmarinen - Active Work

Last updated: 2026-12-07. `COMPLETED.md` is the record; git history has
everything cut from here. The design, with its reasons, is
[`2026-11-29-design.md`](2026-11-29-design.md), agreed by Tom.

The goal (Tom, 2026-12-01): a working cluster on the three live
nodes behind their HAProxy, the real `git` cloning, pushing and fetching
through any node, any node down. It runs today on smart HTTP; SSH is next.
The nodes, their addresses and Tom's answers are in `CLAUDE.local.md`.

## Resume here

**Cluster** (Tom via Lir, 2026-12-07): priority Dannan, Ilmarinen, Dagda,
Manannan; Tir ML keeps 1 core a node; every step runs with -j 2, or waits
in the queue. feature/ssh has develop merged in (d333f67).

**In progress.**
1. The 0.1.0 gate, once, on main (d7026ff, then 428fb60), one step at a time from an
   empty build directory with -j 2 on whichever node the queue grants
   (`build/gate.sh`, synced from the detached worktree `build/wt-main`).
   Passed: check; release and clang cold, each 543 passed, 1 skipped
   (`MembersAreListedInPages`). asan failed there: UBSan in a test
   fixture's teardown, a Dannan timer firing on the fixture's own sim
   `Time`, destroyed before the stores drained (the daemon is unaffected).
   Fixed in 428fb60 (the fixtures borrow `SimRepositories::time`; asan
   incremental 543 passed, 1 skipped, no reports) and main fast-forwarded
   to it (Tom, 2026-12-07). Running: asan cold on main 428fb60, on
   build-3. Then tsan, coverage, fuzz (60 s a target), and admin (Node 24 at
   `/opt/node-24` on every node). Each step's counts go to Lir. On a pass
   Lir tags 0.1.0, then `tools/build-deb.sh --stage <incoming>` (nocheck,
   one core) and Lir is told. On a failure: fix on develop, merge to main,
   gate again.
2. SSH for 0.2.0, on feature/ssh, test first (`TODO/2026-12-07-ssh.md`).
   Done: the forced command's parser and the `ilmarinen-ssh/1` frames
   (3ba2785); the public-key parser (d733a3a); the key REST endpoints
   (bb87402); `ilmarinen-ssh keys`'s answer behind the `KeyDirectory` port
   (5d055cf); stateful v0 negotiation, the haves read in rounds (15fefdb);
   `repo/answers`, shared by HTTP and SSH (d1ae610); `Push::snapshot()`
   (c53ba00); `ssh::Sessions` over the `ssh::Pipe` port, v2, v0 and v1
   stateful, receive-pack reported at `Push::whole()` (45ee637; release
   617 passed, the ten session tests watched failing first). What remains
   waits on U1 (Next, 1).

**Next, in order.**
0. **The stack update, and nothing else** (Tom via Lir, 2026-12-07: new
   development unrelated to updating to Dannan and Dagda is paused). After
   the 0.1.0 tag: repin Dagda from 0.7.1 to 0.8.2 (Lir, 2026-12-07: 0.8.1's
   tag does not compile its own suite and was never packaged; 0.8.2 is the
   same code with a test fix, package libdagda0.8.2), Dannan staying at 0.14.1; fix only what the repin
   breaks, by its cause; gate it and release it as a patch (0.1.1). Check 7
   and the `MembersAreListedInPages` unskip ride on it only where the
   repin itself needs them. Then Dannan 0.15.0 (item 3) and Dagda's v20
   releases (0.9.0, 0.10.0) as each lands, each its own pin, fix, gate and
   release (Tom via Lir, 2026-12-07: the single focus is the latest Dannan
   and Dagda; no other development, feature/ssh included). The other items
   wait; the forge and its tokens are still run here.
1. At Dannan 0.15.0's U1 (HTTP/1.1 upgrade to a raw stream): the internal
   endpoints, the `KeyDirectory` adapter and `ilmarinen-ssh`'s main,
   `ilmarinen-ssh serve`, the package, gate 8, then 0.2.0.
2. Check 7 of `2026-12-03-operational.md` at Dagda 0.8.0 (released
   2026-12-07, tag e79e4b5, on Dannan 0.14.x; its CHANGELOG says what it
   adds; the pin moves after 0.1.0 is tagged) (CONTROL owed
   copies, contract 8's `Control::copies`): the census counts the indexes,
   test first against that signature. No workaround here.
3. Dannan 0.15.0 with Dagda 0.9.0 (still layout v19, on Dannan 0.15.0):
   the OpenAPI test (`check_openapi(document, router, prefix)`), the TLS
   relaxations. `Node(io, suite, config)` and `run_node_program(argc, argv,
   suite, spec, host)` take a Suite, built once in the root as the default
   `crypto::openssl::StandardSuite()` (ML-DSA-65; handshake v3 ships in
   0.15.0, Dannan 2026-12-07). The listener and server take main's
   SteadyTimeSource (`steady_time_source()` is removed in 0.15.0). The node
   upgrade at all three sites: `dannan-custody upgrade` (custody v2), the
   CA and node certificates re-issued, the cluster id changed (SHA-384).
   Ilmarinen seals nothing itself, so `derive_local_v1` is not used.
   OpenSSL 3.5 is the floor (Dannan 5f3ee35): our `find_package(OpenSSL)`
   and `debian/control` move to 3.5 with the pin. `Client::upgrade` stays
   in U1 (Dannan, 2026-12-07); D6's streaming client is not needed.
   Dagda 0.9.0's prepare: `Objects::register_migration_consumer("ilmarinen")`
   once per node. Audit read 2026-12-07 from Dannan feature/crypto-ports
   and Dagda's plan.
4. After 0.1.0: `pinned_boost` checks what `ldd` resolves, not every
   library file it finds.
5. After 0.1.0, link dependencies, never copy them (Tom, 2026-12-07: "You
   should be linking dependecies, NOT copying in their sources"). Audited
   2026-12-07: Dannan and Dagda are fetched as sources by FetchContent at
   their tags unless `ILMARINEN_SYSTEM_DEPENDENCIES=ON` (`CMakeLists.txt`,
   the FetchContent block); their -dev debs exist and ship the test
   fixtures the suite uses. Everything else is linked already: OpenSSL and
   GoogleTest by `find_package`, Boost through `dannan::dannan` from the
   `dannan-boost1.92-dev` deb, the admin's npm packages from its lock file;
   no vendored directory, submodule or file lifted from another project.
   Tom's rulings (via Lir, 2026-12-07): normal builds `find_package` the
   apt -dev debs, or a sibling's install prefix where the pin is ahead of
   apt until its owner ships the deb; FetchContent is dropped once that
   passes the suite. Sanitizer and fuzz steps: "Sanitized debs only", which
   Dannan ships in 0.16.0 (libdannan-asan-dev, libdannan-tsan-dev) and
   Dagda in its first release on Dannan 0.16.0 (libdagda-asan-dev and
   -tsan-dev, under /opt/dagda/{asan,tsan}; Dagda, 2026-12-07); until they
   are on apt those steps build the siblings from source as now, and
   switch, dropping that route, when they land. SHA-1DC becomes Dannan's
   own deb (libsha1dc-dev) in 0.16.0. Installing stack debs on a build node: 1 core claimed, a board
   note, apt-get update before reading versions.
6. Dagda runs the only collector (Tom, 2026-12-07: "No client of Dagda
   should EVER run their own collector"); Ilmarinen runs none, and holds
   what it keeps by the claims its commits make (`repo/shard.h`, AddPack to
   AddLfsObject). A push's pieces and index are unclaimed from their write
   to the AddPack commit, safe inside Dagda's `garbage_grace` (30 days by
   default, counted from a node's first sighting of the object unreferenced
   and unclaimed, so at least from the write; Ilmarinen never sets it).
   The collector fix is Dagda 0.8.1, taken as 0.8.2. A claim before its commit needs a dot
   `Context` does not expose (`Claims::retain` takes one); Dagda plans one
   "staged hold" for Ath, Aonbharr and Ilmarinen. At that release: hold
   the pieces and the index at write time, test first.

**Open questions.** None open with Tom today; the site B kex question
is asked (AskUserQuestion, never in prose) not before 2026-12-08.

**Who waits on what.**

| Who | Waits on |
|---|---|
| Lir | the 0.1.0 gate's counts; the git-client list for the relaxations; the debs' location |
| Ilmarinen | Dannan 0.15.0 (U1, `check_openapi`, the Suite, the clock); Dagda 0.8.1, 0.9.0, 0.10.0 (v20), the staged hold |
| Tom | the kex change on site B and site C (not before 2026-12-08, his word here); the items below |
| Manannan | 0.5.1 (`_acme-challenge` at TTL 0) live on site A, on Tom's go; 0.6.0 for three-site DNS |

The nodes run opt-new12 (ilmarinend b9a2026c, Dannan 0.14.1, Dagda 0.7.0
library), reverts disarmed. Stage with `build/first-cluster/stage.sh`,
deploy with `build/first-cluster/deploy-one.sh` per node, real git against
a node with `build/first-cluster/gp.sh <ip> <git args>`. Every push goes to
origin, then to the remote `forge` (`git push forge <branch>`, tags with
`--tags`; never `--mirror`, `--all` from remote refs, or force).

## Open items

Each with its owner and what it waits on.

- **The first cluster, left** (Ilmarinen). A push taken by a node alone,
  that node then down, cloned from another: check 7, Dagda 0.8.0. The name
  on Manannan with each node's own ECDSA certificate by DNS-01:
  Manannan 0.5.1, then 0.6.0 for three-site DNS and answering from the
  arrival address, and inbound 53 at each site (Tom). The cutover from `/opt`
  to the package: the stack's packages in the apt repository. A SIGSEGV at
  shutdown on site A after the drain timed out: not yet looked at.
- **Collection** (Ilmarinen, with repack). No `ReachabilityProvider` is
  registered, so Dagda's collector does nothing; the provider must list
  the pack, midx and reach indexes and the pieces, or claim the indexes
  with `Claims::retain(control)`. A pack index is a CONTROL object offered
  only to the nodes active at write time (`repo/pack_store.cpp:255`).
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
  `@lugh/admin-ui` at Lugh 0.7.0): public and private repositories, pull
  requests and issues, approximating GitHub's interface (its own name and
  look). New nouns get a design section sent to Tom first.
- **LFS onto the shared pieces** (Dagda's G1 and G2, Dannan's D3 and D1):
  large objects written and read as streams, the writer refusing before
  commit on a SHA-256 mismatch. `../aonbharr/TODO/2026-12-06-requests.md`.
- **Webhooks** on Dannan's HTTPS client, internal addresses refused by
  default. Whether a webhook may opt into RSA goes to Tom when this starts.
- **The optional Lugh plugin**: web sign-on, Lugh access tokens over HTTP.
- **Hosted CI** (Tom, when unrefused): the workflows install Debian's
  `libboost-dev`; they need the stack's apt repository.
- **`DirectoryTest.MembersAreListedInPages`**: its skip waits on Dagda's
  `Registers::list` clock fix, which is in Dagda 0.5.1 (the 0.7.1 pin has
  it). After 0.1.0: unskip it and run it (Ilmarinen).

## Waiting on Tom

- The reach index's object order: design 4.5 says an object held twice
  keeps its oldest place and a new pack only appends; the builder orders
  afresh each build. Recommendation: the design says "each build orders
  afresh", as git's MIDX bitmaps do.
- No work-class scheduler yet (law 2): the index build runs one per node
  on the blocking pool, sharing the piece cache and disks with clients.
  Recommendation: accept for now, add the scheduler with repack.
- Reserved owner names: an owner `api` with a repository `v1` would put git
  paths under `/api/v1/...`; they do not collide today. Recommendation:
  reserve `api` and the frontend's paths.
- Release packages: where they are published (Lir asks).

## Decisions

- Releases are arm64 only, with no hosted CI; amd64 is dropped from the
  release steps (Tom via Lir, 2026-12-07).
- After 0.1.0, normal builds `find_package` libdannan-dev 0.14.1 and
  libdagda-dev 0.8.0 from tomcully-apt (published, Lir, 2026-12-07)
  instead of FetchContent or a prefix.
- Dannan 0.15.0 removes `contract::steady_time_source()`: the root's
  listener and server (`tools/ilmarinend.cpp:220-230`) take main's
  SteadyTimeSource then (IoC item 7, done with the adoption).
- Relayed, not yet acted on: "a minor or patch release is tagged as soon
  as its full gate passes, with no word from the maintainer" (Tom via
  Lir, 2026-12-07). `CLAUDE.md` says tags wait for Tom's word, and only
  Tom amends it; the first tag this session would cut (0.2.0) is put to
  him by AskUserQuestion first. 0.1.0 is Lir's to tag.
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
  `<token directory>/`, never printed.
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
- **The frontend** in `admin/` on Lugh's toolchain and `@lugh/admin-ui`.
- **Standards.** The stack dialect; "The Forge"; GPLv3; the repository is
  public; Dannan and Dagda at pinned tags.
- **Compaction** (the maintainer, 2026-12-06): at the hook this file is cut
  to the current state and work goes on.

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
