# Installing a cluster

An Ilmarinen cluster is one or more nodes, every one the same, each running
`ilmarinend` from the `ilmarinen` Debian package (Debian trixie,
arm64), with a TCP load balancer in front. No node is special: every node
accepts every push and serves every fetch, even when it is the only one
working. A push is acknowledged once the node that took it has stored it,
and spreads to the others from there; a push to the same ref on two nodes
that could not reach each other becomes a conflicted ref when they meet.

## Installing the package

The package and the Dannan and Dagda libraries it needs are in one signed apt
repository, for Debian trixie on arm64:

```sh
sudo curl -fsS -o /etc/apt/sources.list.d/tomcully.sources https://tomcully.com/apt/tomcully.sources
sudo apt update
sudo apt install ilmarinen
```

## Building the package

On Debian trixie, with Dannan's `libdannan-dev` and Dagda's `libdagda-dev`
installed at the versions `debian/control` names:

```sh
sudo apt install dpkg-dev
sudo apt build-dep ./
tools/build-deb.sh
```

The package is written to `build-deb/`. The tests run inside the build;
`DEB_BUILD_OPTIONS=nocheck` skips them.

A package is a release only when it is built at an `x.y.z` tag on `main`,
from a clean tree, and the tag is the version `CMakeLists.txt` says; it is
then versioned `x.y.z`. Any other build is a snapshot, versioned after the
last tag and the commit (`0.1.0+git3.gabc1234`), for testing and direct
installation only. `tools/build-deb.sh --stage <incoming>` copies a release
into `<incoming>/ilmarinen` for the apt repository, and refuses a snapshot.

## Each node

1. Install the package. The service, `ilmarinen.service`, is installed
   disabled, with the `ilmarinen` system user, `/etc/ilmarinen/config.yaml`
   (the example, `config/config.yaml`) and an empty
   `/etc/ilmarinen/secrets.yaml`.
2. Put the cluster's key, the same file on every node, in
   `/etc/ilmarinen/cluster.key`, owned `root:ilmarinen`, mode 0640.
3. Put the node's TLS certificate chain and key in `/etc/ilmarinen/tls/`
   (`cert.pem`, `key.pem`), owned `root:ilmarinen`, mode 0640. The key is
   ECDSA or Ed25519, and nothing in the chain is signed with RSA.
4. Set `/etc/ilmarinen/config.yaml`:
   - `cluster.bootstrap`: one or more nodes already in the cluster, as
     `HOST:PORT`; empty on the first node only.
   - `storage.data.path`, `.limit` and `.reserve_free`: the DATA directory,
     where packs' bytes live, on the node's SSD. A path outside
     `/var/lib/ilmarinen` is also named in a systemd drop-in
     (`ReadWritePaths=`), since the service may write nowhere else.
   - `storage.control.limit`: the most bytes of control objects (packs'
     indexes, repositories' trees) the store keeps under `cluster.state`;
     unset, `storage.data.limit`. A node that reaches it refuses pushes.
   - `https.listen.port`, and `https.trusted_proxies`: the load balancers'
     addresses.
   - `gate.backoff_most_ms`: the longest a starting node waits before it
     asks again whether a space has caught up, once reads of its peers'
     heads keep failing; 30 s unless set, 1 s to 1 hour. Each failed read
     is logged with its count in a row, as a warning from the third.
   - `await.retry_first_ms` and `await.retry_longest_ms`: a node waiting for
     the shard count reads it again by itself after a read that could not
     happen, 1 s later at first, doubling up to 60 s, for as long as it
     waits; it never gives up. Each wait is logged with its attempt number
     and the time to the next.

   What every node must hold alike is not here but in the cluster (below,
   "The cluster's settings"); a node whose file names one of those is
   refused at start.
5. Make the node's key custody once, and seal its root as the systemd
   credential the service loads (`ilmarinen-custody`, named by
   `cluster.custody.credential`):

   ```sh
   runuser -u ilmarinen -- ilmarinend --config /etc/ilmarinen/config.yaml \
       --cluster-state /var/lib/ilmarinen --init-custody \
     | systemd-creds encrypt --name=ilmarinen-custody - \
       /etc/credstore.encrypted/ilmarinen-custody
   ```

   The root is printed once, into the pipe, and kept nowhere else in clear.
6. Start it: `systemctl enable --now ilmarinen`.

`ilmarinend --help` lists every setting; each may also be given as a flag or
an `ILMARINEN_` variable.

The service logs to the journal. When the HTTP server has more requests in
flight than it takes, it answers 503 and the journal says so at WARN: the
first at once, and those after it as one count a minute until a minute passes
without one. `GET /api/v1/node/peers` gives the requests in flight and the
limit.

## Making the cluster

Once the first nodes are up, make the cluster once, on one node, with its
service stopped:

```sh
systemctl stop ilmarinen
systemd-run --pipe --wait --quiet --uid=ilmarinen --gid=ilmarinen \
    -p LoadCredentialEncrypted=ilmarinen-custody \
    ilmarinend --config /etc/ilmarinen/config.yaml \
    --cluster-state /var/lib/ilmarinen init > admin-token
systemctl start ilmarinen
```

`init` opens the node's custody as the service does, so it runs under
`systemd-run` with the same credential.

`init` writes the cluster's shard count (`init.shards`, default 16), which is
fixed from then on. Until it is written, every node reports itself not ready
and answers git with 503.

It also makes the first user, the cluster's administrator (`init.admin`,
default `admin`), and prints that user's personal access token, scoped
`admin`, on standard output. The token is printed once and kept nowhere:
store it as a secret. Running `init` again changes nothing, says the count
and the administrator already standing, and prints no token.

