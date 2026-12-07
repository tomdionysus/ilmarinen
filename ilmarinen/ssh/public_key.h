//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A user's SSH public key, as a .pub file holds it (OpenSSH's one line,
// "<type> <base64> [comment]") and as sshd hands it to the
// AuthorizedKeysCommand (%t and %k), and its SHA-256 fingerprint as
// ssh-keygen -l prints it. Read by the key REST endpoints and by
// `ilmarinen-ssh keys`, so the two take exactly the same keys.
//
// Only ssh-ed25519 (RFC 8709) and ecdsa-sha2-nistp256 (RFC 5656) are taken
// (design, section 6.3; plan TODO/2026-12-07-ssh.md): RSA, DSA, the other
// curves, security keys (sk-), certificates (-cert-v01) and any other name
// are refused, as is a blob whose own type is not the one named, or that is
// not exactly that type's fields. The point itself is the sshd's to verify,
// which it does with the signature; Ilmarinen holds no primitive of its own.
//
// It is a parser of untrusted input, bounded, and refuses what it does not
// understand; a refusal's message never echoes the key.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ilmarinen::ssh {

enum class KeyType : uint8_t { ed25519, ecdsa_p256 };

// The type's name as OpenSSH writes it.
std::string_view key_type_name(KeyType type) noexcept;

struct PublicKey {
  KeyType type = KeyType::ed25519;
  // The key in SSH's wire form, the bytes the base64 carries.
  std::vector<uint8_t> blob;
  // A .pub file's comment, or empty.
  std::string comment;
  friend bool operator==(const PublicKey&, const PublicKey&) = default;
};

struct KeyLimits {
  // The longest line or base64 taken, in bytes.
  size_t max_bytes = 4096;
  // The longest comment taken.
  size_t max_comment = 255;
};

class KeyRefused : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

using Fingerprint = std::array<uint8_t, 32>;

// The key a .pub file's line holds, a trailing newline (LF or CRLF) taken
// off. Throws KeyRefused for anything else, an authorized_keys line's
// options included.
PublicKey parse_key_line(std::string_view line, KeyLimits limits = {});

// The key sshd names, its type and its base64 apart. Throws KeyRefused.
PublicKey parse_key(std::string_view type, std::string_view base64, KeyLimits limits = {});

// The SHA-256 of a key's blob, and its text, "SHA256:" and the base64
// without padding, as ssh-keygen -l prints it.
Fingerprint fingerprint_of(std::span<const uint8_t> blob);
std::string fingerprint_text(const Fingerprint& fingerprint);
// The fingerprint that text names, or nothing.
std::optional<Fingerprint> parse_fingerprint_text(std::string_view text);

// The key's line, "<type> <base64>", with no comment.
std::string key_line(KeyType type, std::span<const uint8_t> blob);

}  // namespace ilmarinen::ssh
