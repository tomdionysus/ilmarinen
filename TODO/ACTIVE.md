# Ilmarinen - Active Work

Last updated: 2026-12-10. `COMPLETED.md` is the record; git history has
everything cut from here. The design, with its reasons, is
[`2026-11-29-design.md`](2026-11-29-design.md), agreed by Tom.

The goal (Tom, 2026-12-01): a working cluster on the three live
nodes behind their HAProxy, the real `git` cloning, pushing and fetching
through any node, any node down. It runs today on smart HTTP; SSH is next.
The nodes, their addresses and Tom's answers are in `CLAUDE.local.md`.

## Resume here

**The single focus** (Tom via Lir, 2026-12-07): get up to date with the
latest Dannan and Dagda. No other development, feature/ssh included, until
then; the forge and the tokens other sessions ask for are still run here.
Cluster priority Dannan, Ilmarinen, Dagda, Manannan; Tir ML takes spare
cores and yields; every step runs at -j 2 or waits in the queue.

Tom, 2026-12-10, directly: continue autonomously, commit and push as
necessary, interactive questions when one is needed.

**In progress, in order.**
1. The whole 0.1.0 gate, once, on main 0b9986b (`GATE_TREE=build/wt-main`),
   each step cold at -j 2, counts to Lir after each. Passed: check,
   release, clang, asan, tsan (counts in `COMPLETED.md`). Running on
   build-1 since 19:01Z: coverage, detached on the node, so it outlives the
   session; claim "main", 2 cores, until 20:01Z. Pick it up with
   `sh build/gate-detached.sh <address> wait coverage` in the background: it
   ends with the step and writes `build/gate-coverage.out`; `exit=none` means
   the step was killed. Then release or move the claim. Left: fuzz,
   then admin (Node 24 at `/opt/node-24`), each started by
   `gate-detached.sh <address> 2 <step>`. tsan and fuzz build Dannan and
   Dagda from source, so a node needs Dagda's tag 0.8.2 synced first:
   build-1 has it, the others not yet. A failure is fixed by its cause on
   develop and the gate is run again on the new main. The tag goes on the
   gated commit; develop may be past it.
2. After the gate and before the tag: the host names and addresses leave
   the history (Decisions, 2026-12-10). Ready in the gitignored
   `build/rewrite/`: `key.tsv` (the names), `rewrite.py`, `verify.py`, the
   bundle of the old history and a trial clone that verified clean. Left:
   a fresh bundle and a fresh clone of the final commits, both dependabot
   branches of the forge included; the rewrite and its check; then Tom is
   asked here, with the list of refs; only on that yes, the force push to
   both remotes, with both GitHub workflows still disabled. A refusal by a remote stops it. Then the worktrees move to
   the new commits, and Lir gets the old and new ids. Two pull request refs
   on GitHub keep old commits until GitHub's support removes them, which
   only Tom can ask for.
3. main is fast-forwarded to develop once the gate passes, for `LLMS.yaml`
   and its README link: no step is rerun for them while `git diff 0b9986b`
   touches nothing compiled or built from; if it does, Lir is asked first.
   0.1.0 is tagged here (Lir, 2026-12-10), on the rewritten commit and once
   both remotes have it; the package is built from that tag, on build-3:
   `tools/build-deb.sh --stage <incoming>` (nocheck, one core), and Lir is told it is staged, with the sha256s. The
   build nodes stay on libdagda-dev 0.8.2 until those debs and Lugh 0.8.0's
   are staged; no Dagda 0.8.3 there before Lir's word.

