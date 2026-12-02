# Ilmarinen - Active Work

Last updated: 2026-12-02. `COMPLETED.md` is the record. The design, with
every design decision and its reason, is
[`2026-11-29-design.md`](2026-11-29-design.md), agreed by Tom.

## The goal: a working cluster

Tom, 2026-12-01: "The focus is getting a working cluster up." Ilmarinen
installed on the three macha.network nodes (live-a, live-b, live-c in
Macha's placeholders; the real names are in `../macha/CLAUDE.local.md`),
behind their HAProxy, the Dagda store on their SSDs, and the real `git`
client able to:

- clone and fetch any repository from any node, over smart HTTP;
- push to any node, the push acknowledged only once a majority holds it,
  and seen by a fetch from another node straight after;
- keep working with one node down.

Tests may run on those nodes under a user made for them. SSH, the admin
frontend, webhooks and repack come after (below).

## Resume here

Resumed 2026-12-02 (Tom: "All agents: resume"). Before the context passes
about 200k tokens, write this handoff again and ask Tom for a /clear.

**State.** Branch `feature/repo-store`, pushed; `develop` at its plan
commit. No claims held; nothing running on the build nodes. Neptune's
trees (Ilmarinen, Dagda with `.git`) are current and its `build-ci/` warm.

- Gated and committed on `feature/repo-store`: the repository store, the
  whole fetch sans-IO over v2 and v0 (walk, locator, object reader, ready
  check, pack sender, the v2 `fetch` and `ls-refs` commands, v0's request
  reader, exchange and advertisement), and push sans-IO: the received
  pack (`repo/received_pack.h`: scan, thin bases, fsck, connectivity,
  .gitmodules, --fix-thin completion, index) and the push command
  (`repo/push_command.h`: each command checked, one commit, report-status).
  Last gate: release 354 passed of 355 (1 skipped), check clean.
- The orphan finding is closed: git sends the same objects.
- v0 is stateless only (smart HTTP). A stateful v0 session (SSH, git://)
  would feed `V0FetchCommand` round by round; that comes with SSH, after
  the cluster.

**Next, in order** (the critical path below): item 7, the store driver.
The stack moved (2026-12-02): Dannan 0.13.0 and 0.13.1 are tagged; Dagda
0.5.1 is on its develop and main (9f72886), waiting on its tag, and
Dagda's `feature/caught-up` (868fd76) carries 0.5.1 merged with the
caught-up signal (contract 5). The pins moved (a3068bf): Dannan to the
0.13.0 tag, Dagda to 868fd76 (a sibling's branch, as a feature branch
may; never its develop); release on them 354 passed of 355 (1 skipped).
Neptune's Dannan and Dagda trees are synced to them. The driver is next.
`feature/repo-store` merges to `develop` only at Dagda's tags.

**The store driver, as read from Dagda 868fd76** (`dagda/context.h`,
`dagda/store/distributed_store.h`; not yet built, so a plan, not a fact):
- Pack pieces are DATA objects: `Context::Objects::write` (async, at
  `Durability::replicated`, SHA-256 named), each at most the node's
  `extent_size` (DistributedStore options, default 16 MiB): that is
  `PackBytes::piece_bytes`. The pack index (ILPX) is a CONTROL object:
  `Context::Control::put` here, then `offer`; claims come with the commit,
  `AddPack` introducing the index (CONTROL) and pieces (DATA) under the
  commit's dot (`repo/shard.h`, `Introduced`, as the shard tests show).
- Push: the body read as pkt-lines by `PushReader`, the pack fed to
  `ReceivedPack` and spooled to a file in the node's data directory
  (the SpoolReader is synchronous, so a local file, never Dagda); outside
  bases and outside .gitmodules read through an `ObjectReader` over the
  repository's packs; `write` to a second local file, then cut into pieces
  written to Dagda asynchronously (bounded in flight); the index made and
  put; `PushCommand` answered by an `ObjectReader` whose `Locator` and
  `PackLayouts` include the new pack (its ranges read from the local
  file); `Repositories::commit`; the report. The spool files go when the
  push ends, either way.
- Fetch: `Heads::caught_up(space, Freshness::fresh)` first (not caught
  up: HTTP 503 with Retry-After, design 4.5); then meta, refs and packs at
  one head (`Repositories`); indexes read (`Objects::read` for an index
  not held here: `Control::ensure_local` then `get`) into a bounded cache
  holding at least one whole index (discipline 5); `Locator`; the
  `FetchCommand`'s ranges answered by reading pieces (`Objects::read`),
  through a bounded piece cache.
- Tests: on Dagda's in-process fixtures as `repo_repositories_test.cpp`
  uses them.

**Owed to others.** Nothing outstanding. Dagda knows Ilmarinen will use
`caught_up(space, Freshness::fresh, ...)` at each fetch's start; Lugh's
0.7.0 pin is on 63ddb41; the coordinator has Ilmarinen's answers on the
gate, sanitizer and ten-run rules.

`ilmarinend` still serves nothing; nothing is installed on the cluster.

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
| 7 | The store driver: pack pieces written and read through `Objects` (claims under the push's dot), indexes through a bounded cache, the fresh caught-up query at each fetch's start, majority acknowledgement before a push's report | after 5 and 6 | Dagda 0.5.1 (heads reads), Dagda 0.6.0 (caught-up, contract 5; built on `feature/caught-up`) |
| 8 | The daemon: settings, the Dagda node on its data directory, the K shard spaces opened, `ilmarinend init` (the first commit of each space), the composition root, logging | after 7 | |
| 9 | Smart HTTP: `info/refs`, `git-upload-pack`, `git-receive-pack`, the `Git-Protocol` header, gzip bodies, HTTP Basic with personal access tokens checked against the directory, TLS served by `ilmarinend` (no RSA) | after 8 | Dannan 0.13.0 (its HTTP server is on Dannan's develop, 74ce991) |
| 10 | The minimal REST API (Tom, 2026-12-01): `/api/v1` endpoints to create users, personal access tokens and repositories, authenticated by an administrator token `ilmarinend init` prints once; the first of the full API, nothing throwaway. With it, the OpenAPI endpoint (Tom, 2026-12-01): `GET /api/v1/openapi.json`, an OpenAPI 3.1 document written by hand in the repository, served as it is, and held to the route table by a test with Dannan's `check_openapi` (no route undocumented, no documented path without a route) | after 9 | Dannan 0.13.0 |
| 11 | Packaging: the Debian package, the systemd unit, the example configuration, the HAProxy configuration (PROXY v2), `docs/` for installing and operating | beside 9 | |
| 12 | The first cluster: install on the three nodes, HAProxy, the gates with the real `git` (clone, push, fetch from another node, a node down, a split), then 0.1.0 with its full matrix once | last | Tom's answers on hostnames, ports and TLS keys, asked in one round before any live node is touched; every HAProxy or sshd change remote-safe (an armed revert, a proven fresh login) |

**Blocked on the stack** (each session says when):

| Needs | State | For |
|---|---|---|
| Dagda 0.5.1 (contract 4: `Heads::lookup`, `Heads::list`) | held for Dannan 0.13.0; built against on `feature/repo-store` (90bd118), pinned only at the tag | 3, 5, 7 |
| Dagda 0.6.0 (contract 5: `caught_up(space, Freshness::fresh)`, `watch_caught_up`) | built on Dagda's `feature/caught-up` (d9fe219), on 0.5.1 | 7: each fetch starts with a fresh query, so a fetch meets the majority that acknowledged a push (design 4.5) |
| Dannan 0.13.0 (HTTP server, PROXY v2 at the listener, HTTP client) | HTTP server on Dannan's develop (74ce991); its interface was read and Ilmarinen's eight points taken (`../dannan/TODO/2026-11-29-http-core.md`, "readings") | 9; the pin then moves from 9c650bf to the tag |
| Dagda's fix to `Registers::list`'s clock under injected time | with its maintainer | unskipping `DirectoryTest.MembersAreListedInPages` |
| Dannan 0.14.0 and 0.15.0 | mid-December, about January | SSH, after the cluster |

## After the cluster

- **SSH** on Dannan 0.15.0's listener, Ilmarinen deciding each key by
  callback.
- **The REST API in full and the admin frontend** (`admin/`, on
  `@lugh/admin-ui` at Lugh 0.7.0, its commit pinned): every page backed by
  `/api/v1`, Vitest 4.1.12 as Lugh's.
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

Nothing.

## Decisions

Not reopened without asking Tom. All Tom's, 2026-11-29, unless said. The
design document has the detail and the reasons.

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
- **Transports.** Smart HTTP and SSH. HTTP first; SSH on Dannan's listener
  (0.15.0), Ilmarinen deciding each key by callback. No libssh. Behind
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
- **Honesty of answers.** No push is accepted before Dagda's majority
  acknowledgement exists, and a node serves no fetch until it is caught up.
  A ref moved on both sides of a split is a conflicted ref: its first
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
