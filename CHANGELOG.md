# Changelog

Every release of Ilmarinen, newest first. Versions are semver; the tag, the
CMake project version, the package and `ilmarinend --version` are one number.

## 0.2.0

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
- Users changed and deleted. Repositories read by owner and name, changed,
  renamed and deleted. A deleted one's records are removed afterwards; its
  disk space is not given back yet.
- A repository that a split brought back after its deletion is answered 404
  and is in no list until the purge removes it.
- `GET /api/v1/user`, the token's own user and scopes, and a repository's
  README.
- Every request has one limit over all of its steps, 160 s at worst; a walk of
  a node's claims and its refill, 340 s. A body that stops arriving is answered
  408 (`docs/api.md`).
- A repository that was made is answered 201 even when its owner's name could
  not be read afterwards; it was 503.
- The copy census counts the pieces of the Git LFS objects too, and lists
  the multi-pack and reachability indexes as uncounted. It comes in pages,
  each naming the head it read and the cursor of the next; `ilm node
  copies` follows it to its end. A page the node could not make yet is asked
  again for `--retry-for`, honouring `Retry-After`; a census that stops keeps
  what it counted and gives the cursor to take it up from with `--after`.
- `GET /api/v1/repos/{id}/copies` could end the daemon when an answer came
  after the census had ended.

### Git

- Repositories are repacked as they grow, under a lease that one node holds,
  while pushes and clones go on.
- A repack never makes a pack whose index is past the 128 MiB one node takes
  from another (about 3.27 million objects, 2.53 million in a SHA-256
  repository): it leaves the newest packs out. A push is held to the same, but
  no push can meet it while one of more than 1,048,576 objects is refused, as
  it still is.
- A push's commands and its pack are named in one commit.
- A repository whose pack holds a delta on an object that another pack also
  holds could be neither cloned whole nor pushed to. A delta's base is now read
  from its own pack first; nothing stored was damaged.
- A repository's indexes are built again only when they are missing or name a
  pack that is gone, or leave out more than 16 packs, or packs holding more
  than a quarter of the objects they name. They were built at every push.
  `maintenance.index.max_unnamed_packs` and `.growth_divisor` set both.
- A push or a Git LFS upload slower to finish than `https.idle_ms` was stored
  but lost its answer. The client of a push is sent an empty side-band packet
  every 5 s, as git's `receive-pack` does.
- A snapshot is no longer bounded at 4096 packs, and a listing that names more
  ref prefixes than `ls_refs.max_prefixes` gets every ref, as git answers it.

### Administration interface

- The first screens, over the REST API, built both as a page of its own and
  as a plugin for Tir Admin. No node serves them yet.
- Settings: the cluster's six settings, each with its value, default and
  bounds, set or returned to its default. An administrator's alone
  (`ilmarinen:admin`).

### For the operator

- Leftover push and Git LFS spool files are removed at start.
- Repacking and index building that a repository is owed are no longer lost. A
  node looks at every repository when it starts, once a day, and when more ask
  than may wait (1024). One that fails is tried again after 1, 2, 4 and 8
  minutes, and then daily or at the next push. One that another node holds is
  looked at again until it is done.
- The removal of a deleted repository's records is tried again after the same
  waits, and every deletion is looked at daily.
- `GET /api/v1/node/peers` and `ilm node peers` show how many repositories wait
  to be tried again, and those left for the day, with why (`maintenance`).
- `gate.backoff_most_ms`: how long a starting node waits before it asks
  again, once reads of its peers' heads keep failing.
- A node waiting for the shard count reads it again by itself after a read
  that could not happen, backing off from `await.retry_first_ms` (1 s) to
  `await.retry_longest_ms` (60 s). It waited for a notice before, which on a
  quiet cluster never came.
- `storage.control.limit`: the most bytes of packs' indexes and repositories'
  trees a node keeps. Unset, it is `storage.data.limit`; it was a fixed 4 GiB
  that no setting changed, and a node that reached it refused every push.
- A stop tells maintenance and the pack store to end, waits at most 10 s for a
  build of indexes, and ignores an answer that comes later.
- Sign-in, `init` and the wait for the shard count each have one limit over
  all of their steps.
- Damaged stored objects are answered `damaged` and counted apart from other
  failures.
- `docs/install.md`: replacing a node's DATA disk, and what a push
  acknowledged on one node's disk risks.
