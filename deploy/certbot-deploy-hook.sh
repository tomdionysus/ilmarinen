#!/bin/sh
#
# Ilmarinen - The Forge
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# certbot's deploy hook for a node's own certificate: run by certbot with
# RENEWED_LINEAGE set, after an issue or a renewal. It refuses a pair with
# anything RSA in it (the key, any certificate in the chain, or any
# certificate's signature), puts the pair in /etc/ilmarinen/tls as the
# service reads it (root:ilmarinen, 0640), each file replaced whole, and
# reloads the service, which keeps the old pair serving if the new one does
# not load. Install it as /etc/letsencrypt/renewal-hooks/deploy/ilmarinen.

set -eu

TLS=${ILMARINEN_TLS:-/etc/ilmarinen/tls}
GROUP=${ILMARINEN_GROUP:-ilmarinen}
: "${RENEWED_LINEAGE:?run by certbot as a deploy hook}"

chain="$RENEWED_LINEAGE/fullchain.pem"
key="$RENEWED_LINEAGE/privkey.pem"

refuse() {
  echo "ilmarinen deploy hook: $1; $TLS left as it was" >&2
  exit 1
}

openssl pkey -in "$key" -noout -text 2>/dev/null | grep -q 'ASN1 OID:\|ED25519' || refuse "the key in $key is not ECDSA or Ed25519"

work=$(mktemp -d "$TLS/.deploy.XXXXXX")
trap 'rm -rf "$work"' EXIT
(cd "$work" && awk '/-----BEGIN CERTIFICATE-----/{n++} n{print > ("cert" n ".pem")}' "$chain")
[ -e "$work/cert1.pem" ] || refuse "no certificate in $chain"
for c in "$work"/cert*.pem; do
  text=$(openssl x509 -in "$c" -noout -text)
  echo "$text" | grep -q 'Public Key Algorithm: id-ecPublicKey\|Public Key Algorithm: ED25519' || refuse "a certificate in $chain has a key that is not ECDSA or Ed25519"
  echo "$text" | grep 'Signature Algorithm:' | grep -qiv 'ecdsa-with\|ED25519' && refuse "a certificate in $chain is not signed with ECDSA or Ed25519"
done

install -o root -g "$GROUP" -m 0640 "$chain" "$work/cert.pem"
install -o root -g "$GROUP" -m 0640 "$key" "$work/key.pem"
mv -f "$work/key.pem" "$TLS/key.pem"
mv -f "$work/cert.pem" "$TLS/cert.pem"
systemctl reload ilmarinen