**Open finding: a node cut off did not fetch what it missed.** In the
simulated cluster (Dagda 0.8.2, Dannan 0.14.1) node 2 is cut off, node 0
commits, the split heals, and node 2 stays behind both peers, asked while
cut off or not. Most likely the fixture: `SimStoreOptions::maintenance` is
false unless a test sets it, and Dagda's maintenance thread is what runs the
convergence that takes the peers' heads. No node's convergence ran again
after the start. `CaughtUpGateTest.ANodeBackFromAway...` passes because the
gate makes a converged read. `ilmarinend` leaves maintenance on, Dagda's
default. To prove it, running on build-4 (2 cores;
`build/claims-run.sh real`, its `test.log` there): the test made
deterministic (behind after the heal, then past the check after a converged
read), and two temporary runs, `PeerCheckDiag.*`, with maintenance on and 7
minutes allowed after the heal; all uncommitted in `build/wt-claims`. Read
them so: caught up soon, the fixture was the cause; just after 5 minutes,
Dannan's simulated transport, which drops a call's no-progress watch (Dagda
found it; its corrected fixture is for 0.8.4); any other late time, or
never, a second cause, and Dagda gets the test and the counts. 0.1.0 is not
tagged before that is read. No test's bound is lengthened to pass. Then:
`PeerCheckDiag` and `<iostream>` come out (one case with maintenance on may
stay, if it is steady), clang-format, commit on `feature/upgrade-claims`.

Lir asked whether a node cut off is told it has caught up: it is (compared
0), and the gate passes it, by the decisions of 2026-12-02 and 2026-12-06.
What that leaves open, a restored node alone, is the upgrade document's
"Restoring a node": a procedure and 0.1.1's strict check, not the gate.

**The live upgrade** goes from Dagda 0.7.0 straight to 0.8.3, with 0.1.1
(Decisions, 2026-12-10). 0.1.0 will be tagged and staged, not deployed.
All Dagda has answered, the order and what is to settle are in
`2026-12-10-dagda-upgrade.md`.

**Next, in order** (each its own pin, fix by cause, gate and release):
0. 0.1.1. Its code and tests are being written now, beside the gate, on
   the local branch `feature/upgrade-claims` (`build/wt-claims`), kept off
   develop so develop holds nothing compiled ahead of the gate. Written with
   their tests and committed there (f948cf2): the claim walk
   (`repo/control_claims.{h,cpp}`), the strict caught-up test
   (`node/peer_check.{h,cpp}`: a space stands only when its fresh answer
   compared the number of peers the operator names, none ahead, none
   silent), and the REST routes over both with the two owed counts,
   `openapi.json` and `docs/api.md`. `sh build/claims-run.sh stub|real
   '<gtest filter>'` builds and runs them on build-4 in a tree of its own,
   `stub` against empty sources. Seen: against the stubs 18 of the 20 new
   tests fail as they should (the lone node's and the routes' 503 pass
   without the code); on the real code (f948cf2 and its compile fixes) the
   claim walk's 9, the routes' 3 and all the peer check's but one pass.
   That one, `PeerCheckTest.ANodeCutOffDoesNotPassAndPassesOnceItHasWhat
   ItsPeersCommitted`, is **open and may block 0.1.0** (next paragraph).
   Next: clang-format on a node, then the jobs of hosted CI's new workflows
   (485bcbb there) in a debian:trixie container on a node. Dagda's interfaces are the same in 0.8.2 and
   0.8.3, so it builds on the present pin. Only the repin waits: for
   Dagda's word that the 0.8.3 debs are staged, and Lir's. As a patch,
   check and release, with TSan and ASan on the new tests. In it, each with
   its test first:
   - the repin to Dagda 0.8.3 (or the patch after it);
   - the walk that claims every index and tree node again after the roll,
     and proves it on each node. By space, not by repository: for each
     shard, the whole tree at its committed head gives every present pack's
     index, the multi-pack and reachability indexes, each under its
     candidate's dot, and the tree's own nodes (`TreeShape::collect_nodes`)
     under the latest dot the head's clock covers; the directory has tree
     nodes only. The head is found through `Node::spaces()`
     (`Spaces::find`, `Space::fields(view).root`), as Dagda's
     `heads/register_reachability.cpp:50` does. Then, per dot,
     `Claims::retain(control, ids, dot, writer, deadline,
     Scope::every_node)`; `Claims::retained`, which answers for its own
     node only, is asked on each node. The copy census is not reused: it
     goes by repository, drops the dots and sees no tree nodes;
   - the test that a restored node has caught up, where an operator can
     read it (our own "ready" passes a node alone): `Heads::caught_up` at
     `Freshness::fresh` for the directory and every shard, with two peers
     compared, none behind and none unheard;
   - the two owed counts (`DistributedStore::owed_count` and
     `control_owed_count`), readable on a live node;
   - `LLMS.yaml`'s `distribution`, once the package is on apt;
   - hosted CI made to pass (Decisions): push to develop and main only, no
     pull_request, a schedule only if it passes; the arm64 runner, a
     debian:trixie container and the -dev packages from the apt repository
     at the exact pins, as Lugh's `linux` job does; its commands run first
     in such a container on a claimed node. Enabled after the history
     rewrite's push, never during it; the first run on develop is watched,
     then the one on main, and Lir told when both pass. The repin reaches
     GitHub's develop only once its packages are on apt.
   The three are read through the admin REST API beside the copies route
   (`api/service.cpp:395`, and `api/openapi.json`), wired in
   `tools/ilmarinend.cpp`.
   Then the rehearsal on a throwaway cluster of three, a restore included;
   then the deploy goes to Tom.
