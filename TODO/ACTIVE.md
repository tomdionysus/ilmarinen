# Ilmarinen - Active Work

Last updated: 2026-11-29. `COMPLETED.md` is the record.

## Resume here

**State (2026-11-29).** The design is agreed
([`2026-11-29-design.md`](2026-11-29-design.md); Tom, "Ok, go"). Tom asked
for autonomous work, committing and pushing as needed. `develop` is on
GitHub (`tomdionysus/ilmarinen`, private) once Tom's `gh` token has the
`workflow` scope: the first push was refused for want of it.

Step 4, the object model, is under way first, because steps 2 and 3 wait
on what has not shipped: the REST API needs Dannan 0.13.0's HTTP core, and
the directory needs Dagda 0.5.0's register map (about 2026-12-02).
`ilmarinen::git` has object ids and headers, trees, commits, tags, ref
names, delta application and creation, the .gitmodules checks, and the
pack index format, with git's fsck findings where git has them;
`ilmarinen::protocol` has pkt-line, v2 requests with ls-refs and fetch
arguments and filters, receive-pack's request and report, and v2's
advertisement, ls-refs answer, fetch's response sections and side-band.
Seven fuzz targets. Gate 101 of 101 (`COMPLETED.md`).

What is left of step 4 needs what has not landed: reading and writing
packs needs Dannan's zlib wrapper and its incremental `Sha1Hasher` with
collision detection (both in Dannan 0.13.0, landing on develop early; the
headers were reviewed 2026-11-29, and Dannan says when each lands).

**Next.** Pack reading (index-pack: objects, deltas resolved, thin packs
completed, ids computed, the pack's checksum) and pack writing, once
Dannan's zlib and `Sha1Hasher` are on develop (pin develop's commit until
0.13.0 is tagged). Then step 5 on Dagda 0.5.0 (about 2026-12-02): the
repository's contract over the shard spaces, which also fixes the shape of
the object walk a fetch needs, so the walk waits for it rather than guess
an interface the store would not have.

## The goal

The specification is [`2026-11-28-concept.md`](2026-11-28-concept.md): a
distributed git server.

- C++20, to the group's standards.
- Compatible with the standard git client.
- Based on Dannan and Dagda.
- Configuration kept in the replicated datastore.
- Users and repositories as GitHub and GitLab have them; users identified by
  SSH keys; private and public repositories.
- A web administration interface: every function a RESTful API, with a React
  frontend.
- Two components: `ilmarinend`, the daemon, and `ilmarinen-admin`, the React
  frontend.

## Principles

- Built on Dannan and Dagda, not a system of its own that uses them. The
  question for every piece is "which Dannan or Dagda noun is this?"
- No node is special. Any node serves any repository; one node is a cluster
  of one.
- Ilmarinen replicates and persists nothing itself: that is Dagda's.
  Membership and placement are Dannan's.
- A gap in Dannan or Dagda is a need told to that project's session, and
  Ilmarinen waits. No interim, no stopgap.
- Nothing acknowledges a guarantee it does not have: a push is acknowledged
  to the client only when it is as durable as the answer says.
- "Compatible with the standard git client" is a set of named gates, tested
  with the real `git`, not felt.
- The four laws and five disciplines (`../docs/principles-and-laws.md`),
  cited by number.

## Decisions

Not reopened without asking Tom.

- **Stack dialect** (Tom, 2026-11-29). The specification's "Corvus standard"
  means the group's standards; Ilmarinen matches Dannan, Dagda, Lugh and Lir.
- **Hosted on the stack** (the specification): networking through Dannan,
  persistence in Dagda, message types registered from 512.
- **Tagline "The Forge"** (Tom, 2026-11-29), in every header block.
- **Own accounts, Lugh optional** (Tom, 2026-11-29). Ilmarinen keeps its own
  users, SSH keys and web credentials in Dagda. An optional Lugh plugin,
  behind a build option as Lir's is, may sign people on through Lugh;
  Ilmarinen builds and serves without it.
