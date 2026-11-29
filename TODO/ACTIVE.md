# Ilmarinen - Active Work

Last updated: 2026-11-29. `COMPLETED.md` is the record.

## Resume here

**State (2026-11-29).** The skeleton exists on `develop`, uncommitted (Tom
has not asked for a commit): the rules, the plan, the CMake build on Dannan
`0.12.1` and Dagda `0.4.0`, `ilmarinend` on Dannan's node-program helper
serving nothing, `ilmarinen_tests`, `tools/ci.sh`, the hosted CI set, and
the empty admin frontend in `admin/`. The gate passed on a build node:
release 3 of 3, clang 3 of 3, the admin build clean (`COMPLETED.md`).

**Next.** Step 1 below, the design, which cannot start until Tom answers
the questions under "Waiting on Tom": they decide what the design is of.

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

## Waiting on Tom

Each with a recommendation. None blocks the skeleton; all block the design.

1. **Transports.** SSH is implied by "users identified by SSH keys". Is
   smart HTTP served too, for anonymous clones of public repositories and
   for clients behind proxies? Recommendation: SSH first, as the only
   transport of the first release; smart HTTP for public read access after
   it, on the listener the REST API already needs.
2. **The SSH server.** Hand-written on Dannan's crypto primitives and
   OpenSSL, or a library (libssh)? The standard prefers hand-written, but
   SSH's transport, key exchange and user authentication are a large,
   security-critical surface. Recommendation: decide after reading what
   Dannan's crypto already offers; ask the Dannan session whether an SSH
   transport belongs there, since another hosted system may want it.
3. **The git protocol and object model.** Hand-written pack protocol (v2,
   and v0 for older clients), pack files and delta resolution, or libgit2?
   Recommendation: hand-written, because the object store is Dagda's
   immutable objects, not a directory of pack files, and libgit2's storage
   backends assume its own object database.
4. **Repositories in Dagda.** How git objects map onto Dagda's immutable
   objects, how refs map onto heads (a ref update is a compare-and-swap; two
   pushes on two sides of a split must merge or one must be refused), and
   what a claim keeps alive. This is the heart of the design and goes to Tom
   as a design document, with the Dagda session asked what its heads and
   leases promise.
5. **What "as per github/gitlab" covers in the first release.**
   Recommendation: users, organisations or groups as namespaces,
   repositories, per-repository read and write access, SSH keys per user,
   public and private. Not issues, merge requests, CI or webhooks unless Tom
   says so.
6. **The stack's admin UI shell.** Lugh keeps `@lugh/admin-ui` (the styles,
   the layout, the API client and hooks) as a private package in its own
   tree, and no other project consumes it yet. Should `admin/` use it (rule
   3, no duplicated code), and how does a project outside Lugh's npm
   workspace take it? Recommendation: yes, and ask the Lugh session how.
   Until then `admin/` has no styles of its own.
7. **React Router's pin.** `admin/` pins `react-router` and
   `@react-router/node` 7.13.2, as Lugh's dashboard does; `npm audit`
   reports 3 high severity vulnerabilities there, fixed after 7.14.1.
   Recommendation: move `admin/` to the current 7.x, and tell the Lugh
   session, whose dashboard carries the same pin.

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
2. **The object store on Dagda.** Git objects and refs in Dagda, tested on
   Dannan's simulated nodes.
3. **The git protocol.** Upload-pack and receive-pack, with the first fuzz
   targets (`ilmarinen/fuzz/`, `ILMARINEN_BUILD_FUZZING`, `tools/ci.sh
   fuzz`).
4. **The transport and authentication.** SSH, users and their keys, access
   to repositories. The first gate with the real `git` client.
5. **The REST API.** Every administrative function, with configuration in
   Dagda.
6. **The admin frontend.** Screens over the REST API, with their tests
   (Vitest, as Lugh's dashboard has them).
7. **Packaging and deployment.** The Debian package, the systemd unit, the
   example configuration, `docs/` for installing and operating, and the
   first release.

The order after step 1 is a proposal; the design fixes it.

## How work is done

- Builds and tests run on the build nodes only (`CLAUDE.local.md`), with
  cores claimed on the board.
- A step's gate is `tools/ci.sh check`, `release` and `clang`, with the
  counts recorded in `COMPLETED.md`; sanitizers, coverage and fuzzing at a
  release.
- Tests are written from the design and seen failing first.
