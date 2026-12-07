//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A key line as a user pastes it into the REST API, and the type and base64
// sshd hands `ilmarinen-ssh keys`. Only KeyRefused may escape the parser. A
// key taken is ssh-ed25519 or ecdsa-sha2-nistp256, of its type's exact
// size; written again as a line it parses to the same key, and named apart
// as sshd names it, too; its fingerprint's text reads back to it.

#include <span>
#include <stdexcept>
#include <string>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/fuzz/seeds.h"
#include "ilmarinen/ssh/public_key.h"

namespace {

using namespace ilmarinen::ssh;

void fail(const char* what) { throw std::logic_error(std::string("ssh_public_key: ") + what); }

void check(std::span<const uint8_t> data) {
  const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
  PublicKey key;
  try {
    key = parse_key_line(text);
  } catch (const KeyRefused&) {
    return;
  }
  // RFC 8709 section 4 and RFC 5656 section 3.1, each field with its length.
  if (key.blob.size() != (key.type == KeyType::ed25519 ? 4 + 11 + 4 + 32 : 4 + 19 + 4 + 8 + 4 + 65)) fail("a blob not its type's size");
  const std::string line = key_line(key.type, key.blob);
  try {
    if (parse_key_line(line).blob != key.blob) fail("written again, a different key");
    const auto named = parse_key(key_type_name(key.type), line.substr(line.find(' ') + 1));
    if (named.type != key.type || named.blob != key.blob) fail("named apart, a different key");
  } catch (const KeyRefused&) {
    fail("written again, refused");
  }
  const auto fingerprint = fingerprint_of(key.blob);
  if (parse_fingerprint_text(fingerprint_text(fingerprint)) != fingerprint) fail("a fingerprint that does not read back");
}

const dannan::fuzz::Registration registration("ssh_public_key", check, [] {
  return ilmarinen::fuzz::seeds({
      "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOxSs7oCgEPFvrG5835qPgJ6m7q0Lt1ENQKnLcWYUt1f test@ed25519\n",
      "ecdsa-sha2-nistp256 "
      "AAAAE2VjZHNhLXNoYTItbmlzdHAyNTYAAAAIbmlzdHAyNTYAAABBBNjie2F9sQcJQY0viwUnjo7GFIzzMEFfaKiTQF/Cr9aLCQijYUXzMVSEy7uK4aQde048Jv6PmxTPShzAHpBVdyQ= "
      "test@p256",
      "ecdsa-sha2-nistp384 "
      "AAAAE2VjZHNhLXNoYTItbmlzdHAzODQAAAAIbmlzdHAzODQAAABhBA73hH2TY6cZPUQNkPsiJDyv9anPFV4N/"
      "YiiD5MXuDg4MV0ipySnzYWcht96ONJtTvnkiDOHcoXRNJ9L8lzt0eg6OgF40xL737oCv3XSxlsSiiS6MoIwGQYEjZr4ZhGSNg==",
      "ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAAAAQE= x",
  });
});

}  // namespace
