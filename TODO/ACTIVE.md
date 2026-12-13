# Ilmarinen - Active Work

Last updated: 2026-12-11. `COMPLETED.md` is the record; git history has
everything cut from here. The design, with its reasons, is
[`2026-11-29-design.md`](2026-11-29-design.md), agreed by Tom.

The goal (Tom, 2026-12-01): a working cluster on the three live
nodes behind their HAProxy, the real `git` cloning, pushing and fetching
through any node, any node down. It runs today on smart HTTP; SSH is next.
The nodes, their addresses and Tom's answers are in `CLAUDE.local.md`.

## Resume here

**In progress (2026-12-13, 0.1.1 release, Lir's fresh yes):** 0.1.1 is
tagged: the squash c85095c on develop, main fast-forwarded to it, the
annotated tag on it; develop, main, the tag and `feature/upgrade-claims`
pushed to GitHub and to the forge (git.tomcully.com), which is a carbon
copy of GitHub. The cluster gate is the record (Lir): check exit 0 and
release 585 passed, 1 skipped on 3971a08 (the same tree outside TODO/);
TSan, ASan and `-fsigned-char` on 7e5b40a. The debs, from the tag with the
suite inside: arm64 built on a build node from a fresh clone, 585 passed, 1
skipped, lintian's one warning `no-manual-page` (accepted for 0.1.1,
Decisions), staged unsigned with NOTES in
`tomcully-apt/incoming/ilmarinen/0.1.1/`. amd64: run 49126653688 of
`.github/workflows/packages.yml` (84871d3 on develop: the pinned Dannan and
Dagda installed before build-dep, and the warning let through for 0.1.1
alone); runs 49124138768 (build-dep took Dannan 0.15.0) and 49126535466
(cancelled for the lint step) came before it. Next: its artifact into
staging, then both pairs of sums and its in-build count to Lir. GitHub's CI
and CodeQL are disabled_manually: left as they are while Lir asks Tom.
Rehearsal and deploy on Lir's word, the deploy on Tom's.

**Next for Lir, one report (asked 2026-12-13):** why and when CI and
CodeQL were disabled (2026-12-10 18:32Z, Decisions: the failure emails and
charges; every job failed configuring Dannan from source), their last runs
(ci.yml 48609811221 and codeql 48593149349, both failures), and whether
ci.yml's steps pass on c85095c: check, release, clang, coverage and admin
are running once, cold, on a claimed build node (results in
`build/ci-steps-c85095c.out` and `build/gate-<step>.out`). Name the steps
only GitHub can run. Done that day and told to Lir: 0.2.0 needs no
0.16-only feature; `feature/repo-store` pushed to both remotes;
`feature/figures` deleted locally. The stray branches named HEAD come
from the git client (Decisions).

**Resumed** (Tom, 2026-12-13, directly: "all work resumes", ending the
stop of 2026-12-11). Lir's word the same day: Dagda 0.8.5 is tagged and
on apt, so 0.1.1's repin to Dagda 0.8.5 and Dannan 0.14.2 and its full
gate start now, once, on a claimed build node: the suite, TSan, ASan and
`-fsigned-char` once each, and the input read of the changed files; counts
to Lir. Packages, the rehearsal and any live step each wait for Lir's word,
the deploy for Tom's. Before the rehearsal Lir wants where the refill
command (701370f), `feature/figures` (af0d005) and the
`author-chain-broken` step stand. The live forge is as the stop left it.
Cut off by the stop and not taken up again without Lir: the read of the
pushes of 12-11, the bench, check 4 (Tom declined the token question).

**0.1.1's gate passed** (2026-12-13, 7e5b40a on `feature/upgrade-claims`,
one build node at -j 2, every step cold): check clean; release, TSan, ASan
and `-fsigned-char` each 585 passed, 1 skipped (`MembersAreListedInPages`,
as before), with no sanitizer report. `-fsigned-char` was the release step with
`CXXFLAGS=-fsigned-char` in its own build directory, against the installed
libraries, since `ci.sh` has no such step. Input read of 0.1.0..7e5b40a:
the one new outside input is `expect` on `GET /api/v1/node/peers`, read
once, whole, 1 to 1000; the two new POSTs read no body; all four routes are
administrators' only. Finding for Lir, not changed: refill lists its
missing objects and unlisted packs whole (bounded by names already held),
where claims caps `unclaimed_ids`; proposed for 0.2.0. Counts, the finding
and the post-quantum inventory (Open items) went to Lir the same day. Now
waiting on Lir: the 0.1.1 tag, its merge to main and its packages each need
a fresh yes (Decisions); 0.2.0 releases on Dannan 0.15.0 and Dagda 0.9.0
unless it needs a 0.16-only feature (Decisions).

