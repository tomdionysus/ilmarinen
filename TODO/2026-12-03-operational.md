# The first cluster: what "operational" means

The cluster is operational when every check below has passed on the three
sites, in order, on the packaged release, and the results are recorded in
`TODO/COMPLETED.md`. Real hosts and addresses are in `CLAUDE.local.md`; here
the sites are A, B and C, and the name is the cluster's public name.

Each check names what it proves. Anything disruptive on a site (a stop, a
firewall rule, a HAProxy or DNS change) is posted on the board and told to
the other sessions using that node first, and carries an armed revert.

## The name and the certificate

1. The name resolves, at its delegated name server, to the three sites'
   public addresses, TTL 60, no AAAA.
2. Each site's :443, asked for the name by SNI, presents a public ECDSA
   chain to ISRG Root X2 that verifies against the system's trust store;
   no certificate in it is RSA or signed by an RSA key. Each node's
   certificate is its own; its renewal, run once by hand, succeeds and is
   picked up by `systemctl reload ilmarinen`. An alert, not a gate: every
   node's served certificate has more than 25 days left; less means its
   renewal failed and is looked at by hand. All three validate
   `_acme-challenge.git.tomcully.com`, so two renewals within the TXT's TTL
   can see each other's value (site B's dry-run, 2026-12-06); Manannan is
   asked to serve that name with a TTL near 0 and to keep both values in
   the RRset when two nodes add at once.
3. Every other service on each site's :443 answers as before: its names,
   its own SNI rules, and a client with no SNI.

## git over the name

4. From outside the sites, with no option that loosens TLS: clone, push
   and fetch through the name, and through each site's address in turn
   (`--resolve`), all succeed.
5. A push through one site is fetched through each of the others straight
   after it is acknowledged.

## A node down

6. Each node in turn stopped (`systemctl stop`, which drains): clone, push
   and fetch through the name and through every site still succeed,
   including through the stopped node's own site, by its HAProxy
   fallback. Started again, it serves the pushes it missed.

## A push taken alone (design 4.4; Dagda's owed copies)

7. Two nodes stopped; a push to the third is acknowledged and fetched
   there. The two are started; once the third's owed copies are drained
   (the copy count of the push's pieces reaches the replication factor),
   the third is stopped, and a fresh clone through the other two holds the
   push, every object of it.

## A split (design 4.3)

8. The cluster port blocked between site A and sites B and C (a firewall
   rule on A, armed to revert), the other ports untouched. A different
   commit is pushed to the same branch on each side; both are acknowledged.
9. The rule removed: once the heads fold, every node advertises the
   branch under its own name with the candidate the cluster's order puts
   first, and each candidate under `refs/ilmarinen/conflicts/<ref>/<n>`;
   a client fetches both. A push whose old value is one of the candidates
   resolves the branch, and every node then advertises it whole.

## Deployment

10. Every node runs the `ilmarinen` package at the release tag, with
    Dannan's and Dagda's libraries from their packages; `ilmarinend
    --version` is the tag; the hand-installed build and its unit drop-in
    are gone.
11. The other systems on each node (their services and packages) are
    unchanged by Ilmarinen's install.

## The cutover from the hand-installed build

On each node in turn, the next only once the last answers its checks:

1. Post on the board; tell the sessions using the node.
2. Install Dannan's and Dagda's runtime packages at Ilmarinen's pins.
   Their package names carry their sonames, so they sit beside the
   versions other systems on the node use.
3. `systemctl stop ilmarinen` (it drains), then `systemctl disable
   ilmarinen`; move aside the hand-written unit in `/etc/systemd/system`
   and its drop-in, which would shadow the packaged unit.
4. Install the `ilmarinen` package keeping the existing configuration
   (`--force-confold`: the site's `config.yaml` is not the example's).
   The service user, the state directory, the sealed custody credential,
   the cluster key and the TLS pair are kept as they are.
5. `systemctl daemon-reload`, `systemctl enable --now ilmarinen`; the node
   answers `/health` 200 and its site's HAProxy takes it back.
6. Armed revert for steps 3 to 5: restore the unit and drop-in, which
   still point at the hand-installed build, and start it.
7. Once all three nodes pass check 10, remove the hand-installed build.

## What the package waits on

`debian/control` pins Dannan 0.13 and Dagda 0.6.0. The nodes take both from
the stack's apt repository, which holds Dannan 0.13.1 (take it; 0.13.0's
ABI) and Dagda up to 0.5.0; Dagda 0.6.0's packages go there at its tag, the
maintainer's step. The package builds once `libdagda-dev` 0.6.0 is there,
and the nodes install it beside `libdannan0.13` and `libdagda0.6.0`.

The certificate's deploy hook, `deploy/certbot-deploy-hook.sh`, is
installed on each node as `/etc/letsencrypt/renewal-hooks/deploy/ilmarinen`:
it refuses a pair with anything RSA in it, installs it whole into
`/etc/ilmarinen/tls` and reloads the service. On site A certbot sends its
updates to the DNS listener's LAN address (in `CLAUDE.local.md`); the
other sites to dns1's public address. The
challenge is proved first on a throwaway delegated name against Let's
Encrypt's staging, then the real name is delegated. Ilmarinen's own `.deb` is
copied to the nodes and installed from the file; putting it in the
repository is publishing, which waits on Tom.
