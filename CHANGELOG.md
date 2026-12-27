# Changelog

Every release of Ilmarinen, newest first. Versions are semver; the tag, the
CMake project version, the package and `ilmarinend --version` are one number.

## 0.1.2

`ilm`, a command line for the forge; the REST API's lists, changes and
deletions; and a repack that every node takes part in.

### `ilm`, the command line

- A new Debian package, `ilm`, for a user's own machine; it needs no node
  and no store. It has the grammar, flags, output and exit codes of GitHub's
  `gh`, with a manual page for each command and a Claude skill
  (`docs/ilm.md`).
- `auth`, `repo`, `token`, `user`, `node`, `api` and `config`. `ilm auth
  setup-git` makes it git's credential helper.
- `--json`, `--jq` and `--template`. `--jq` is jq as `gh` has it, with its
  limits as settings; the `i` flag is refused where a pattern would need its
  case folded.
- Long output goes through the pager that `ILM_PAGER`, the `pager` setting or
  `PAGER` names, by `gh`'s rules.

### REST API

- Lists, in pages with a `Link` to the next, of users, repositories, an
  owner's repositories and a user's tokens.
- `needs_rename` and `marked_name` on users and repositories: of two that were
  given one name while their nodes were cut off from each other, one holds it
  and the other is kept whole, shown as `<name>~<12 digits of its id>`, until it
  is renamed. Such a user cannot sign in, and such a repository has no clone
  URL.
- Users changed and deleted. Repositories read by owner and name, changed,
  renamed and deleted. A deleted one's records are removed afterwards; its
  disk space is not given back yet.
- `GET /api/v1/user`, the token's own user and scopes, and a repository's
  README.

### Git

- Repositories are repacked as they grow, under a lease that one node holds,
  while pushes and clones go on.
- A repack never makes a pack whose index is past the 128 MiB one node takes
  from another (about 3.27 million objects, 2.53 million in a SHA-256
  repository): it leaves the newest packs out. A push is held to the same, but
  no push can meet it while one of more than 1,048,576 objects is refused, as
  it still is.
- A push's commands and its pack are named in one commit.
- A pack whose index every node has lost no longer takes its repository with it:
  the other packs are served, and a fetch, push or README that needs what was
  lost is told which pack it was in. Pushing the lost objects again mends it.
  Maintenance leaves such a pack out of its repack, and says which.
- A snapshot is no longer bounded at 4096 packs, and a listing that names more
  ref prefixes than `ls_refs.max_prefixes` gets every ref, as git answers it.

### Administration interface

- The first screens, over the REST API, built both as a page of its own and
  as a plugin for Tir Admin. No node serves them yet.

### For the operator

- Leftover push and Git LFS spool files are removed at start.
- `gate.backoff_most_ms`: how long a starting node waits before it asks
  again, once reads of its peers' heads keep failing.
- Damaged stored objects are answered `damaged` and counted apart from other
  failures.
- `docs/install.md`: replacing a node's DATA disk, and what a push
  acknowledged on one node's disk risks.
- Built on Dagda 0.8.6 and Dannan 0.14.2.
- An index build reads a repository's packs before it writes either index, so
  one that fails leaves nothing in the control store that no repository names.
- A stop with a request still open past the drain no longer destroys the store
  under it: the request is cut and waited for, up to 10 seconds, before the
  store stops.

### Tests

- Under ThreadSanitizer one test, `ServeTest.ARepositoryOfMoreThan4096PacksIsListedAndCloned`,
  runs in a process of its own with the lock-order detector off and race
  detection on; every other test runs with both. Dagda holds more locks at once
  there than the 64 the detector can track (`sanitizer_deadlock_detector.h:67`),
  as two cases of its own have since its 0.1.3.

### Known

- For a short time after a node first starts on 0.1.2, a user's token list
  and the deletion of a user answer 503, until the node has indexed what
  0.1.1 stored. While nodes of both versions run, a list may leave out a token
  made on 0.1.1, until the last node to come to 0.1.2 has done so.
- In Dagda 0.8.6: a change to a ref or an account may be lost if the node that
  took it is lost for good soon afterwards, before it was copied; a node
  restored from an older copy of its disk may lose acknowledged writes; and a
  store under load may answer that it is busy after 120 seconds.
- A repository's repack and the building of its indexes are asked for by a push
  or a fetch, and wait in memory. One asked for while 1024 others wait on that
  node is passed over with a log line, and a node that stops forgets those
  waiting; the next push, or the next fetch that finds the indexes behind,
  asks again. After a build that failed, that node waits for a push. Until the
  indexes are built, clones and fetches are served without them, more slowly.