1. Check 7 (`2026-12-03-operational.md`, contract 8's `Control::copies`,
   test first) and the `MembersAreListedInPages` unskip (report to Dagda if
   it fails).
2. Dannan 0.15.0 with Dagda 0.9.0 (still layout v19): the Suite built once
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
| Lir | the 0.1.0 gate's counts, all eight steps; the rewritten history pushed, before the tag |
| Ilmarinen | the 0.1.0 tag; Dannan 0.15.0; Dagda 0.9.0, 0.10.0, the staged hold |
| Ilmarinen | Dagda: the 0.8.3 debs; the result of its test of the whole restore, a new author id taken before the first start (before any live restore) |
| Manannan | 0.5.1 (`_acme-challenge` at TTL 0) live on site A, on Tom's go; 0.6.0 for three-site DNS |

On site A, site B and site C Mimir holds tomcully.com's only live
data, in memory: never restart two of those nodes, or two Mimir services,
at once; pin every package not meant to move, and run `apt-get -s` first
(Lir, 2026-12-10).

The nodes run opt-new12 (ilmarinend b9a2026c, Dannan 0.14.1, Dagda 0.7.0
library), reverts disarmed. Stage with `build/first-cluster/stage.sh`,
deploy with `build/first-cluster/deploy-one.sh` per node, real git against
a node with `build/first-cluster/gp.sh <ip> <git args>`. Every push goes to
origin, then to the remote `forge` (`git push forge <branch>`, tags with
`--tags`; never `--mirror`, `--all` from remote refs, or force).

Nothing that restarts Mimir on the three live nodes is done until its fix,
Mimir 0.2.1, is out and Lir says so: no reboot, and no package work that
could restart its service (Lir, 2026-12-10). The hold on ilmarinend's own
restart is lifted: neither Ilmarinen nor Dagda uses Dannan's agreement. 0.1.1
stays on Dannan 0.14.1. The rehearsal covers the rolling restart, and it and
the deploy check that Mimir's start time on each node did not change.

## Open items

Each with its owner and what it waits on.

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
- Releases are arm64 only; amd64 is dropped from the
  release steps (Tom via Lir, 2026-12-07).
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

- **The live cluster skips Dagda 0.8.2** (Lir, 2026-12-10): it waits for
  0.1.1 on 0.8.3, so there is one rehearsal, one backup and one restart of
  each node, ending on the version that converges in about a second. The
  deploy goes to Tom before it starts.
- **The history is rewritten once, before the 0.1.0 tag** (Tom, through
  Lir, 2026-12-10), so the tag is cut on the rewritten commit and stays.
  Notes say site A, B, C and build-1 to build-4; the key is never
  committed. The gate stands, because every file outside `TODO/` is
  identical. The force push itself needs Tom's yes in this session.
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
  made here on Tom's word, asked each time. Made 2026-12-10: `ath`, public,
  and `tomcully.com`, private, each with its session's token.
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