- **The frontend lives here, in `admin/`** (Tom, 2026-11-29), with the
  toolchain of Lugh's dashboard: React, React Router as a single-page app,
  TypeScript, Vite.
- **GPLv3**, as all new work.
- **Dannan and Dagda are fetched at pinned tags** from the sibling
  checkouts, as Lir and Lugh fetch them; `ILMARINEN_SYSTEM_DEPENDENCIES`
  takes the installed packages instead.

- **Transports: SSH and smart HTTP, both in the first release** (Tom,
  2026-11-29). HTTP serves on the HTTPS listener the REST API already
  needs; public repositories clone anonymously over it.
- **HTTP authentication: personal access tokens, and Lugh's when the Lugh
  plugin is built** (Tom, 2026-11-29). Ilmarinen's own tokens are per-user,
  scoped, revocable and stored hashed in Dagda, carried by HTTP basic auth;
  with the plugin, a Lugh-issued token is accepted too.
- **The SSH server is split** (Tom, 2026-11-29, on Dannan's answer,
  [`2026-11-29-dannan-ssh-answer.md`](2026-11-29-dannan-ssh-answer.md)).
  Dannan builds the generic SSH server listener: transport and key
  exchange (with ML-KEM-768 hybrid), public-key authentication decided by
  a callback into the hosted system, channels and exec. Its missing crypto
  (ML-KEM, SHA-512, OpenSSH chacha20-poly1305, SSH key formats) comes as
  OpenSSL wrappers in 0.14.0 (mid-December), the listener in 0.15.0
  (about January). Ilmarinen does keys to users, per-repository access,
  and upload-pack and receive-pack behind exec. No libssh. Smart HTTP
  comes first, on Dannan 0.13.0's HTTP core.
- **No push is accepted before an honest acknowledgement exists** (Tom,
  2026-11-29). Dagda 0.5.0 (about 2026-12-02) adds opt-in majority
  acknowledgement of head commits (Tom's ruling, relayed by Dagda); the
  refs space asks for it, and a push is acknowledged to git only after it.
  Dagda is pinned at 0.5.0 once tagged.
- **The git protocol and object model are hand-written** (Tom, 2026-11-29):
  protocol v2 and v0, pack files and delta resolution, on Dagda's objects.
  No libgit2.
- **First-release scope: core hosting plus webhooks** (Tom, 2026-11-29):
  users, organisations or groups as namespaces, repositories,
  per-repository read and write access, SSH keys per user, public and
  private, and webhooks on push. No issues, merge requests or CI.
- **Repositories in Dagda: a design document, after asking Dagda** (Tom,
  2026-11-29): how objects map onto immutable objects, refs onto heads
  (diverged refs after a split), and what claims keep alive. Tom agrees the
  mapping before any code.
- **`admin/` uses `@lugh/admin-ui`** (Tom, 2026-11-29). How it is taken was
  settled by Tom for every consumer on 2026-11-20 (Lugh, 2026-11-29): the
  build fetches Lugh's repository at a tag into a vendor directory of
  Ilmarinen's own (not `../lugh`, so a node builds without Lugh synced
  beside it), and `admin/package.json` depends on
  `"@lugh/admin-ui": "file:<vendor dir>/lugh/ui"`. No registry, no tarball,
  no move lower (those are Tom's call). Pin Lugh `0.7.0` once cut (React
  Router 7.18.7, Vitest 4.1.12), develop's commit until then. It ships as
  TypeScript and CSS source compiled by `admin/`'s Vite and tsc; rely only
  on what `src/index.ts` exports and on the styles' custom properties.
  Its tests, when they come, run on Vitest 4.1.12 with
  `@vitest/browser-playwright`, as Lugh's do.
- **The REST API follows `@lugh/admin-ui`'s `ApiClient` conventions**
  (Lugh, 2026-11-29), since `admin/` subclasses it for `/api/v1`:
  same-origin, a session cookie (no token held in the page), `X-CSRF-Token`
  on every change from the session endpoint, `If-Match` with the ETag a
  read gave, errors as `{"error": {"code", "message"}}`, JSON on every API
  path, 401 ends the session and 403 carries its code. The design states
  them as the API's own.