- That work, and the removal of a deleted repository's records, is done one
  repository at a time on each node: no faster when the node is idle or many
  wait, and with no setting for its share of the node.

## 0.1.1

For the operator who upgrades or restores a node (`docs/install.md`). Each
path takes an administrator's `admin` token and speaks for the node that
answers (`docs/api.md`).

- `GET /api/v1/node/peers?expect=N`: whether this node holds everything its
  peers hold, and the copies it still owes. Its `figures` are the requests in
  flight and their limit, and what each space keeps and owes; one that is not
  known is null.
- `GET` and `POST /api/v1/node/claims`: the store's CONTROL objects this node
  holds no claim on, and those claims made again on every node.
- `POST /api/v1/node/refill`: every object the repositories name, the packs'
  and the Git LFS objects' pieces included, fetched to this node's own stores
  when they do not hold it. It names every object it could not fetch, says of
  each whether it is out of reach, held by no node, lost or not answered, and
  is complete only when nothing is missing. It fetches copies and
  makes no claim.
- A request the HTTP server answers with 503 by itself is in the node's log:
  the first at once, and those after it as one count a minute.
- Built on Dannan 0.14.2, whose HTTP server no longer keeps the place of an
  exchange that ended badly, and Dagda 0.8.5, whose repair no longer stalls
  and whose collector keeps what a newly accepted head names.

## 0.1.0

The first release: a distributed git server serving smart HTTP and a minimal
REST API from every node of a cluster, packaged for Debian trixie. Built on
Dannan 0.14.1 and Dagda 0.8.2.

### Git

- Smart HTTP (`info/refs`, `git-upload-pack`, `git-receive-pack`) to the
  standard git client, over TLS only, with gzip request bodies and bodies
  streamed both ways.
- Fetch over protocol v2 (`ls-refs` and `fetch`: shallow, deepen,
  deepen-since and deepen-not, include-tag, partial clone's `filter`) and
  over v0 and v1 (one
  stateless round of negotiation per POST, as git's http-backend serves it),
  with side-band progress and errors.
- Push over v0, with report-status, push options and atomic pushes; a push is
  acknowledged once the node that took it has stored it, and spreads from
  there.
- Repositories held in Dagda: packs stored in pieces with their indexes, a
  multi-pack index and a reachability index kept up to the packs after each
  push, so a fetch is answered from the index rather than a full walk.
- Every node serves every repository and accepts every push; no node is
  special, and one alone still serves what it holds. A fetch reads from a
  snapshot loaded after a bounded check that the node is caught up.
- Git LFS: the batch API with the basic transfer adapter at the
  repository's `info/lfs`, with git's credentials and access. Objects are
  checked against their oid as they are stored.

### Accounts and the REST API

- Users, personal access tokens (scopes `repo:read`, `repo:write`, `admin`)
  and repositories, public and private, as GitHub has them, kept in Dagda.
- `/api/v1`: users, tokens, repositories and a repository's copy census, with
  its OpenAPI 3.1 document at `/api/v1/openapi.json` (`docs/api.md`).
- `ilmarinend init` makes the cluster once: its shard count and the first
  administrator, whose token it prints once.
- Anonymous clients are refused with a challenge wherever they may not go, so
  a private repository's existence is not told.

### Operating

- The Debian package: `ilmarinend`, a hardened systemd unit, the example
  configuration, key custody sealed as a systemd credential, TLS reload on
  `systemctl reload`, drain on stop (`docs/install.md`).
- `GET /health` for the load balancer, and HAProxy configurations for TCP
  pass-through with PROXY v2, SNI sharing with other HTTPS services, and
  fallback between sites (`deploy/haproxy.cfg`, `docs/install.md`).
- A release package is built only at an `x.y.z` tag on `main` from a clean
  tree; anything else is a snapshot (`tools/build-deb.sh`).

### Not in this release

- SSH. It comes in 0.2.0.
- The administration interface (`admin/`) is a placeholder.
- The Git LFS locks API is not served.
- Nothing is garbage collected: Ilmarinen registers no reachability provider
  with Dagda's collector yet.
- The copy census does not count the pack, multi-pack and reachability
  indexes (Dagda CONTROL objects) or Git LFS objects.

### Known

- The OpenAPI conformance test, which holds `openapi.json` to the routes
  served, waits on Dannan 0.15.0's `http::check_openapi`; until then the
  document and the routes are kept in step by hand.
- `DirectoryTest.MembersAreListedInPages` is skipped until Dagda's
  `Registers::list` takes its clock from the injected time source.
