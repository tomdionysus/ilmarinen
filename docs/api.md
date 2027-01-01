# The REST API

Every node serves the REST API under `/api/v1` on its HTTPS listener, beside
smart HTTP. Its OpenAPI 3.1 document is `GET /api/v1/openapi.json`, served as
written in `ilmarinen/api/openapi.json`; it is the reference for every path,
body and answer. This page says how the API behaves.

## Who asks

A request carries a personal access token as a Bearer token
(`Authorization: Bearer ilm_...`), or as HTTP Basic's password, as git sends
it. A token's scopes say what it may do of what its user may:

| Scope | Gives |
|---|---|
| `repo:read` | fetching what the user may read |
| `repo:write` | pushing where the user may write, and making the user's repositories |
| `admin` | administering the cluster, for a user who is an administrator; no repository by itself |

The first administrator and its `admin` token are made by `ilmarinend init`
(`docs/install.md`).

## Paths

| Method and path | Who may | What |
|---|---|---|
| `GET /api/v1/openapi.json` | anyone | the OpenAPI document |
| `GET /api/v1/user` | any token | the token's own user; the `X-OAuth-Scopes` field names the token's scopes |
| `GET /api/v1/user/repos` | any token | lists the token's user's repositories, by name |
| `GET /api/v1/users` | an administrator's `admin` token | lists every user, by id |
| `POST /api/v1/users` | an administrator's `admin` token | makes a user |
| `GET /api/v1/users/{id}` | the user, an administrator | a user |
| `PATCH /api/v1/users/{id}` | an administrator's `admin` token | changes the name, full name, email, administrator's right or state (`active`, `suspended`), those the body names |
| `DELETE /api/v1/users/{id}` | the same | deletes a user that owns no repository, with its tokens and keys |
| `GET /api/v1/users/{id}/tokens` | the user, an administrator | lists the user's tokens, by id, without their text |
| `POST /api/v1/users/{id}/tokens` | an administrator's `admin` token | makes a token; the answer's `token` is its text, shown once |
| `DELETE /api/v1/users/{id}/tokens/{token}` | the token's user, an administrator | revokes a token |
| `GET /api/v1/users/{name}/repos` | anyone | lists the repositories of a user or organisation that the caller may read, by name |
| `POST /api/v1/repos` | the owner with `repo:write`, an owner of the owning organisation with `repo:write`, an administrator | makes a repository |
| `GET /api/v1/repos/{id}` | whoever may read it; anyone for a public one | a repository |
| `GET /api/v1/repos/{owner}/{repo}` | the same | the same repository, by its owner and name in any case |
| `PATCH /api/v1/repos/{id}`, `PATCH /api/v1/repos/{owner}/{repo}` | who administers the repository, with `repo:write`; an administrator's `admin` token | changes the name, visibility, description or default branch, those the body names |
| `DELETE /api/v1/repos/{id}`, `DELETE /api/v1/repos/{owner}/{repo}` | the same | deletes the repository |
| `GET /api/v1/repos/{owner}/{repo}/readme?ref=R` | whoever may read the repository | its README: at the default branch, or at `ref`, a branch, a tag or an object's id |
| `GET /api/v1/repos/{id}/copies` | an administrator's `admin` token | the copy census: the pieces of each present pack and each Git LFS object, with the copies the store keeps, who holds them, who did not answer and what this node still owes |
| `GET /api/v1/repositories` | an administrator's `admin` token | lists every repository, by id |
| `GET /api/v1/node/peers?expect=N` | an administrator's `admin` token | whether this node holds everything its N peers hold, and the copies it owes |
| `GET /api/v1/node/claims` | an administrator's `admin` token | the store's CONTROL objects this node holds no claim on |
| `POST /api/v1/node/claims` | an administrator's `admin` token | makes those claims again on every node, then the same answer |
| `POST /api/v1/node/refill` | an administrator's `admin` token | fetches to this node's own stores every object named here that they do not hold |
| `GET /api/v1/settings` | an administrator's `admin` token | lists the cluster's settings |
| `GET /api/v1/settings/{name}` | the same | one of the cluster's settings |
| `PUT /api/v1/settings/{name}` | the same | sets it, from the body's `value` |
| `DELETE /api/v1/settings/{name}` | the same | returns it to its default |

