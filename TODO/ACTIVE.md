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
- push to any node, the push acknowledged by that node and seen by a
  fetch from another node straight after;
- keep working with any nodes down: no node is special, and the only node
  working accepts every write (Tom, 2026-12-02).

Tests may run on those nodes under a user made for them. SSH, the admin
frontend, webhooks and repack come after (below).

## Resume here

Resumed 2026-12-02 (Tom: "All agents: resume"). Before the context passes
about 200k tokens, write this handoff again and ask Tom for a /clear.

**State.** Branch `feature/repo-store`: the Dagda pin moved to b2d6ca3
(9cef58e) and item 10, the REST API (committed after it; see COMPLETED.md
for its gate). Both are committed locally; the push was refused by the
session's permission check and waits on Tom. `develop` at its plan commit.
No claims held.

- Gated and committed on `feature/repo-store`: items 3 to 9, item 11's
  files, and now item 10.
- The REST API (`api/service.h`, `api/model.h`): users, tokens (made and
  revoked), repositories (made and read), `GET /api/v1/openapi.json`
  served as written in `ilmarinen/api/openapi.json`; `docs/api.md`.
  `ilmarinend init` makes the administrator (`init.admin`) with one
  `admin` token, printed once on standard output. `https.public_url` gives
  the clone URLs.
- Smart HTTP and packaging as before (`http/`, `auth/`, `access/`,
  `debian/`, `deploy/`, `docs/install.md`). The package is not built yet:
  it needs `libdagda-dev` 0.6.0.

**Waiting on Dagda:**
- The push with one of three nodes cut off: at b2d6ca3 two of the three
  cases are acknowledged; the third (node 2 cut, the commit on node 0)
  still runs to the 300 s call deadline. Dagda reads it as maintenance's
  survey of the peers, made one peer at a time under the space's mutation
  lock; its fix (`feature/bounded-survey`, every survey asks all peers at
  once, 2.5 s each) is building. Dagda names the develop commit; then move
  the pin, unskip `ServeTest.APushIsAcknowledgedWithAnyOneNodeCutOff`
  (`ilmarinen/test/repo_serve_test.cpp`) and gate. If it still hangs, give
  Dagda the seed (23).
- A `caught_up` true will make the node's current view follow (the
  maintainer's decision, for 0.6.0); Ilmarinen reads at `CaughtUp::at`
  meanwhile, which stays right.
- Dagda 0.5.1 is tagged; this branch needs 0.6.0 (caught-up) to merge.

**Waiting on Dannan 0.14.0** (mid-December, Tom's yes to Dannan): the
OpenAPI check, `http::check_openapi(document, router, prefix)`, with a
documented route table. Then add the test holding `openapi.json` to the
routes (no route undocumented, no documented path and method without a
route); Ilmarinen never reads `Router::routes`.

**Next: item 12**, with Tom's answers of 2026-12-02 (the nodes, what each
already serves and the answers in full are in `CLAUDE.local.md`, read
from the nodes, never committed):

1. Install now, from a build against the pinned Dagda commit (not the
   package, which waits on Dagda 0.6.0): `ilmarinend` under `/opt`, run by
   the hardened unit, its own cluster port (the cluster's other service
   holds Dannan's default), `https.listen.port` 8443, its DATA directory on
   the node's SSD. Mind the smallest node's memory.
2. Ports: only one site forwards Ilmarinen's cluster port and 8443 so far.
   Find, by reading Dannan's docs, whether nodes that dial out to the one
   reachable node form the cluster; if not, report to Tom before going on.
3. DNS and the certificate are the DNS server's (Manannan's, on every
   node): one A record per site for the cluster's name, and certbot DNS-01
   through it. Ask the Manannan session how; do not touch DNS otherwise.
4. HAProxy, SNI pass-through, each node, each with an armed revert: :443
   becomes a TCP frontend that sends the cluster's name by SNI to
   Ilmarinen's TLS with PROXY v2 and everything else, unchanged, to the
   existing HTTPS frontend moved to an internal bind that accepts PROXY.
   Prove every other service still answers (by its own name, its SNI rule,
   no SNI) before the revert is cancelled.
5. Then `ilmarinend init` on one node (the admin token kept as a secret),
   the first accounts through the REST API, and the gates with the real
   `git`: clone, push, fetch from another node, a node down.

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

`ilmarinend` serves git over HTTPS; nothing is installed on the cluster.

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
| 9 | Smart HTTP: `info/refs`, `git-upload-pack`, `git-receive-pack`, the `Git-Protocol` header, gzip bodies, HTTP Basic with personal access tokens checked against the directory, TLS served by `ilmarinend` (no RSA) | done on `feature/repo-store` (f192ce4) | |
| 10 | The minimal REST API (Tom, 2026-12-01): `/api/v1` endpoints to create users, personal access tokens and repositories, authenticated by an administrator token `ilmarinend init` prints once; the first of the full API, nothing throwaway. With it, the OpenAPI endpoint (Tom, 2026-12-01): `GET /api/v1/openapi.json`, an OpenAPI 3.1 document written by hand in the repository, served as it is, and held to the route table by a test with Dannan's `check_openapi` (no route undocumented, no documented path without a route) | done on `feature/repo-store`, but for the OpenAPI test | Dannan 0.14.0 for `check_openapi` |
| 11 | Packaging: the Debian package, the systemd unit, the example configuration, the HAProxy configuration (PROXY v2), `docs/` for installing and operating | written on `feature/repo-store` (43fcd48); the package not yet built | `libdagda-dev` 0.6.0 installed |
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

- For item 12: the DNS record for the cluster's name, and how its ECDSA
  certificate is issued (asked now that item 10 is done).
- Pushing `feature/repo-store`: the session's permission check refused
  `git push` (2026-12-02); the commits wait locally.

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
