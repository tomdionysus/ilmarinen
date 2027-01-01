# Cluster-wide settings: design for finding 4 (accepted by LDC, not built)

Tom's ruling of 2027-01-01 (ACTIVE.md, Decisions) sends six settings to the
directory, where every node reads the same value, changed live with no
restart: lfs.max_object_bytes, ls_refs.max_prefixes, https.public_url,
https.idle_ms, maintenance.index.max_unnamed_packs and
maintenance.index.growth_divisor. The rest stay per node. Why: stack rule 2,
configuration lives in Dagda, and these six must agree across nodes.
A fetch served by one node and an LFS upload taken by another would
otherwise meet different limits and different URLs.

## Records

- One register per setting in the directory's space (`ilmarinen.directory`),
  keyed `settings/<name>` beside `settings/shards`. The value's encoding is
  versioned from 1: a version byte, then a number (u64) or a text. A
  version other than 1 is refused.
- An absent register means git's default (the node file's defaults today).
  Nothing is written at `ilmarinend init`.
- Directory gains `set_setting(name, value)`, `clear_setting(name)` and
  `settings()`. `settings()` reads the prefix `settings/`, skipping
  `settings/shards`. A write is a plain put, linearised by Dagda, so the
  last writer wins. The value is checked against its bounds before it is
  written.

## The snapshot: node/cluster_settings.h

- ClusterSettings follows AwaitShards (node/await_shards.h). It places
  Heads::watch and watch_caught_up on the directory's space before its
  first read, then reads `settings()` again after each notice.
- A read that could not happen is retried at doubling waits on the
  injected timer, with the same first and longest waits as the shard wait.
- It holds a `std::shared_ptr<const ClusterValues>` under a mutex.
  `current()` is thread-safe and never waits. A read that finds a value
  out of bounds or of another version keeps the last good snapshot, logs
  the key and reports it in the node checks.
- The node starts serving only after the first finished read, as it waits
  for the shard count now. Until then a node with a smaller limit set
  cluster-wide would be serving git's defaults.
- stop() withdraws the watches and is a barrier, as AwaitShards's is.
- The consumers are GitService (its v2 reader, git_service.cpp:363, is the
  only one), ApiService and Maintenance. Each is handed a function returning the current
  snapshot, and reads it once per request or run. The six fields leave
  their options structs.
- The composition root (tools/ilmarinend.cpp) makes ClusterSettings after
  the directory opens and before the services, and stops it after them.

## The API

- `GET /api/v1/settings`: each of the six, with its value, its default,
  whether it is set, and its bounds.
- `GET /api/v1/settings/{name}`.
- `PUT /api/v1/settings/{name}` with `{"value": ...}`.
- `DELETE /api/v1/settings/{name}`, which returns the setting to its
  default.
- The site administrator only. An unknown name is 404. A value out of
  bounds or of the wrong type is 422 naming the bounds, and nothing is
  written. Goes in docs/api.md and openapi.json.
- The admin frontend gets a settings page reading and writing these.

## The node file

- The six keys leave node/settings.cpp. A node file or flag that names one
  is refused at start (exit 2) with "a cluster setting: PUT
  /api/v1/settings/<name>", so a value an operator set is never silently
  ignored.
- docs: a site's load balancer timeout must be at least https.idle_ms,
  which is now one cluster value. deploy/haproxy.cfg says so.

## Two mechanisms that are not live today

1. https.idle_ms is a route's idle deadline (dannan::http::RouteOptions::idle,
   dannan/http/server.h at 0.14.2), fixed when the route is added
   (git_service.cpp:881-973). A live change reaches no route already
   added. Ilmarinen timing the exchange itself would copy the core's idle
   (rule 3). Proposed: ask Dannan, as a question, for an idle deadline
   the handler can set on its Exchange, or a route idle read per exchange.
   Until a Dannan minor carries it, https.idle_ms is read at start from
   the cluster value, and a change is taken at the node's next start. That
   is a gap, stated in the API's answer and in docs.
2. lfs.max_object_bytes is also the LFS upload route's body limit
   (git_service.cpp:956), fixed at registration. read_whole takes a limit
   per call, but read_body uses the route's. Proposed, closable now: the
   route's limit is the setting's upper bound (64 GiB). The handler refuses
   413 on a Content-Length past the current value, and feed_object counts
   a chunked body against it. The batch already checks sizes against the
   value (git_service.cpp:666).

## The piece cap (LDC ruled, 2027-01-01)

lfs_pieces_max (8192, repo/records.h:81-83) protects the bounded reader of
a repository entry. An LFS object's record (its length, its piece size,
then the pieces' 32-byte names) is held inline in one tree entry, and an
entry's encoding is bounded at entry_bytes_max, 512 KiB (repo/shard.h:47).
8192 names are 256 KiB. So the largest object was 8192 times the writing
node's extent size: 128 GiB at the default 16 MiB, and less than 64 GiB
at any extent under 8 MiB. A cluster value's validity would then have
depended on the node answering the PUT.