**The single focus** (Tom via Lir, 2026-12-07): get up to date with the
latest Dannan and Dagda. No other development, feature/ssh included, until
then; the forge and the tokens other sessions ask for are still run here.
Cluster priority Dannan, Ilmarinen, Dagda, Manannan; Tir ML takes spare
cores and yields; every step runs at -j 2 or waits in the queue.

Tom, 2026-12-10, directly: continue autonomously, commit and push as
necessary, interactive questions when one is needed.

**In progress, in order.**
1. 0.1.1 ("Next", 0): everything that can be checked on Dagda 0.8.2 passes.
   It ships on Dagda 0.8.5 (Decisions) and Dannan 0.14.2 in one repin (Lir,
   2026-12-11); nothing is repinned until Lir says they are tagged and
   staged, and that word starts the repin and the full gate.
   Lir has read and approved the rehearsal script, to run on a claimed build
   node once 0.1.1's packages exist, with the Docker check below added; later
   changes to it go to Lir as changes only. Until then no live node is read.
   Meanwhile, in order:
   - the refill command (Decisions), Dagda's figures in
     `GET /api/v1/node/peers` and the log line for the HTTP server's own 503
     answers are on `feature/upgrade-claims` (now 8a2c33c: since the tests
     below, changed only in the check step's count, hosted CI's pins and the
     install guide), on the forge and not
     on GitHub: their tests pass under TSan and ASan on Dagda 0.8.2
     (`COMPLETED.md`, 2026-12-11). No merge before the full gate on Dagda
     0.8.5 and Dannan 0.14.2. No test starts a serving daemon, so the
     rehearsal's `full` checks on a running node that `figures` has every
     value and that each 503 of a full server is in the log;
   - **a restored node can lose acknowledged writes, its own and other
     nodes'** (Dagda, 2026-12-11, run; the upgrade document, "How long a
     backup stays good"). The mark `author-chain-broken` prevents it, shown by
     Dagda on 0.5.0, 0.7.0, 0.8.2 and 0.8.5's code; it was already in our
     steps. The fault is Dagda's, whose own guard comes in 0.8.6; nothing is
     built round it here. The rehearsal shows both, with the mark and without
     (`repeat`, the rehearsal's 12). No live node is restored from a backup or
     a disk snapshot without asking Lir;
   - the rehearsal script: Lir has approved `piece`, `alone`, `count` and
     the visit command as they stand (2026-12-11). `lost` now also
     makes the restored node's claims and requires `complete` from all three
     before PASSED; with that the script was approved whole, and runs when the
     packages exist and Lir says so. With `full`, `repeat` and the writes after
     a restore added, Lir approved it whole again on 2026-12-11 (sha256
     50461a146ff2; dry run 70 of 70, stand-ins only); any later change goes
     to them as a diff. One was accepted and applied that day (now
     e1220189d16e): `up` makes the DATA directory, without which `init` never
     comes up, and `seed` waits until every node knows the new repositories.
     The dry run, repeated on the changed script, passes 70 of 70 and covers
     neither step, so **these two changes have had a syntax check only**. It takes three throwaway clusters: the upgrade's, and
     one for each `bare` run. A `bare` that loses nothing on the live files
     is a finding for Lir and Dagda, not a case to change and repeat. `visit.sh`
     without its two repair counts is accepted. `full.py` passes
     against a stand-in HTTPS server on a build node and fails against three
     bad ones; it has not met a real node.
     Nothing has run on
     a cluster; the visit and a live count wait for Lir's word, and the exact
     command of the count goes to Lir first;
     If the refill names another number of objects after the stores were
     emptied than before, the rehearsal stops, both answers and the node's
     state are kept, and the heads are compared space by space;
   - Git LFS copies and owed counts cannot be read on the live build, so the
     upgrade ends with the refill at every node, and all backups and stores
     are kept until it has passed (Decisions).
   0.1.0 is tagged and served by apt for arm64, not deployed.
2. Every merge from now on (Tom's order of 2026-12-10, through Lir): what is
   on GitHub is on the forge too, and a branch wholly merged into develop or
   main on both servers is deleted from both, by name, its tip written in
   `COMPLETED.md` first. A squash-merged branch goes the same way
   once its content is shown to be in develop, its whole diff and not its
   name; where that cannot be shown it is kept (Tom, through Lir). A refused
   deletion or a missing repository on the forge, of any project, is told
   to Lir.

**The live upgrade** goes from Dagda 0.7.0 straight to the version 0.1.1
ships on (Decisions, 2026-12-10). All Dagda has answered, the order, the
rehearsal and what is to settle are in `2026-12-10-dagda-upgrade.md`.

**Next, in order** (each its own pin, fix by cause, gate and release):
0. 0.1.1, a patch: check and release, with TSan and ASan on the new tests.
   Its code, tests and documents are on the local branch
   `feature/upgrade-claims` (`build/wt-claims`, develop merged in), kept off develop
   so develop holds nothing compiled ahead of the gate; what it holds and
   how it was checked is in `COMPLETED.md`, 2026-12-10. Left:
   - the repin, hosted CI's pins with it, the runtime packages named at the
     same version as the -dev ones (apt takes the newest runtime otherwise,
     and the -dev package refuses it); Dagda's interfaces and the
     upgrade document read again against the tag;
   - `ci.yml`'s jobs run again in clean containers
     (`build/hosted-ci.sh`). CodeQL runs only on GitHub;
   - `LLMS.yaml`: read whole against the release, `project.checked_against`
     set, the link to Dagda's "Store contract" confirmed against its tag,
     Dannan's manifest linked if it has one by then, the checker run
     (`build/llms-check/venv`, LLMS.yaml's `checker/check.py`);
   - the gate and the package. The gate runs from a tree with its `.git`:
     `check` read nothing without one, and passed; it now prints its file
     counts and fails on none (feature/upgrade-claims, a723bef). The fuzz
     step runs once within it, its target count recorded (Lir, 2026-12-11);
   - the rehearsal of that package (`build/rehearsal/rehearsal.sh`,
     gitignored, not run yet), a restore included: no tag before the
     restore steps work;
   - merge, tag, the package staged and its sha256s to Lir; then the deploy
     goes to Tom;
   - the workflows enabled once 0.1.1 lands, its packages being on apt: the
     first run on develop is watched, then the one on main, and Lir told.
1. Check 7 (`2026-12-03-operational.md`, contract 8's `Control::copies`,
   test first) and the `MembersAreListedInPages` unskip (report to Dagda if
   it fails). Before any API calls `set_member`, `remove_member`,
   `set_access` or `remove_access` (nothing but tests does today), each
   commits on the condition that its register still reads as it was read
   (`at(version)`, as `update_user` does), test first (Lir, 2026-12-11).
   The copy census reads Git LFS files too, which it leaves out today
   (`repo/copy_census.h`), so that before a node goes an operator can read
   whether it holds a file alone (Lir, 2026-12-11).
   A maintenance run that takes no lease says why, with a test for each
   (`repo/maintenance.cpp`, Lir, 2026-12-11): its warning says "taken N
   times" though every claim was refused, and a lease held elsewhere writes
   no line at all; that line names the holder and the epoch.
2. Dannan 0.15.0 with Dagda 0.9.0 (0.16.0 only for a feature only it has): the Suite built once
   in the root as `crypto::openssl::StandardSuite()` (ML-DSA-65, handshake
   v3) and passed to `Node(io, suite, config)` and `run_node_program`; the
   listener and server take main's SteadyTimeSource
   (`steady_time_source()`, `system_wall_clock()` and their defaults are
   removed, Dannan b4f9240: `ilmarinend.cpp:220-230` builds both); `check_openapi(document, router,
   prefix)`; the TLS relaxations; OpenSSL 3.5 as the floor in our
   `find_package` and `debian/control` (Dannan 5f3ee35);
   `Objects::register_migration_consumer("ilmarinen")` once per node. The
   node upgrade at all three sites: `dannan-custody upgrade` (custody v2),
   CA and node certificates re-issued, the cluster id changed (SHA-384).
   Ilmarinen seals nothing, so `derive_local_v1` is not used.
3. Dagda 0.10.0, the v20 cut (contract 9, 48-byte ids): the id rewrite,
   then `migration_done("ilmarinen")`.

**Waiting behind the focus** (not started until it is done):
- SSH for 0.2.0 on feature/ssh (`TODO/2026-12-07-ssh.md`): done to
  `ssh::Sessions` (45ee637, release 617 passed). Remaining, on Dannan
  0.15.0's U1 (`Client::upgrade` stays in it; D6's streaming client is not
  needed): the internal endpoints, the `KeyDirectory` adapter,
  `ilmarinen-ssh`'s main and `serve`, the package, gate 8, 0.2.0, tagged on
  its full gate (Decisions).
- Link dependencies, never copy them (Decisions, 2026-12-07): the sanitizer
  and fuzz steps move to the sanitized debs when they land (Dannan 0.16.0: libdannan-asan-dev,
  libdannan-tsan-dev, libsha1dc-dev; Dagda's first release on 0.16.0:
  libdagda-asan-dev, -tsan-dev under /opt/dagda/{asan,tsan}). Installing
  stack debs on a node: 1 core claimed, a board note, apt-get update first.
- The staged hold: Dagda runs the only collector (Decisions); a push's
  pieces and index are unclaimed from write to AddPack, safe inside
  `garbage_grace` (30 days from a node's first sighting). At Dagda's
  "staged hold" release: hold them at write time, test first.
- The IoC items (Open items).
- Reserved owner names: `api` and the frontend's paths (Decisions).

**Open questions.** None open with Tom.

**Who waits on what.**

| Who | Waits on |
|---|---|
| Ilmarinen | Dagda 0.9.0, the staged hold |
| Ilmarinen | Dagda 0.8.5 tagged and staged for arm64; its collector test; no worse than 0.7.0 for our data; its two tests of a replaced disk |
| Ilmarinen | Lir: one word for the repin and the full gate on 0.8.5; the release note's sentence on the limit |
| Tenkai | repositories renamed on the forge, which it cannot do yet (Decisions); its token is agreed |
| Manannan | 0.5.1 (`_acme-challenge` at TTL 0) live on site A, on Tom's go; 0.6.0 for three-site DNS |

On site A, site B and site C Mimir holds tomcully.com's only live
data, in memory: never restart two of those nodes, or two Mimir services,
at once; pin every package not meant to move, and run `apt-get -s` first
(Lir, 2026-12-10).

The nodes run opt-new12, from commit 62e8e03 (ilmarinend b9a2026c, Dannan 0.14.1, Dagda 0.7.0
library), reverts disarmed. Stage with `build/first-cluster/stage.sh`,
deploy with `build/first-cluster/deploy-one.sh` per node, real git against
a node with `build/first-cluster/gp.sh <ip> <git args>`. Every push goes to
origin, then to the remote `forge` (`git push forge <branch>`, tags with
`--tags`; never `--mirror`, `--all` from remote refs, or force).

Nothing that restarts Mimir on the three live nodes is done until a
fixed Mimir release is out and Lir says so: no reboot, and no package work that
could restart its service (Lir, 2026-12-10). The hold on ilmarinend's own
restart is lifted: neither Ilmarinen nor Dagda uses Dannan's agreement. The
rehearsal covers the rolling restart, and it and
the deploy check that Mimir's start time on each node did not change.

## Open items

Each with its owner and what it waits on. Every planned feature here is in
0.2.0, the minor after 0.1.1, unless descoped (Decisions: plans look one
minor ahead), at full size with no further cuts. Out of 0.2.0, each
holding for the release it needs (Tom via Lir, 2026-12-13: "if they need
functionality that isn't there, they hold. If they can build on 0.15.0,
they should, now"):

- the admin kit's token scheme (Dannan 0.16.0);
- **Dagda v20** (the Dagda release after 0.9.0);
- **The optional Lugh plugin** and step 5 of the Tir Admin plugin, the
  API's CORS and Lugh bearer tokens (Dannan 0.16.0). Steps 1 to 4 and 6
  stay in 0.2.0.

- **Post-quantum in 0.2.0** (Tom via Lir, 2026-12-13: "move all encryption that we control both ends of, and all certs we run, to PQE ASAP with minimal fallbacks, then retire the fallbacks"), on Dannan 0.15.0 and Dagda 0.9.0. Inventory, read from the code on 2026-12-13, goes to Lir after 0.1.1's gate counts:
  - Node to node, and the Dagda store at rest: both ends ours, all Dannan's and Dagda's; it goes post-quantum with their 0.15.0 and 0.9.0, and Ilmarinen has no crypto of its own there.
  - The HTTPS listener (smart HTTP, REST API, LFS, admin UI; `node/settings.h` https.tls.*): the clients are the standard git client and browsers, which we don't control. Offer X25519MLKEM768 first; the X25519 fallback is a named Relaxation that warns on every use and can be refused, retired once the clients carry the hybrid. Dannan 0.15.0's `listen::TlsTuning` takes the groups (the Suite's by default) and `Stream::group()` gives the per-client count for the retirement. The certificate is the public WebPKI ECDSA one, because no public CA issues ML-DSA: an external case.
  - SSH (feature/ssh, not yet released): the clients are standard OpenSSH. Key exchange is mlkem768x25519-sha256 only; user keys are the users' Ed25519 or ECDSA; the host key is Ed25519 under the host CA, because OpenSSH has no ML-DSA host keys: an external case until it does.
  - Not encryption, so not in scope: token digests (SHA-256), git object ids (SHA-1 or SHA-256, git's format), push certificates (refused).
- **ilmarinend.8** (Ilmarinen, 0.2.0): a hand-written manual page from `--help`, installed by the package, so lintian is clean again.
- **admin/ as a Tir Admin plugin** (Ilmarinen, 0.2.0; Lir 2026-12-13): admin/ onto tir-admin-ui in the common shape (`lir-develop-cluster/TODO/2026-12-13-admin-plugins.md`); the admin API's auth through Dannan's port, `ilm_` tokens kept for git, 401's code from unauthenticated to unauthorized.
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
- **The admin UI split into a Tir Admin plugin**, still working standalone
  (Tom's order to every suitable project, through Lir, 2026-12-11;
  Ilmarinen). Nothing starts before 0.1.1 is deployed. `admin/` has two
  screens today (`Home`, `NotFound`), so this comes before the screens of the
  item above, which are then written once for both. Detail: `docs/plugins.md`
  and `spike/service/` in tir-admin; `docs/using.md`, `components.md` and
  `moving-from-lugh-admin-ui.md` in tir-admin-ui.
  1. `tir-admin-ui` from GitHub at an exact tag (0.1.5 is the newest) in
     place of the `@lugh/admin-ui` that `tools/fetch-admin-ui.sh` fetches
     into `admin/vendor/`; the script goes, and `CONTRIBUTING.md`,
     `README.md` and `tools/ci.sh admin` with it. Only what is Ilmarinen's
     own stays here; what another service would use is offered to the
     library.
  2. The screens in one table of route objects, without React Router's
     framework mode (`react-router.config.ts`, `app/routes.ts` and
     `@react-router/dev` go), the API client and the event source handed in
     at the root.
  3. Two entries on that table: the standalone page, and a plugin built as
     one self-contained ES module.
  4. `ilmarinend` serves `/.well-known/tir-admin.json` and the module.
  5. The API: CORS for the console's origin, Lugh bearer tokens, its own
     scope required on every route, step-up by RFC 9470. CORS is Tom's rule
     for every API and comes from Dannan's HTTP core, never written here.
     Waits on Dannan 0.16.0 (CORS and bearer tokens) and on Lugh's plugin
     working in the real console. The tokens are part of the optional Lugh
     plugin below: without Lugh, Ilmarinen still builds and serves, and the
     standalone page signs on with its own accounts.
  6. Tests: the same screens standalone and mounted as a plugin.

  Steps 1 to 3 need nothing from the server. The plugin has the
  administrator's screens only; the forge's own pages (repositories, pull
  requests, issues) stay on the standalone site, since the console
  administers services and a forge is used by people who administer none
  (agreed with Lir, 2026-12-11).
- **LFS onto the shared pieces** (Dagda's G1 and G2, Dannan's D3 and D1):
  large objects written and read as streams, the writer refusing before
  commit on a SHA-256 mismatch. `../aonbharr/TODO/2026-12-06-requests.md`.
- **Webhooks** on Dannan's HTTPS client, internal addresses refused by
  default. Whether a webhook may opt into RSA goes to Tom when this starts.
- **The optional Lugh plugin**: web sign-on, Lugh access tokens over HTTP.
- **`DirectoryTest.MembersAreListedInPages`**: its skip waits on Dagda's
  `Registers::list` clock fix, which is in Dagda 0.5.1 (the pin has it). After 0.1.0: unskip it and run it (Ilmarinen).

## Waiting on Tom

Nothing open; every question goes by AskUserQuestion.

## Decisions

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