An administrator cannot demote, suspend or delete themselves: another
administrator does. A suspended user's tokens are refused until it is active
again. A user's id is never given to another, and a deleted user's name is
free at once. For a short time after a node first starts on 0.2.0, the list
of a user's tokens and the deletion of a user answer `503`, until the node
has indexed the tokens and keys that older versions stored.

A repository's default branch is what its HEAD names. It must be a branch the
repository has, unless it has no refs yet. A change that answers `503` may
have been made in part: the same change sent again finishes it.

A deleted repository is gone as soon as the answer is given, and its name is
free. Its records are removed afterwards; the disk space its objects take is
not given back yet (`docs/install.md`, "Limits").

The census counts the pieces of the packs and of the Git LFS objects, each
once, with `kind` `pack_piece` or `lfs_piece`. The pack indexes, the
multi-pack index and the reachability index are the store's CONTROL
objects, which it does not count, and are listed as uncounted.

The census comes a page at a time. `next` is the cursor the following page
starts from, and `null` on the last; a page that has one also has a `Link`
field, `<...?after=...>; rel="next"`. Ask again with `after` as it was given
until `next` is `null`. Each page reads the repository's head afresh and
names it in `head`, so a repository that changes while it is counted may have
an object on two pages, or one added behind the cursor on none. `unknown`
lists the counts asked and not answered in time. `complete` is true only on
the last page, and only when it has nothing in `unknown`; the census as a
whole passes when no page had an unknown or a `short`. A page the node could not make in time is
`503`; ask again with the same `after`. An `after` that is not a cursor of
this census, or one that points past the end of what it names, is `422`.

`ilm node copies` follows the pages to the end and counts them as one. A page
answered `503` it asks again with the same `after`, waiting as long as
`Retry-After` says or longer, the waits doubling from 1 s, for about
`--retry-for` (2 minutes unless given) from that page's first `503`; each wait
is a line on the error stream. A census that stops after its first page keeps
what it counted: it prints those rows, exits 1, and its JSON `stopped` gives
`after`, the cursor to take it up from with `--after`, the pages read and why.
A census taken up from a cursor gives it in `from` and is never `complete`.

The `/api/v1/node` paths are for an operator who restores or upgrades a node.
Each speaks for the node that answers and names it in `node`: a load balancer
may send the request to any, so ask the node itself. A check that does not
pass is still `200`, with `caught_up` or `complete` false and the evidence.

`expect` is the number of the cluster's other nodes. A space is caught up only
when that many peers were compared, none was ahead and none was silent, so a
node that is alone does not pass. `owed` counts the objects this node still
owes copies of, pack pieces (`data`) and CONTROL objects (`control`).
`maintenance` is what this node could not index or repack: how many
repositories wait to be tried again (`retrying`), and those left until a push
or its next daily look at every repository (`parked`), each with why; it does
not decide whether the check passes.
`figures` are the node's own: the requests in flight and the server's limit,
how much history each space keeps and how many nodes hold its head, and the
claims still owed. The store publishes its figures every 10 seconds, so they
may be that old. One that is not known is `null`, never 0.

The store's collector keeps a CONTROL object that is claimed: the tree nodes
of every space, and a shard's pack, multi-pack and reachability indexes.
`POST` may be repeated, and is when a space's `finished` is false because the
time allowed ran out. `GET` is then asked at each node, since each holds its
own claims.

A refill is for a node whose stores were lost while its peers kept the
copies. It goes through every CONTROL object and every piece of data the
directory and the shards name, the packs' and the Git LFS objects', and
fetches each one this node's own stores do not hold. It fetches copies and
makes no claim. `complete` is true only when every one of them is in this
node's own stores. Otherwise each space names what is not: `missing_objects`
are those no peer supplied, all of them, each with its store (`control` or
`data`); `unvisited` counts those the time allowed, four minutes, did not
reach; `unlisted_packs` are packs whose index could not be read, so whose
pieces are not known. Ask again until `complete` is true: what is held is
passed over. The answer can take the whole four minutes, so the client and
anything between must wait that long.