The fix adds a second form and replaces nothing:
- The inline form stays exactly as it is, for objects of up to 8192
  pieces. Its bytes are unchanged and it keeps its single read.
- An object past 8192 pieces is written in the manifest form. The entry
  holds, inline, the pieces of the object's name list: at most 8192
  names. The name list's bytes, the data pieces' 32-byte names in order,
  are cut at the writer's piece size like any object's, so a name may
  span two pieces; read by byte range, that costs nothing.
- The entry's LFS value takes a kind tag, inline or manifest, and the
  reader accepts both. If the tag needs a format version, the version
  goes up and the reader still decodes version 1 as inline. Tom's order:
  "Old data needs to work and be safe. New data needs to be safe."
  It does: an entry holding a manifest candidate is written at version
  2, each LFS value after a form byte (1 inline, 2 manifest), and every
  other entry stays version 1, byte for byte. Version 2 is refused for
  any other kind, and for an entry with no manifest candidate, so each
  entry still has one encoding.
- Every data piece is claimed by the commit that names the object: the
  AddLfsObject carries the data pieces' names beside the entry's value
  (the writer has them), and the commit's claims (DATA and brought) take
  them from there, as the inline form's do. The copy census, refill and
  purge read the manifest's name pieces from the store to find the data
  pieces (Tom, 2027-01-01: as designed before, the data pieces were named
  only inside the name-list pieces, which those readers do not read, and
  so were unclaimed).
- The manifest reader bounds the data-piece count by ceil(length /
  piece_bytes), and the length by the setting's upper bound, 64 GiB.
- Capacity: 8192 * E / 32 data pieces of E bytes, 256 * E^2 bytes. That
  is 64 GiB at E = 16 KiB and 64 PiB at 16 MiB.
- tools/ilmarinend.cpp:445's per-node check goes. A node whose extent is
  under 16 KiB is refused at start, naming its extent and the setting's
  upper bound. The PUT's bounds are the setting's alone.
- The claims' scale (Dagda, 01-01, traced in its code, not run): one
  commit claims every data piece and name piece. At Dagda's default
  extent, 16 MiB, 64 GiB is 4,096 pieces, inline and inside every Dagda
  bound. Only a small extent is affected: 64 GiB at 16 KiB is about 4.2
  million claims in one commit. Dagda has tested 50,000 ids in a commit.
  Past 2^18 claims owed to members that do not hold the pieces, Dagda
  refuses the commit whole. Below that, memory and the single deadline
  are unmeasured. This is Dagda's cap, sent to LDC. LDC's conditions:
  - Until Dagda's fix is in a pinned tag, the setting's docs say so in
    plain terms: a node with a small extent may not commit an object of
    more than 50,000 pieces (length divided by the extent), and the
    docs say how the refusal looks.
  - An oversized commit is refused whole, with Dagda's evidence passed
    through and nothing half-written. A red proves it, if a fixture can
    lower the bound within Dagda's present code; otherwise there is none.
  - Once Dagda's fix is pinned, one case runs at the design's real count
    (64 GiB at a 16 KiB extent), in the gate, with no sampled substitute.

Dagda's, not built here: a piece written at one node's extent must fit on
every node holding a copy. A cluster with mixed extent sizes may refuse a
copy of any large object, pack pieces included. Dagda answered: one
extent size per cluster, enforced by Dagda at store open; Ilmarinen's docs
state the rule and nothing here checks it.

## Limits this imposes

None new: each of the six keeps its present bounds and default
(node/settings.h:35-70). ls_refs.max_prefixes defaults to git's 65536.
The others have no git equivalent, being a host's own (public URL, LFS
size, the index rule's thresholds, the idle deadline). The snapshot
is one record per setting, six in all, and its reads are bounded by the
directory's deadline.

## Reds, each seen failing first

1. Two nodes read one value: set on node 0, both nodes' current() give it.
2. A PUT on node 0 is seen by node 1's snapshot on stepped time, with no
   restart, and node 1's next request is served by it (an ls-refs past
   the new prefix bound lists every ref).
3. A cluster key in a node's file or flags is refused at start, naming
   the key.
4. An out-of-bounds or wrongly typed PUT is 422, and nothing is written.
5. A DELETE returns the default.
6. A record of another encoding version is refused, and the last good
   snapshot stays.
7. A node waits for its first read before it serves.
8. An LFS upload past the current value is 413, after a PUT lowered it
   and with the route unchanged: (a) on its Content-Length, (b) on a
   chunked body, counted as it arrives (LDC).
9. stop() during a read or a retry: nothing more is called.
10. An object past 8192 pieces at a small extent is stored on one node
    and read back on another.
11. An inline object's entry is unchanged in its bytes, and a version-1
    entry written by today's encoder reads back the same.
12. A manifest whose piece count disagrees with its length is refused.