## The cluster's settings

Six settings every node must hold alike are kept in the cluster's store, not
in a node's file, and set once for the whole cluster through the REST API with
the administrator's token. Every node takes a change as it lands, with no
restart.

| Setting | What | Default |
|---|---|---|
| `https.public_url` | the cluster's URL as clients call it, `https://<host>[:<port>]` with no path; the REST API's clone URLs and Git LFS's action URLs begin with it | none |
| `lfs.max_object_bytes` | the longest Git LFS object taken, 1 byte to 64 GiB | 2 GiB |
| `ls_refs.max_prefixes` | how many ref prefixes a client may name in one listing before it is sent every ref, as git does | git's 65536 |
| `https.idle_ms` | how long a transfer may stop moving before it is closed | 120000 (two minutes), held there for now |
| `maintenance.index.max_unnamed_packs` | a repository's indexes are built again once they leave out more packs than this | 16 |
| `maintenance.index.growth_divisor` | or packs holding more than this part of the objects they name (4: a quarter) | 4 |

For example, the URL:

```sh
api=https://git.example.org/api/v1
auth="Authorization: Bearer $(cat admin-token)"
curl -sf -X PUT -H "$auth" -H 'Content-Type: application/json' \
  -d '{"value":"https://git.example.org"}' $api/settings/https.public_url
```

`GET $api/settings` lists all six with their values, defaults and bounds; a
`DELETE` returns one to its default. A value outside its bounds is refused with
`422`, naming them, and nothing is written. Every node's git routes keep
`https.idle_ms` at 120000 for now, as they are added, so a `PUT` of it is
refused with `422`, naming that value. `docs/api.md` has the rest.

## Users, tokens and repositories

Accounts are made through the REST API (`docs/api.md`), with the
administrator's token as a Bearer token. For example, a user, a token for git,
and a repository:

```sh
api=https://git.example.org/api/v1
auth="Authorization: Bearer $(cat admin-token)"
curl -sf -H "$auth" -H 'Content-Type: application/json' \
  -d '{"name":"ada","email":"ada@example.org"}' $api/users
curl -sf -H "$auth" -H 'Content-Type: application/json' \
  -d '{"name":"laptop","scopes":["repo:write"]}' $api/users/<id>/tokens
curl -sf -H "$auth" -H 'Content-Type: application/json' \
  -d '{"owner":"ada","name":"engine"}' $api/repos
```