- Built on Dagda 0.8.6 and Dannan 0.14.2.
- Six settings every node must hold alike are now the cluster's, kept in the
  store and set through `PUT /api/v1/settings/{name}` with an administrator's
  token: `https.public_url`, `lfs.max_object_bytes`, `ls_refs.max_prefixes`,
  `https.idle_ms`, `maintenance.index.max_unnamed_packs` and
  `maintenance.index.growth_divisor`. Every node takes a change as it lands.
  `https.idle_ms` stays at 120000 on every node for now: a `PUT` of it is
  refused, naming that value. Load balancers' timeouts must be at least 120 s.
- Upgrading: a node whose file, flags or variables name one of the six is
  refused at start, with "<file>: <key> is a cluster setting: PUT
  /api/v1/settings/<key>". Before starting 0.2.0, `PUT` each value the nodes
  held, then remove them from every node's file (`docs/install.md`,
  "Upgrading"). The example `/etc/ilmarinen/config.yaml` named
  `https.idle_ms`, so a node started with it as shipped was refused.
- A Git LFS object whose pieces are more than one record names is stored with
  their names in pieces of their own, so every object up to
  `lfs.max_object_bytes`, 64 GiB at most, is taken. A node whose store extent
  is under 16 KiB is refused at start.
- A Git LFS download is sent 1 MiB at a time, each read given two minutes, so
  one that keeps moving is sent whole however long it takes; it was held to a
  fetch's 6 hours.
- A stop with a request still open past the drain no longer destroys the store
  under it: the request is cut and waited for, up to 10 seconds, before the
  store stops. What it had asked of the store is ended with it, so a node that
  does not answer does not hold the stop; a commit ended so is reported to the
  client as not confirmed, never as refused.

### Tests

- Under ThreadSanitizer one test, `ServeTest.ARepositoryOfMoreThan4096PacksIsListedAndCloned`,
  runs in a process of its own with the lock-order detector off and race
  detection on; every other test runs with both. Dagda holds more locks at once
  there than the 64 the detector can track (`sanitizer_deadlock_detector.h:67`),
  as two cases of its own have since its 0.1.3.

### Known

- For a short time after a node first starts on 0.2.0, a user's token list
  and the deletion of a user answer 503, until the node has indexed what
  0.1.1 stored. While nodes of both versions run, a list may leave out a token
  made on 0.1.1, until the last node to come to 0.2.0 has done so.
- In Dagda 0.8.6: a change to a ref or an account may be lost if the node that
  took it is lost for good soon afterwards, before it was copied; a node
  restored from an older copy of its disk may lose acknowledged writes; and a
  store under load may answer that it is busy after 120 seconds.
- Indexes and trees that newer ones replace are not removed yet, so what
  `storage.control.limit` counts only grows.
- Until a repository's indexes are built, clones and fetches are served without
  them, more slowly. So is one that wants a commit pushed since they were.
- An upload that sends less than 64 KiB in `https.idle_ms` (120 s) is ended,
  though it still moves.
- That work, and the removal of a deleted repository's records, is done one
  repository at a time on each node: no faster when the node is idle or many
  wait, and with no setting for its share of the node.

## 0.1.3

Mends on the release line of 0.1.2, and no successor to 0.1.1 either: it runs
on Dagda 0.7.0 and Dannan 0.14.2 and has no package. All of them are in 0.2.0,
described above.

- The delta read from its own pack; the copy census that could end the daemon;
  the stop of maintenance and the pack store; the answers of slow pushes and
  Git LFS uploads; the 201 for a repository made; one limit over each call's
  steps.
- Indexes built only when they fall behind, by the same two settings.
- A repository may have more than 4096 packs.
- Known: a stop has no promised length, as Dagda 0.7.0 waits without a limit in
  two of its calls. Before stopping a node, see that it builds no indexes.

## 0.1.2

One mend, on the release line the first cluster runs. It is cut from an earlier
commit than 0.1.1 and is not a successor to it: it runs on Dagda 0.7.0, has
none of 0.1.1's changes, and has no package. An installation of 0.1.1 stays as
it is until 0.2.0.

- `storage.control.limit`, as in 0.2.0 above: a node whose packs' indexes and
  repositories' trees reached 4 GiB refused every push.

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
  when they do not hold it. It names every object no node could supply and
  says it is complete only when nothing is missing. It fetches copies and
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
