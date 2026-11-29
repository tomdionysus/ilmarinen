# What Dannan answered: SSH, zlib and SHA-1 (the Dannan session, 2026-11-29)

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

## 4. zlib and incremental SHA-1 (asked and agreed later the same day)

Tom decided zlib belongs in Dannan, not in Ilmarinen. Dannan agreed both
for 0.13.0, landing on its develop early, in this order: `Sha1Hasher` over
OpenSSL; then the vendored collision detector (SHA-1DC, the code git ships,
with the SHAttered pair as its test); then zlib with its fuzz target. Dannan
tells Ilmarinen as each lands. The shapes agreed, as Dannan sent them and
with Ilmarinen's three asks taken:

`dannan/encoding/zlib.h`, namespace `dannan::encoding`, a thin wrapper over
Debian's zlib1g with zlib's types kept out of the header:

```cpp
enum class Framing : uint8_t { zlib, raw };  // RFC 1950 (git's), or bare RFC 1951

class Inflater {
 public:
  struct Limits { uint64_t max_output = 64ull << 20; };   // per stream; refused past it
  explicit Inflater(Limits limits = {}, Framing framing = Framing::zlib);
  struct Step { size_t consumed = 0; size_t produced = 0; bool finished = false; };
  Step inflate(std::span<const uint8_t> input, std::span<uint8_t> output);
  bool finished() const noexcept;
  uint64_t total_in() const noexcept;
  uint64_t total_out() const noexcept;
  void reset();              // the next stream, same limits
  void reset(Limits limits); // the next stream, a new bound
};

class Deflater {
 public:
  explicit Deflater(int level = 6, Framing framing = Framing::zlib);
  struct Step { size_t consumed = 0; size_t produced = 0; bool finished = false; };
  Step deflate(std::span<const uint8_t> input, std::span<uint8_t> output, bool finish);
  void reset();
};

struct Inflated { Bytes bytes; size_t consumed = 0; };
Inflated inflate(std::span<const uint8_t> input, uint64_t max_output, Framing framing = Framing::zlib);
Bytes deflate(std::span<const uint8_t> input, int level = 6, Framing framing = Framing::zlib);
```

- `inflate` never allocates for output and throws `std::runtime_error`
  naming the reason, never the data.
- Input that runs past a stream's end is not an error: that call returns
  `finished = true` with `consumed` at the stream's last byte, less than
  `input.size()`. A pack's next object header follows directly, so this is
  how Ilmarinen finds where each object ends. Only a call made once
  `finished()` is already true throws.
- Ilmarinen sets `max_output` to each object's declared size, through
  `reset(Limits)`, reusing one `Inflater` across a pack.
- Both classes are movable, not copyable, one thread at a time.

In `dannan/identity/crypto.h`, beside `Sha256Hasher`:

```cpp
class Sha1Hasher {
 public:
  Sha1Hasher();
  void update(std::span<const uint8_t>);
  std::array<uint8_t, 20> finish();   // throws Sha1Collision when the input shows a collision attack
  static bool collision_detection() noexcept;  // false until the detector has landed
};
struct Sha1Collision : std::runtime_error { using std::runtime_error::runtime_error; };
```

The one-shot `sha1()` stays plain SHA-1. Until `Sha1Hasher` lands,
`ilmarinen::git::object_id()` joins the header and content into one span for
it (`ilmarinen/git/object.cpp`); that is replaced, and `ilmarinend` reports
at start whether pushes are screened for collisions.
