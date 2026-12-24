# The Tir Admin plugin's server side (steps 4 and 5)

2026-12-24. Draft, nothing built. It is built on a branch against Dannan's
develop in a private prefix, and merges only once Dannan 0.16.0 is tagged.
The contract is tir-admin's `docs/admin-api.md` and `docs/plugins.md`; the kit
is Dannan's `docs/guide/admin.md` and `dannan/admin/` **on its develop**
(Dannan's checked-out tree is often another branch, with an older `api.h`).

## What the plugin asks

Only the kit's routes: whoami, cluster, node, members, peers, partition,
clock, the manifest, the module. None of `api/service.cpp`'s.

## Shape

- `tools/ilmarinend.cpp`, where the router is made (`api_service->route`,
  `git->route`): an `admin::Api` for the service `ilmarinen`,
  `admin::Common`, `admin::DannanRoutes`, then `install(router)` last. The
  router takes the first route that matches, and the kit's fallback answers
  what none does.
- **Verifier**, ours, over `auth::authenticate` (a port of the kit's, so an
  adapter and a fake): a token that administers (`admin` scope, its user an
  administrator) has `ilmarinen:admin`, which includes `ilmarinen:read`.
  Any other good token resolves with no `ilmarinen:` scope, so it is told 403:
  the cluster's roster is not for every user of the forge. A directory that
  cannot be read is `failed` (503), never 401. The token's expiry is the
  verdict's.
- **Cluster**: a `ListSource<ClusterMember>` over Dannan's members;
  `present` is `up`, `draining` is `leaving`, the rest `down`.
- **Ready and the node's checks**: what the caught-up gate and the shard
  spaces' opening already tell. To be read before it is written.
- **CORS**: `admin.cors_origins`, none by default, a setting of the node.
- **The page and the module at `/admin/`**: no clash with
  `/<owner>/<repository>` today. The git routes match only their own endings
  (`info/refs`, `git-upload-pack`, `git-receive-pack`, `info/lfs/...`), and
  are added first, so an owner named `admin` keeps every one of theirs, and no
  file of the page has such a path. When the forge's own pages come,
  `/<owner>/<repository>` in a browser would clash: `admin` is then reserved
  (0.2.0's list). A test holds both: a fetch from `admin/<repository>`, and
  the page.

## Read in the code, 2026-12-24

The branch is feature/plugin-api (`build/wt-api`, from 633bd36), empty so far.
Dannan's kit is read in its worktree `dannan/build/kit/wt-kit`
(feature/admin-kit-asks, not yet on its develop: `Call`'s constructor, the
manifest's 404 and HEAD change with it).

- `/health` stays as it is: Dannan's HTTP server answers it from the node's
  readiness, before the router, because the root gives the Server
  `&context.readiness()`. The HAProxies depend on its 503. The kit's own
  `/health` (always 200, "while the process answers at all" in Tir Admin's
  contract) is therefore never reached. Kept so, the readiness given; a test
  holds the 503. The contract
  allows it (Tir Admin, 2026-12-24) if `/health` and `/ready` answer from the
  same source: the function given to `admin::Common` reads
  `context.readiness()`, and the test holds both.
  `/ready` is new, from the same readiness.
- The verifier is given the bearer's text alone. `auth::authenticate` takes the
  whole Authorization field, so its part from the token's text on becomes a
  function of its own that both call. `Authenticated` gains the token's expiry
  (`directory::Token`'s `expires`), for the verdict's.
- `admin::DannanRoutes` needs `Context::nodes()`, `Context::hlc()`, the steady
  time, the wall clock, `Node::votes()` and `NodeConfig::clock_offset_bound`.
- `admin::PasswordSignOn` needs the Suite's Argon2id, SHA3-256 and Entropy, a
  hashing executor (the blocking pool) which is stopped before it is
  destroyed, and a `UserStore` over the node's configuration, read again on
  reload. Its `unknown_cost` is the cost the users' forms are made at.
- Every collaborator outlives the routes, so the Api and what it holds are
  destroyed after the HTTP server, in the root's `on_stop`, and the pool is
  joined before the sign-on goes.
- The cluster list maps `DannanRoutes::members()`, which is public and reads the
  partition view: present is up, draining is leaving, silent and departed are
  down. Never joining. A member's `address` is its node record's host and port.
  The record holds no program version, so each of our nodes says its own in an
  advert, `ilmarinen/version`; a member without one has an empty `version`,
  never a guess.
- The code is `ilmarinen/admin/`, namespace `ilmarinen::admin`:
  `token_verifier.{h,cpp}` and `cluster_members.{h,cpp}`.
- Built on the shared prefix of Dannan's develop on every build node,
  `/root/dagda-0160/prefix` (Dannan) and `/root/dagda-0160/dagda-prefix` (Dagda
  0.8.6 on it), with the branch's Dannan pin at 0.16.0. It has no `sign_on.h`:
  the sign-on waits for a newer prefix, once Dannan's kit branch is on its
  develop.

## To settle while building

- `GET /api/v1/openapi.json` is ours, open to anyone, and the kit adds its own
  at the same path under `ilmarinen:read`. One document must describe both
  sets. Ours, added first, would hide the kit's.
- `ServerOptions::error_body` is the whole server's, git's paths included:
  what `git` shows for such an answer is tested first.
- The existing routes keep their codes (`unauthenticated`, `conflict`) until
  the web and API standard's step, when server, `ilm` and page change in one
  release. CORS and `Vary: Origin` are therefore the kit's routes' alone.

## Signing on to the standalone page

Decided (Tom, 2026-12-24): the kit's `admin::PasswordSignOn`, as it is. Its
users are in the node's own configuration (`admin.users`), its sessions in one
node's memory, so a page that lands on another node signs on again. A token is
never pasted into a page. The verifiers are joined by the kit's `FirstOf`,
sessions by their prefix `dss_`, ours by `ilm_`.
