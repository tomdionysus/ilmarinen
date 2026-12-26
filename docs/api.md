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
| `POST /api/v1/users` | an administrator's `admin` token | makes a user |
| `GET /api/v1/users/{id}` | the user, an administrator | a user |
| `POST /api/v1/users/{id}/tokens` | an administrator's `admin` token | makes a token; the answer's `token` is its text, shown once |
| `DELETE /api/v1/users/{id}/tokens/{token}` | the token's user, an administrator | revokes a token |
| `POST /api/v1/repos` | the owner with `repo:write`, an owner of the owning organisation with `repo:write`, an administrator | makes a repository |
| `GET /api/v1/repos/{id}` | whoever may read it; anyone for a public one | a repository |

`admin` is given only to a token of an administrator, and a token's
`expires_at` must be in the future. A repository is made in its shard space
before its name is given, so a name always leads to a repository that is
there.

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
| 422 | `invalid` | a member is wrong, unknown or missing |
| 503 | `unavailable` | the node cannot answer now; `Retry-After` says when to try again |

A body past 64 KiB is refused 413 by the HTTP server before it is read.

A repository's `clone_url` is `https.public_url` followed by
`/<owner>/<name>.git`; it is null when the node has no `https.public_url`.

A 201 to `POST /api/v1/repos` says the repository was made. When the node could
not then read its owner's name again, `owner.name`, `full_name` and `clone_url`
are made of the name as the request gave it, whatever its letters' case; no
field is null for that reason. A GET of `Location` gives the whole record.

Every request is bounded. At worst it takes the sum of these, 160 s:

| Part | Limit |
|---|---|
| signing in, and every read before the body | 20 s |
| the body, however it is sent | 30 s (408) |
| every read after the body | 20 s |
| the writes and the read after them; or a copy census | 60 s |
| sending the answer | 30 s |

A read, a write or a census past its limit is answered 503. A 503 to a write
does not say that nothing was written: the answer, not the write, was missed.
