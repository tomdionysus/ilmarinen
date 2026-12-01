# Ilmarinen - Active Work

Last updated: 2026-11-29. `COMPLETED.md` is the record. The design, with
every design decision and its reason, is
[`2026-11-29-design.md`](2026-11-29-design.md), agreed by Tom.

## Resume here

**State (2026-11-29).** `develop` is on GitHub (`tomdionysus/ilmarinen`,
private) and up to date. Tom asked for autonomous work, committing and
pushing `develop` as needed; tags, releases and merges to `main` wait for
his word.

Built and gated (185 passed and 1 skipped of 186 on release and clang,
ten fuzz targets clean; `COMPLETED.md`): step 4, the object model, is
done, the directory, and the shard spaces' entries and owner. Dagda is pinned at 0.5.0; Dannan at a develop commit (9c650bf)
until its 0.13.0 tag, which then replaces it.

- `ilmarinen::git`: object ids and headers in both formats, hashed
  incrementally with SHA-1 screened for collision attacks, trees, commits,
  tags and identities with git's fsck findings, ref names, delta
  application and creation, the .gitmodules checks, the pack index format
  (a pack's and the multi-pack index, each object's type and size, the
  multi-pack index naming its packs),
  pack reading (scan, checksum, delta resolution, thin packs) and pack
  writing (streamed, stored streams copied verbatim).
- `ilmarinen::protocol`: pkt-line; v2 requests, ls-refs and fetch
  arguments, filters; receive-pack's request and report; the v2
  advertisement, ls-refs answer, fetch's response sections and side-band.
- `ilmarinen::directory`: the register map's records and keys (users,
  organisations, membership, names, repositories, access, SSH keys,
  tokens), versioned and bounded, and the directory over
  `Context::Registers`, tested on Dagda's simulated nodes, splits
  included.
- `ilmarinen::repo`: the shard spaces' entries (meta, refs, packs as
  multi-value registers, and the multi-pack index's id), their codec and
  merge, and the space's owner (codec, merge, mutation with git's
  compare-and-swap, a repack's commit), the geometric repack's choice and
  the multi-pack index built from packs' indexes, tested directly
  over an in-memory node store.

`ilmarinend` still serves nothing, and `admin/` is an empty app.

**Blocked on the stack.** Every remaining step waits for one of these
(each session says when):

