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

Not decided, for Tom. A token is never pasted into a page. The kit has
`admin::PasswordSignOn`: users in the node's own configuration (`admin.users`),
sessions in one node's memory. Ilmarinen's accounts are in Dagda and have no
password today, and its configuration is to be in the replicated store.
The choice: the kit's sign-on as it is for 0.1.2 (recommended: nothing new is
stored, and it works with the directory down; each node is configured, and a
page that lands on another node signs on again), or accounts with a password
in the directory (a record, an API, an `ilm` command and shared sessions: its
own version), or no standalone sign-on until Lugh.
