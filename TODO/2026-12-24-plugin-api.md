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

Decided (Tom, 2026-12-24): the kit's `admin::PasswordSignOn`, as it is. Its
users are in the node's own configuration (`admin.users`), its sessions in one
node's memory, so a page that lands on another node signs on again. A token is
never pasted into a page. The verifiers are joined by the kit's `FirstOf`,
sessions by their prefix `dss_`, ours by `ilm_`.