| Needs | From | For |
|---|---|---|
| Dannan 0.13.0: HTTP core and client, PROXY protocol | after its register layer | the REST API (step 2), smart HTTP (step 6), webhooks (step 7) |
| Dagda's caught-up signal | built on Dagda's `feature/caught-up` (d9fe219, contract 5 on 0.5.1, tagged with 0.6.0; written against on a feature branch as 0.5.1 is): each fetch starts with `caught_up(space, Freshness::fresh, ...)`, every holder asked at the call, so any majority it reads meets the one that acknowledged a push (design 4.5); `Freshness::table` and the watch mark a shard unhealthy | serving fetches |
| Dagda's fix to `Registers::list`'s clock under injected time | with its maintainer | unskipping `DirectoryTest.MembersAreListedInPages` |
| Dagda 0.5.1 (contract version 4) | held for Dannan 0.13.0 (its TSan gate found a race in Dannan's `TimeWait`, fixed there); the branch is `feature/audit-bugs`, built against only on a feature branch here, pinned only at the tag | `Heads::lookup` and `Heads::list` over an owner's tree, at a view or a named head: reading refs and packs from the shard spaces (`ls-refs`, the advertisement, fetch); a dot never reissued after a lost author record; the list clock fix |
| Dannan 0.14.0 and 0.15.0 | mid-December, about January | SSH (step 8) |

**Next, in the order things land.**

1. The shard spaces' entries and owner are written (`ilmarinen/repo/`,
   design 4.3 as amended: multi-value registers keyed by Dagda's author
   id, no base read). `repo::Repositories` (the K spaces opened, commits
   through `Heads::mutate_delta`, reads through `Heads::lookup` and
   `Heads::list`, tested on Dagda's simulated nodes with a split) is on
   `feature/repo-store` (62142b8), built against Dagda's
   `feature/audit-bugs`; gated there (release and clang 191 passed and 1
   skipped of 192, check clean). When Dagda tags 0.5.1: pin the tag on
   that branch, require contract version 4, gate again, merge. The fetch's
   object walk (`repo/walk.h`, sans-IO, shallow fetches included) and the
   object lookup across packs (`repo/locator.h`), a pack's index naming its
   pieces, and the pack a fetch sends (`repo/fetch_pack.h`) are on the same
   branch, with the object reader, thin packs and upload-pack's v2 fetch
   command (`repo/fetch_command.h`), all sans-IO over byte ranges of
   stored packs. What is left of the fetch is include-tag, ls-refs over the
   shard space, and the driver over Dagda (indexes through a bounded
   cache, pieces through `Objects::read`, the fresh caught-up query at
   each fetch's start), then smart HTTP once Dannan 0.13.0 is
   tagged (its HTTP server is on Dannan's develop, 74ce991; nothing moves
   before the tag). A
   space's first commit surveys its peers (Dagda): `ilmarinend init`
   makes it, before the cluster serves.
2. When Dannan tags 0.13.0: move the pin from 9c650bf to the tag. Its HTTP
   core interface was read for smart HTTP and Ilmarinen's eight points are
   taken (Dannan's `TODO/2026-11-29-http-core.md`, "readings"): gzip
   request bodies are inflated here with `Framing::gzip`, a write counts as
   progress against the idle deadline, `{x...}` is a tail only.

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
  (Tom, 2026-11-29, "new direction for all"); Dannan, Dagda, Lugh and Lir
  were told, and `CLAUDE-STYLE-2026.md` now says each "states them for
  itself".
- **The repository is public** (Tom, 2026-11-29), so hosted CI runs on
  GitHub's free minutes; the build nodes remain the gate of record. Hosted
  CI is green on every job from 8b1e70a, coverage uploaded.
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
- **Storage.** Packs as received, split at Dagda's extent bound, a pack
  index each and one multi-pack index per repository, geometric repack
  under a lease. Repositories are records in K tree-shaped shard spaces
  with majority acknowledgement, K chosen at `ilmarinend init` (default 16)
  and fixed after.
- **Honesty of answers.** No push is accepted before Dagda's majority
  acknowledgement exists, and a node serves no fetch until it is caught up.
  A ref moved on both sides of a split is a conflicted ref: its first
  candidate advertised under its name, all of them under
  `refs/ilmarinen/conflicts/`. A name taken twice across a split blocks the
  loser until an administrator renames it.
- **The frontend** lives in `admin/`, on Lugh's dashboard toolchain and
  `@lugh/admin-ui` (fetched at a tag into a vendor directory, taken by
  `file:` path); the REST API follows its `ApiClient` conventions.
- **Order of work.** The directory and REST API before the git protocol.

What the stack said it can carry, recorded as given:
[`2026-11-29-dagda-answers.md`](2026-11-29-dagda-answers.md) and
[`2026-11-29-dannan-answers.md`](2026-11-29-dannan-answers.md).
Dannan's answers on load balancers and the HTTPS client, and Lugh's, are
folded into the design.

## The ordered work

Sessions map onto steps. The specification is
[`2026-11-28-concept.md`](2026-11-28-concept.md).

0. **The skeleton.** Done.
1. **The design.** Done, agreed.
2. **The directory and the REST API.** Users, organisations, repository
   settings, SSH keys, tokens, access, sessions and webhook configuration
   in Dagda's register map; `/api/v1` on Dannan's HTTP core;
   `ilmarinend init`. Blocked: Dagda 0.5.0, Dannan 0.13.0.
3. **The admin frontend**, beside steps 4 to 6, with Vitest 4.1.12 as
   Lugh's. Lugh 0.7.0 is tagged (on Dannan 0.12.3 and Dagda 0.5.0), so
   `@lugh/admin-ui` can be vendored at it. Blocked: step 2's API for the
   pages.
4. **The object model.** Done.
5. **The repository store on Dagda.** Packs in Dagda, the multi-pack index,
   the shard spaces with their merge and conflicted refs, reachability,
   geometric repack. Blocked: Dagda 0.5.0, step 4.
6. **The git protocol and smart HTTP.** Upload-pack and receive-pack end to
   end, v2 and v0; the design's gates with the real `git`.
7. **Webhooks**, on Dannan's HTTPS client. Its address filter is opt-in
   (Dannan, 2026-11-29): Ilmarinen sets `ClientOptions::refused` by default
   to loopback, link-local, RFC 1918, unique-local and the unspecified
   addresses, a setting the operator may narrow, so a URL a user gives never
   reaches inside. Since Dannan 0.12.3 the connector refuses a server with
   RSA anywhere in its chain; 0.13.0 adds `ClientTls::allow_rsa` for one
   connection to an external system that forces it. A webhook receiver is
   such a system, so whether a webhook may opt into RSA goes to Tom with
   a recommendation when step 7 starts. Ilmarinen itself uses no RSA.
8. **SSH**, on Dannan 0.15.0.
9. **Packaging and deployment.** The Debian package, the unit, the example
   configuration and HAProxy configuration, `docs/` for installing and
   operating, the first release.
   **The first cluster** (Tom, 2026-12-01, "when you are ready"): install on
   the three macha.network nodes (live-a, live-b, live-c in Macha's
   placeholders; the real names are in `../macha/CLAUDE.local.md`), add
   Ilmarinen to their HAProxy and SSH configurations, the Dagda store on
   their SSDs; tests may run there under a user made for them. Ready once
   `ilmarinend` serves smart HTTP (Dannan 0.13.0); SSH follows Dannan
   0.15.0. Before touching a live node: the hostnames, git's SSH port beside
   the hosts' sshd, and TLS keys (ECDSA or Ed25519, no RSA anywhere in the
   chain) go to Tom in one round of questions; every change to HAProxy or
   sshd is made remote-safely (an armed revert, a proven fresh login).

## How work is done

- Builds and tests run on the build nodes only, with cores claimed on the
  board; `CLAUDE.local.md` has the nodes, the working trees and the script
  that syncs and runs a step.
- A piece's tests are written first from git's documents or the design and
  seen failing against a stub, then made to pass.
- Gates (Tom, 2026-12-01, `CLAUDE-STYLE-2026.md`, "Tests"): a branch,
  a step and a patch release get `tools/ci.sh check` and `release` (the
  build and the suite) on the cluster; hosted CI runs the sanitizers and
  the x86-64 jobs (the nodes are all arm64), unwatched, its result read
  when it ends. The full local matrix (`clang`, `asan`, `tsan`, `fuzz`,
  `coverage`, the package) runs once, for a minor release (x.y.0); a
  finding it makes is checked by the one configuration that found it. The
  counts go in `COMPLETED.md`.
- Pins move to a new Dannan, Dagda or Lugh only at a minor release of
  theirs, or for a fix Ilmarinen needs.
- Long jobs run in the background with one wake-up; no tailing, polling
  or watching CI; the claim is released the moment its step ends.
- `tools/ci.sh check` reads `git ls-files`: stage new files before it.
- Other projects' sessions are asked, never edited: Dannan, Dagda and Lugh
  each have Ilmarinen in their plans.