The token's `token` member is shown once. git uses it as the password of
`https://git.example.org/ada/engine.git`, with any user name. Git LFS needs
nothing more: its objects are stored in the cluster at the repository's own
`info/lfs`, with the same credentials and access as git. The locks API is not
served, so `git lfs lock` is not available.

## The load balancer

`deploy/haproxy.cfg` is an example HAProxy configuration. It passes the TLS
connection through to any node, prefixed with a PROXY protocol v2 header, and
keeps a node in rotation while its `GET /health` answers 200. Its client and
server timeouts are at least 120 s, the nodes' idle (`https.idle_ms`), and
its server timeout also covers storing the largest Git LFS object the cluster
takes: a node answers an upload only once the object is stored, and sends
nothing while it is (see "Limits").

Where HAProxy on a node already terminates HTTPS for other services on the
same address and port, Ilmarinen shares it by SNI. Port 443 becomes a TCP
frontend that reads the TLS hello's server name, sends the cluster's name to
the local `ilmarinend` and everything else, unchanged, to the existing HTTPS
frontend, moved to an internal `abns@` bind that accepts PROXY, so client
addresses and `forwardfor` stay right:

```
frontend site_tls
    mode tcp
    option tcplog
    bind <address>:443
    tcp-request inspect-delay 5s
    tcp-request content accept if { req.ssl_hello_type 1 }
    use_backend ilmarinen if { req.ssl_sni -i git.example.org }
    default_backend site_https_internal
backend site_https_internal
    mode tcp
    server https abns@site_https send-proxy-v2
backend ilmarinen
    mode tcp
    server ilmarinen 127.0.0.1:8443 send-proxy-v2

frontend site_https
    bind abns@site_https accept-proxy ssl crt ... alpn h2,http/1.1
    ...
```

`https.trusted_proxies` then names `127.0.0.1/32`. A client with no SNI goes
to the existing frontend, as before.

Where each site of the cluster has its own HAProxy, each falls back to the
others' nodes when its own is not ready. The local node is checked on its
own address, which is no trusted proxy, so the check carries no PROXY
header; the other sites' nodes are reached directly on their HTTPS port, as
plain clients, never through their HAProxy, so nothing loops:

```
backend ilmarinen
    mode tcp
    option httpchk GET /health
    http-check expect status 200
    option allbackups
    default-server check check-ssl verify none check-sni git.example.org inter 5s fall 2 rise 2
    server local 127.0.0.1:8443 send-proxy-v2 addr <this node's address> port 8443
    server site-b <site b's address>:8443 backup
    server site-c <site c's address>:8443 backup
```

A client served by another site's node appears in that node's log with the
forwarding site's address.

## Limits

A push past one of these is refused, and nothing of it is kept:

| What | Most |
|---|---|
| A push's pack | 4 GiB, 1,048,576 objects |
| One object in a pack, inflated | 256 MiB |
| A chain of deltas in a pack | 50 |
| Refs in one push | 4,096 |
| A Git LFS object | `lfs.max_object_bytes`, 2 GiB unless set, 64 GiB at most |

They are fixed, all but the last. A file past 256 MiB goes in Git LFS. A
transfer that stops moving is closed after two minutes (`https.idle_ms`), and
so is an upload that sends less than 64 KiB in that time. One that keeps moving
has 6 hours for a fetch, and a push has an hour from the end of its upload to
its answer. A Git LFS download is sent 1 MiB at a time, each read from the
store given two minutes, so a download of any length that keeps moving is sent
whole; finding the object has the fetch's 6 hours. The REST API's own limits
are in `docs/api.md`.

A Git LFS object is stored in pieces of the store's extent, 16 MiB, the same on
every node (this version has no setting for it), so the longest object, 64 GiB,
is 4,096 pieces. After an upload's last byte, the node writes the object's
pieces to the store, each within two minutes, then commits it, within 60 s and
1 ms a piece, and answers only then: the load balancer's server timeout must
be at least the time the slowest node takes to store `lfs.max_object_bytes`.
A commit that cannot happen now (the store's peers out of reach, or its
deadline passed) is answered `503` with `Retry-After`, "this node cannot serve
the repository now; try again", and the node logs the store's reason with the
repository's path. An object of 4,096 pieces is inside what the store has
been tested with, 50,000 in one commit. A large Git LFS object reaches a node that lacks it one piece at a
time from each peer, so it is slow to replicate.

