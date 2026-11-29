# SSH on Dannan (the Dannan session, 2026-11-29)

Asked by Ilmarinen on 2026-11-29: what Dannan's crypto covers for SSH, and
whether an SSH server belongs in Dannan. This is the Dannan session's
answer, read from Dannan's headers at develop `7711077`, recorded as input
to the design. The decision is Tom's.

## 1. What Dannan has now

From `identity/crypto.h`, `signing.h` and `secure_memory.h`.

- **Key exchange.** `curve25519-sha256` is covered: `x25519_generate`,
  `x25519_shared` and `sha256` are all it needs. `ecdh-sha2-nistp256` is
  not: there is no P-256 ECDH, only ES256 signing, and modern clients do
  not need it.
- **Post-quantum key exchange.** None. OpenSSH 10's default is
  `mlkem768x25519-sha256`, and recent clients warn on a connection without
  a post-quantum exchange, so ML-KEM-768 is in scope from the start. Debian
  13's OpenSSL 3.5 has ML-KEM, so it is a thin wrapper, not hand-written
  crypto.
- **Host key.** `ssh-ed25519` is covered: `SigningKey::sign` gives the raw
  64-byte signature SSH uses. The private key stays inside OpenSSL and
  leaves only as PKCS#8 in a `Secret`.
- **User keys.**
  - `ssh-ed25519`: covered by `verify()`, with a small helper wrapping
    SSH's raw 32-byte key as SubjectPublicKeyInfo.
  - `ecdsa-sha2-nistp256`: `verify()` takes ES256 as raw r||s, so SSH's
    mpint pair and EC point need converting, another small helper.
    nistp384 and nistp521 are not covered.
  - `rsa-sha2-256`: `verify_rs256` is exactly RSASSA-PKCS1-v1_5 with
    SHA-256, for 2048 to 8192-bit moduli. `rsa-sha2-512` is not covered:
    there is no SHA-512. `ssh-rsa` with SHA-1 stays refused.
  - `sk-ssh-ed25519` and `sk-ecdsa` (FIDO keys): not covered, but they are
    Ed25519 or ES256 underneath, with a flags and counter prefix.
- **Ciphers.** `aes256-gcm@openssh.com` is covered: `aes_gcm_seal` and
  `aes_gcm_open` take an explicit 12-byte nonce and associated data, and the
  `_into` forms do not allocate per packet. `aes128-gcm` is not (the key is
  fixed at 32 bytes). `chacha20-poly1305@openssh.com` is not: it is
  OpenSSH's own two-key construction, not RFC 8439, and needs raw ChaCha20
  and Poly1305, which OpenSSL has.
- **MACs.** AEAD ciphers need none. `hmac_sha256` exists if etm MACs are
  ever wanted; `hmac-sha2-512` is not covered.
- **Secure memory.** Covered: `SecureBytes` and `Secret` are locked memory,
  and `harden_process` disables core dumps.

The gaps that matter: ML-KEM-768, SHA-512 (with HMAC-SHA-512), OpenSSH's
chacha20-poly1305, SSH key-format helpers for Ed25519, P-256 and RSA, and
optionally P-384 and P-521 verification. All are wrappers over OpenSSL,
which Dannan already links: no new dependency.

## 2. Where it belongs

Dannan's recommendation is a split.

- **In Dannan:** the generic SSH server listener, beside `listen/` and the
  HTTP core coming in 0.13.0: the transport (RFC 4253) and key exchange,
  with rekeying; user authentication by public key, the decision handed to
  the hosted system through a callback, never a key list Dannan keeps; the
  connection protocol (channels, windows, exec requests, exit status).
- **In Ilmarinen:** everything git-specific: keys to users, authorisation
  per repository, and running upload-pack and receive-pack behind an exec
  request.

Why the generic part belongs in Dannan: every primitive has to be in
Dannan anyway, since no project keeps its own crypto; an SSH listener needs
what Dannan's listeners already have (carrier and connection limits,
`RateLimiter` and `Backoff` for failed authentications, deadlines on every
wait, the executor rule); and other hosted systems could then serve SSH
without a second implementation.

Against libssh: it runs its own event loop and blocking calls, which does
not fit the executor rule, and it would be a new dependency where
hand-writing is the stack's preference.

If only Ilmarinen ever wants SSH, the placement rule (the lowest project
all users reach) would put the listener in Ilmarinen; the crypto half stays
in Dannan regardless.

## 3. When, if Tom agrees

- 0.13.0 is full: the register layer, the HTTP core, the DNS client and
  slow peers.
- 0.14.0 (mid-December): the Boost move and atomic commit. The crypto
  additions could ride in it as additions, with no ABI cost.
- The SSH listener itself: 0.15.0, roughly January, after its design is
  agreed. The ordering is Tom's to change.
- Meanwhile Ilmarinen can serve smart HTTP on 0.13.0's HTTP core.

Nothing is written in Dannan for this until the design is agreed; the
Dannan session will send the listener's interface to Ilmarinen to read
first.
