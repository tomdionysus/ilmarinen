# Git HTTPS clients and an X25519MLKEM768-only listener

2026-12-06. For Lir and Dannan, after the 4b report (Lir's order). The
maintainer's rule: listeners are X25519MLKEM768 and ML-DSA-65 only, with no
classical fallback; classical is accepted only toward a named external
system, logged WARN each time, with a setting to refuse it.

## What was proved here

On a build node (Debian 13 arm64), against `openssl s_server -tls1_3
-groups X25519MLKEM768` with an ECDSA P-256 certificate:

| Client | TLS library | Result |
|---|---|---|
| `git` 2.47.3 (Debian package) | `git-remote-https` links libcurl-gnutls, GnuTLS 3.8.9-3+deb13u4 | handshake failed |
| the same, priority `NORMAL:+GROUP-X25519-MLKEM768` | GnuTLS | "Error -50 setting GnuTLS priority": the group is not built in (no leancrypto) |
| the same against a classical listener (control) | GnuTLS | TLS succeeded, reached HTTP |
| `curl` 8.14.1 (Debian package) | OpenSSL 3.5.9 | 200 |

So the failure is the key exchange group, and Debian's git cannot be
configured around it.

## What is known from vendors' notes (not yet tested here)

| Client | TLS library | Hybrid |
|---|---|---|
| Debian and Ubuntu `git`, every release | libcurl-gnutls; GnuTLS without leancrypto | no (proved on Debian 13) |
| GitHub Actions Ubuntu runners | Ubuntu's `git` (libcurl-gnutls) | no |
| Fedora 42+, RHEL 10 `git` | libcurl with OpenSSL 3.5 | yes, by default |
| RHEL 9 and older, Amazon Linux 2023 `git` | OpenSSL 3.0 to 3.2 | no |
| Alpine 3.22+ `git` | libcurl with OpenSSL 3.5 | yes |
| macOS, Apple's `git` (Xcode tools) | system curl, LibreSSL 3.3.6 | no (X25519 only) |
| macOS, Homebrew `git` | Homebrew curl, OpenSSL 3.5+ | yes |
| Git for Windows 2.51+, OpenSSL backend (installer default) | bundled OpenSSL 3.5.4 and later | yes |
| Git for Windows, Schannel backend | Windows Schannel | only on Windows 11 or Server 2025 updated from July 2026, with `X25519_MLKEM768` enabled by an administrator (`Enable-TlsEccCurve`); off by default |
| Git for Windows before 2.51 | OpenSSL 3.2 or older | no |
| git-lfs | Go crypto/tls | yes from Go 1.24 builds |

## Proposal

Hybrid-only cuts off every Debian and Ubuntu git, GitHub's Ubuntu runners,
Apple's git on macOS, RHEL 9 and older, and Windows Schannel by default:
most git clients in use today. The maintainer decides; the recommendation
is a named relaxation rather than a cut-off:

- `crypto::Relaxation` "git-https-classical-key-exchange": the git HTTPS
  listener also offers X25519 (classical ECDHE), after X25519MLKEM768 in
  preference, so a client that can do the hybrid always gets it. Accepted
  by default; `https.refuse_classical_key_exchange: true` refuses it.
- Logged WARN once per connection that negotiates a classical group, with
  the client's address and, once its request arrives, its `User-Agent`
  (`git/2.47.3`), so the population still on classical is measured, not
  guessed. The listener cannot tell a client's TLS library before the
  handshake, so the relaxation is by group, and the WARN names the client.
- The certificate stays ECDSA (WebPKI has no ML-DSA certificates a git
  client will accept): its own named relaxation, "webpki-ecdsa-certificate".
- The other external cases, each a named relaxation with its own refuse
  setting: certbot's ACME connection (Let's Encrypt), Ed25519 and ECDSA SSH
  user keys, and the SSH host key (until OpenSSH clients accept a
  post-quantum host key).

Sources: Microsoft's "ASP.NET, Kestrel and Schannel GA with TLS 1.3
Post-Quantum Cryptography" and "Windows, TLS 1.3 and Post Quantum Crypto
FAQ"; GnuTLS NEWS (3.8.8, 3.8.9, 3.8.10); Git for Windows release
announcements (2.51.1 to 2.55.0); almaforge.com's "Post-quantum SSH and
TLS 1.3 in practice" for macOS curl.