Deleting a repository or a Git LFS file does not give its disk space back:
this version frees none of it, on any node. Size the disks for all that is
ever pushed.

## Operating

- A push is acknowledged once the node that took it has its objects and its
  ref change on disk; copies to the other nodes follow. A push reported done
  is lost if that node's disk is lost before it has been copied: its refs
  move back, and its objects remain, unnamed, until the collector's 30-day
  grace ends. The client that pushed still holds every object it pushed.

- `systemctl reload ilmarinen` reloads the TLS certificate; a pair that does
  not load leaves the old one serving.
- `systemctl stop ilmarinen` drains: the node leaves the load balancer's
  rotation, the transfers in flight end, then it stops. Once it says it is
  not ready it serves on for `https.drain_grace_ms`, 15 seconds by default,
  so the load balancer's health check sees it leave before its listener
  closes; it waits the whole grace even when nothing is connected. A build of a
  repository's indexes is not finished: it is waited for up to 10 seconds, and
  the next push to that repository, or fetch from it, asks for it again.
  A transfer still open once the drain has ended is cut, and waited for up to
  10 seconds before the store stops and as long after it. A push cut while its
  commit was out is told that it is not confirmed: it may have been made, which
  a fetch tells. If one is held even
  then, the daemon logs an error naming the service and exits with a failure;
  the store has been stopped by then.
- Removing the package keeps `/etc/ilmarinen`; purging it removes
  `/etc/ilmarinen` and keeps `/var/lib/ilmarinen`, the node's identity and
  store.

## Restoring a node

For one node put back from a backup of its state into a cluster that carried
on without it. A node that hears no peer reports itself ready and takes
pushes, so neither `GET /health` nor the load balancer keeps clients off a
restored node: these steps do.

1. Take the node out of service at every load balancer that names it, the
   other sites' included (in HAProxy, `disabled` on its `server` line), and
   refuse clients that call its HTTPS port directly.
2. With `ilmarinend` stopped, restore the files. Never start a copy of a
   node's state while the node it was copied from still runs: both would
   write as one author. Use no backup that will be 30 days old before the
   node has caught up (step 5), counted from when the node was stopped for
   it. The other nodes keep the record of a removal for 30 days; after that,
   a state with commits they never saw can bring back an account, SSH key,
   token or ref that was removed. Nothing refuses an older one, so check its
   age. The same holds for a node that was switched off that long.
3. Before the first start, mark every space's author as broken. Never leave
   this out, however new the backup: the node would count its commits on from
   the backup's number, and the others drop, with no error and no line in a
   log, commits under numbers they have already seen from it. Acknowledged
   writes can then be lost at every node, not only at this one. Keeping
   clients off is not enough, since the node commits by itself. With the mark it
   writes under a new author id. A node that was only switched off does not
   need it. It removes each file at its first commit in that
   space:

   ```sh
   for space in /var/lib/ilmarinen/dagda/heads/*/; do
     install -o ilmarinen -g ilmarinen -m 0600 /dev/null "${space}author-chain-broken"
   done
   ```

4. Start it, and ask the node itself, not the load balancer, with an
   administrator's `admin` token:
   `GET /api/v1/node/peers?expect=2` in a cluster of three; `expect` is the
   number of the other nodes (`docs/api.md`).
5. **No client reaches the node until that answers `"caught_up": true`.** An
   answer of false names what is missing: ask again once its peers are
   reachable.
6. Put it back in service at every load balancer.

A write the node took while alone, and lost with its disk, is gone; no check
shows it.

A push is one such write. A node cut off from the others still accepts
pushes, holding the pack and its index alone, and copies both to the others
once it is back in touch. If it is lost for good before then, those pushes
are lost with it: push them again from a clone that has them. The multi-pack
and reachability indexes are not at risk: they are named only once a majority
of the nodes hold them, and a repository whose multi-pack index cannot be read
is served without it until the next push or fetch has it made again.