- **The Lugh plugin** (Lugh, 2026-11-29): `lugh_client` as Lir takes it,
  Lugh fetched with `LUGH_BUILD_NODE=OFF` and `LUGH_BUILD_TESTING=OFF` on
  Ilmarinen's Dannan. Web sign-on is Lugh's OIDC code flow with PKCE, the
  code redeemed by `ilmarinend` with `OAuthClient`, never in the page. Git
  over HTTP takes a Lugh access token as the Basic password (a credential
  helper gets one by Lugh's device grant, RFC 8628), verified offline with
  `RelyingParty`. Ilmarinen registers as a Lugh api app with the prefix
  `ilmarinen`, for its scopes and audience.

## Waiting on others

Asked 2026-11-29.

- **Dannan:** 0.13.0 (HTTP core), 0.14.0 (SSH crypto), 0.15.0 (the SSH
  listener, whose interface Dannan sends Ilmarinen to read first).
- **Dagda** ([`2026-11-29-dagda-answers.md`](2026-11-29-dagda-answers.md)):
  0.5.0 with majority acknowledgement, about 2026-12-02; then (d) the
  caught-up signal before serving a fetch; (e) per-repository placement
  waits on the replicas policy. (b), a compare-and-swap that holds across a
  split, is not designed: Ilmarinen's merge keeps diverged refs as an
  explicit conflicted state instead.

## Waiting on Tom

Nothing.

## The ordered work

Sessions map one-to-one onto steps.

0. **The skeleton.** Done, 2026-11-29 (`COMPLETED.md`).
1. **The design.** A dated design document under `TODO/`, from the
   specification and the answers above: the subsystems and their namespaces,
   each piece named as a Dannan or Dagda noun, the stored formats (versioned
   from 1), the message types (from 512), the REST API's resources, the
   gates that define "compatible with the standard git client", and what
   Ilmarinen needs from Dannan and Dagda that they do not have. The sibling
   sessions are told those needs. Tom agrees it before any code.
2. **The directory and the REST API** (Tom, 2026-11-29: before the git
   protocol). Users, organisations, repositories' settings, SSH keys,
   tokens, access, sessions and webhook configuration in Dagda's register
   map; the REST API under `/api/v1` on Dannan 0.13.0's HTTP core;
   `ilmarinend init`.
3. **The admin frontend**, beside steps 4 to 6. Screens over the REST API
   on `@lugh/admin-ui`, with their tests (Vitest 4.1.12, as Lugh's).
4. **The object model.** `ilmarinen::git`: objects, packs, deltas and
   indexes, for SHA-1 and SHA-256, with the first fuzz targets
   (`ilmarinen/fuzz/`, `ILMARINEN_BUILD_FUZZING`, `tools/ci.sh fuzz`).
5. **The repository store on Dagda.** Packs, the multi-pack index, the
   shard spaces with their merge and conflicted refs, reachability,
   geometric repack under the lease. Tested on Dagda's fixtures.
6. **The git protocol and smart HTTP.** Upload-pack and receive-pack, v2
   and v0, shallow and partial clone; the gates of the design's section
   10 with the real `git`. Push needs Dagda 0.5.0; fetch needs Dagda's
   caught-up signal.
7. **Webhooks**, on Dannan's outbound HTTPS client.
8. **SSH**, on Dannan 0.15.0 (about January).
9. **Packaging and deployment.** The Debian package, the systemd unit, the
   example configuration, `docs/` for installing and operating, and the
   first release.

## How work is done

- Builds and tests run on the build nodes only (`CLAUDE.local.md`), with
  cores claimed on the board.
- A step's gate is `tools/ci.sh check`, `release` and `clang`, with the
  counts recorded in `COMPLETED.md`; sanitizers, coverage and fuzzing at a
  release.
- Tests are written from the design and seen failing first.
