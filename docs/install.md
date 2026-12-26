# Installing a cluster

An Ilmarinen cluster is one or more nodes, every one the same, each running
`ilmarinend` from the `ilmarinen` Debian package (Debian trixie, x86-64 or
arm64), with a TCP load balancer in front. No node is special: every node
accepts every push and serves every fetch, even when it is the only one
working. A push is acknowledged once the node that took it has stored it,
and spreads to the others from there; a push to the same ref on two nodes
that could not reach each other becomes a conflicted ref when they meet.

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
   - `https.public_url`: the cluster's URL as clients call it; the REST
     API's clone URLs and Git LFS's action URLs begin with it.
   - `lfs.max_object_bytes`: the longest Git LFS object taken, 2 GiB unless
     set.
   - `maintenance.index.max_unnamed_packs` and `.growth_divisor`: a
     repository's indexes are built again once they leave out more than 16
     packs, or packs holding more than a quarter (one part in 4) of the
     objects they name. The defaults suit most clusters.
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
server timeouts are at least the nodes' `https.idle_ms`.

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

## Operating

- `systemctl reload ilmarinen` reloads the TLS certificate; a pair that does
  not load leaves the old one serving.
- `systemctl stop ilmarinen` drains: the node leaves the load balancer's
  rotation, the transfers in flight end, then it stops. A build of a
  repository's indexes is not finished: it is waited for up to 10 seconds, and
  the next push to that repository, or fetch from it, asks for it again.
- Removing the package keeps `/etc/ilmarinen`; purging it removes
  `/etc/ilmarinen` and keeps `/var/lib/ilmarinen`, the node's identity and
  store.