`"caught_up": true` is about the repositories' heads, not the copies of their
packs. Do not count on a node that lost pieces, by a replaced disk or an older
backup, being filled again by itself: it reads a piece it lacks from a node
that holds it. So never replace or restore a second node on the strength of
the first having refilled. `GET /api/v1/repos/{id}/copies` counts the copies
of each of a repository's pack pieces and says which nodes lack one; it does
not count Git LFS objects.

Once the check in step 5 passes, `POST /api/v1/node/claims` at the restored
node, again while any space's `finished` is false, then
`GET /api/v1/node/claims` at each node until `complete` is true. That makes
again the claims on the pack indexes and tree nodes which a node that lost its
state no longer holds (`docs/api.md`). It claims no pack or Git LFS piece: if
that node loses those pieces again, the refill below brings them back, and
nothing else is sure to.

Then `POST /api/v1/node/refill` at the restored node, again until `complete`
is true. It fetches to the node's own stores each index, tree node, pack piece
and Git LFS piece they do not hold. It fetches copies and makes no claim, so
it is no replacement for the step before it. An object it lists under
`missing_objects` was supplied by no node: look for it on a node that is down
or in a backup before anything else is replaced.
An object the cluster was placing on the node at the same moment is counted
under `held`, not `fetched`; nothing else in the answer changes.

Copy the backup into place, never move it, and keep it until the refill is
`complete` at every node.

## Replacing a node's DATA disk

A node whose DATA directory comes back empty, with its state kept, stays
offline for that disk and never reports ready: the log says `storage backend
offline ...: known backend marker is absent`, then `no disk online of 1`.
That refusal is deliberate. A disk that failed to mount looks empty, and taking
it would write the store onto the root filesystem.

To take a new, empty disk in its place:

1. Make sure the empty directory really is the new disk, mounted: `findmnt`
   on the DATA path names the new filesystem, not `/`. This check is the only
   thing between the step below and a store written to the wrong disk.
2. Take the node out of service at every load balancer, as for a restore, and
   stop `ilmarinend`.
3. Delete the one file that records the old disk, and nothing else. Its name
   is the SHA-256 of the DATA path exactly as the configuration writes it
   (`storage.data.path`; a trailing `/`, if written, counts):

   ```sh
   id=$(printf %s /var/lib/ilmarinen/data | sha256sum | cut -c1-64)
   rm /var/lib/ilmarinen/dagda/backend-identities/$id.id
   ```

4. Start it. It takes the empty disk as new and reports ready.
5. `POST /api/v1/node/refill` at the node, again until `complete` is true,
   as under "Restoring a node". The store's own repair makes again only what
   a write still owes and what the node's claims name; no pack or Git LFS
   piece comes back without the refill. Then put the node back in service.

The old disk's ledger directory under `/var/lib/ilmarinen/dagda/ledger/` is
left behind; it is harmless.

## Upgrading

From 0.2.0, six settings are the cluster's and not a node's (above, "The
cluster's settings"). A node whose file, flags or `ILMARINEN_` variables name
one is refused at start, and exits, with for example:

```
/etc/ilmarinen/config.yaml: https.public_url is a cluster setting: PUT /api/v1/settings/https.public_url
```

Before the first node runs 0.2.0, read the values the nodes' files hold, and
once the cluster runs it, set each one that is not its default once, for the
whole cluster:

```sh
curl -sf -X PUT -H "$auth" -H 'Content-Type: application/json' \
  -d '{"value":"https://git.example.org"}' $api/settings/https.public_url
```

Then remove these from every node's file, variables and unit:

- `https.public_url`
- `lfs.max_object_bytes`
- `ls_refs.max_prefixes`
- `https.idle_ms`: not set for now, every node keeps 120000 (above)
- `maintenance.index.max_unnamed_packs`
- `maintenance.index.growth_divisor`

The example `/etc/ilmarinen/config.yaml` of earlier packages named
`https.idle_ms`; a file kept from one must lose it too.