The cluster's settings are those every node must hold alike, kept in the
store and not in a node's file: `lfs.max_object_bytes`,
`ls_refs.max_prefixes`, `https.public_url`, `https.idle_ms`,
`maintenance.index.max_unnamed_packs` and
`maintenance.index.growth_divisor`. Each is shown as `name`, `value`,
`default`, `set` (false while it holds its default) and `bounds`, what a value
must be; `https.public_url` has no default, shown as `null`. A `PUT` and a
`DELETE` answer with the setting as it now is. A name that is not one of these
is `404`; a value of the wrong type or outside `bounds` is `422`, naming the
bounds, and nothing is written. Every node reads a change as it lands, with
no restart. `https.idle_ms` is the exception: every node's git routes keep
120000 ms (two minutes) for now, as they are added, so a `PUT` of it inside its
bounds is `422`, naming the value in use, and nothing is written; it is listed
with that value and `set` false. A load balancer's timeouts must be at least
120 s. A node's file, flags or variables that name one of the six are refused
at start, naming the key, where it was given and its `PUT`.

`admin` is given only to a token of an administrator, and a token's
`expires_at` must be in the future and at most 2262-04-11T23:47:16Z. A
repository is made in its shard space before its name is given, so a name
always leads to a repository that is there.

A README is found as GitHub finds it: in `.github`, then the root, then
`docs`, `README.md` before other names. The answer has GitHub's members, the
content in base64. One larger than 8 MiB is answered with `encoding` `none`
and no content. `404` when there is no such ref or no README.

## Lists

A list is a JSON array, one page at a time. `per_page` is how many to a page,
30 unless given; more than 100 is 100. When more follow, the `Link` field
holds the next page's URL, `<...>; rel="next"`; a page without one is the last. The
`after` in that URL is the list's cursor: send it as it was given.

A page holds only what the caller may read and is short only when it is the
last, so a list does not tell of what it leaves out. An owner with nothing
the caller may read is answered as an owner that is not there, unless the
caller is that owner, a member of the organisation or an administrator.

A repository deleted but not yet purged is in no list, and a page without it
is still full unless it is the last. A create at the path of a deleted
repository that a split brought back answers 409 until the purge removes it.

## Bodies and answers

Bodies are JSON, sent as `application/json`, at most 64 KiB. A body's members
are each known and of their type; anything else is refused. Ids are 32
lower-case hex digits. Times are RFC 3339 in UTC to the second
(`2026-12-02T10:00:00Z`). Names are held without regard to case, as GitHub
holds them.

What was made is answered `201` with its record and a `Location` field.
Every error is `{"error": {"code": "...", "message": "..."}}`:

| Status | Code | When |
|---|---|---|
| 400 | `malformed` | the body is not one JSON object |
| 401 | `unauthenticated` | no token, or one that does not check (with a Bearer challenge) |
| 403 | `forbidden` | the caller sees it but may not do this |
| 404 | `not_found` | it is not there, or not the caller's to see |
| 408 | `request_timeout` | the body did not arrive in time |
| 409 | `conflict` | the name is taken |
| 415 | `unsupported_media_type` | the body is not `application/json` |
| 422 | `invalid` | a member is wrong, unknown or missing, or a list's query is wrong |
| 500 | `damaged` | the repository's stored objects are damaged; the node's log says where |
| 503 | `unavailable` | the node cannot answer now; `Retry-After` says when to try again |

A body past 64 KiB is refused 413 by the HTTP server before it is read.

A repository's `clone_url` is `https.public_url` followed by
`/<owner>/<name>.git`; it is null when the node has no `https.public_url`.

A 201 to `POST /api/v1/repos` says the repository was made. When the node could
not then read its owner's name again, `owner.name`, `full_name` and `clone_url`
are made of the name as the request gave it, whatever its letters' case; no
field is null for that reason. A GET of `Location` gives the whole record.

Every request is bounded. At worst it takes the sum of these, 160 s, or
340 s for a walk of a node's claims or its refill:

| Part | Limit |
|---|---|
| signing in, and every read before the body | 20 s |
| the body, however it is sent | 30 s (408) |
| every read after the body | 20 s |
| the writes and the read after them; or a copy census, a check of the peers, or a README | 60 s |
| or a walk of the claims, or a refill | 240 s |
| sending the answer | 30 s |

A read, a write or a census past its limit is answered 503. A 503 to a write
does not say that nothing was written: the answer, not the write, was missed.
The limit is over all the steps of its part, so a list of many pages of records
or a change of several writes has no more time than one of a single step.
