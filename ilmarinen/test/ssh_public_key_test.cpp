//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Users' SSH keys (design, section 6.3: ssh-ed25519 and ecdsa-sha2-nistp256
// only; plan TODO/2026-12-07-ssh.md, "The helper": any other type, RSA,
// DSA, P-384, P-521, sk- and -cert-v01 among them, and an unknown name,
// refused). The keys' wire forms are RFC 8709 section 4 and RFC 5656
// section 3.1; fingerprints are as ssh-keygen -l prints them. The fixtures
// are keys made by ssh-keygen for these tests, their fingerprints read from
// it.

#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "dannan/encoding/base.h"
#include "ilmarinen/ssh/public_key.h"

namespace ilmarinen::ssh {
namespace {

using ByteVector = std::vector<uint8_t>;

std::string fixture(const std::string& name) {
  std::ifstream in(std::string(ILMARINEN_TEST_FIXTURES) + "/ssh-keys/" + name, std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}

void append_string(ByteVector& out, std::string_view text) {
  const auto size = static_cast<uint32_t>(text.size());
  out.insert(out.end(), {static_cast<uint8_t>(size >> 24), static_cast<uint8_t>(size >> 16), static_cast<uint8_t>(size >> 8), static_cast<uint8_t>(size)});
  out.insert(out.end(), text.begin(), text.end());
}

ByteVector ed25519_blob(size_t key_bytes = 32) {
  ByteVector blob;
  append_string(blob, "ssh-ed25519");
  append_string(blob, std::string(key_bytes, '\x11'));
  return blob;
}

ByteVector p256_blob(std::string_view curve = "nistp256", size_t point_bytes = 65, char first = '\x04') {
  ByteVector blob;
  append_string(blob, "ecdsa-sha2-nistp256");
  append_string(blob, curve);
  std::string point(point_bytes, '\x22');
  if (!point.empty()) point[0] = first;
  append_string(blob, point);
  return blob;
}

std::string b64(const ByteVector& blob) { return dannan::encoding::base64(blob); }

TEST(SshPublicKey, AnEd25519PubFileIsReadWithItsFingerprint) {
  const auto key = parse_key_line(fixture("ed25519.pub"));
  EXPECT_EQ(key.type, KeyType::ed25519);
  EXPECT_EQ(key.comment, "test@ed25519");
  EXPECT_EQ(key.blob.size(), 51u);
  EXPECT_EQ(fingerprint_text(fingerprint_of(key.blob)), "SHA256:L1kMpxIhx/NkYuossa3vJkKussqJPvI4iZbQkYqykiE");
}

TEST(SshPublicKey, AP256PubFileIsReadWithItsFingerprint) {
  const auto key = parse_key_line(fixture("p256.pub"));
  EXPECT_EQ(key.type, KeyType::ecdsa_p256);
  EXPECT_EQ(key.comment, "test@p256");
  EXPECT_EQ(fingerprint_text(fingerprint_of(key.blob)), "SHA256:Dlc2GmvCgAuQKQ+pJoQHbbsWYF5LhLgN7MTJvL8F+t4");
}

TEST(SshPublicKey, TheKeySshdNamesIsTheSameKey) {
  const auto line = parse_key_line(fixture("ed25519.pub"));
  const auto named = parse_key("ssh-ed25519", b64(line.blob));
  EXPECT_EQ(named.type, line.type);
  EXPECT_EQ(named.blob, line.blob);
  EXPECT_EQ(named.comment, "");
  EXPECT_EQ(key_line(named.type, named.blob), "ssh-ed25519 " + b64(line.blob));
}

TEST(SshPublicKey, TheTypeNames) {
  EXPECT_EQ(key_type_name(KeyType::ed25519), "ssh-ed25519");
  EXPECT_EQ(key_type_name(KeyType::ecdsa_p256), "ecdsa-sha2-nistp256");
}

TEST(SshPublicKey, ALineWithNoCommentOrACrlfIsRead) {
  const std::string body = b64(ed25519_blob());
  EXPECT_EQ(parse_key_line("ssh-ed25519 " + body).comment, "");
  EXPECT_EQ(parse_key_line("ssh-ed25519 " + body + "\n").comment, "");
  EXPECT_EQ(parse_key_line("ssh-ed25519 " + body + " me@host\r\n").comment, "me@host");
  EXPECT_EQ(parse_key_line("ssh-ed25519 " + body + " two words").comment, "two words");
}

TEST(SshPublicKey, OtherKeyTypesAreRefused) {
  // RSA, P-384 and a certificate from ssh-keygen, each its own file.
  for (const char* name : {"rsa.pub", "p384.pub", "p256-cert.pub"}) {
    SCOPED_TRACE(name);
    EXPECT_THROW(parse_key_line(fixture(name)), KeyRefused);
  }
  for (const char* type :
       {"ssh-rsa", "rsa-sha2-256", "rsa-sha2-512", "ssh-dss", "ecdsa-sha2-nistp384", "ecdsa-sha2-nistp521", "sk-ssh-ed25519@openssh.com",
        "sk-ecdsa-sha2-nistp256@openssh.com", "ssh-ed25519-cert-v01@openssh.com", "ecdsa-sha2-nistp256-cert-v01@openssh.com", "ssh-ed448", "SSH-ED25519", ""}) {
    SCOPED_TRACE(type);
    EXPECT_THROW(parse_key(type, b64(ed25519_blob())), KeyRefused);
  }
}

TEST(SshPublicKey, ABlobOfAnotherTypeIsRefusedWhateverIsNamed) {
  ByteVector rsa;
  append_string(rsa, "ssh-rsa");
  append_string(rsa, "\x01\x00\x01");
  append_string(rsa, std::string(257, '\x33'));
  EXPECT_THROW(parse_key("ssh-ed25519", b64(rsa)), KeyRefused);
  EXPECT_THROW(parse_key("ssh-ed25519", b64(p256_blob())), KeyRefused);
  EXPECT_THROW(parse_key("ecdsa-sha2-nistp256", b64(ed25519_blob())), KeyRefused);
}

TEST(SshPublicKey, ABlobMustBeExactlyItsTypesFields) {
  EXPECT_NO_THROW(parse_key("ssh-ed25519", b64(ed25519_blob())));
  EXPECT_NO_THROW(parse_key("ecdsa-sha2-nistp256", b64(p256_blob())));
  for (const auto& blob : {ed25519_blob(31), ed25519_blob(33), ed25519_blob(0)}) EXPECT_THROW(parse_key("ssh-ed25519", b64(blob)), KeyRefused);
  auto trailing = ed25519_blob();
  trailing.push_back(0);
  EXPECT_THROW(parse_key("ssh-ed25519", b64(trailing)), KeyRefused);
  auto cut = ed25519_blob();
  cut.pop_back();
  EXPECT_THROW(parse_key("ssh-ed25519", b64(cut)), KeyRefused);
  // The curve named again, and the point uncompressed (RFC 5656 section 3.1, SEC 1 2.3.3).
  for (const auto& blob :
       {p256_blob("nistp384"), p256_blob("nistp256", 64), p256_blob("nistp256", 66), p256_blob("nistp256", 33, '\x02'), p256_blob("nistp256", 65, '\x02')}) {
    EXPECT_THROW(parse_key("ecdsa-sha2-nistp256", b64(blob)), KeyRefused);
  }
  ByteVector huge_length{0xff, 0xff, 0xff, 0xff};
  EXPECT_THROW(parse_key("ssh-ed25519", b64(huge_length)), KeyRefused);
}

TEST(SshPublicKey, Base64MustBeCanonical) {
  const std::string body = b64(ed25519_blob());
  EXPECT_THROW(parse_key("ssh-ed25519", body.substr(0, body.size() - 1)), KeyRefused);
  EXPECT_THROW(parse_key("ssh-ed25519", body + "="), KeyRefused);
  EXPECT_THROW(parse_key("ssh-ed25519", body.substr(0, 10) + " " + body.substr(10)), KeyRefused);
  EXPECT_THROW(parse_key("ssh-ed25519", "not base64!"), KeyRefused);
  EXPECT_THROW(parse_key("ssh-ed25519", ""), KeyRefused);
}

TEST(SshPublicKey, ALineWithOptionsOrControlBytesIsRefused) {
  const std::string body = b64(ed25519_blob());
  for (const std::string& line :
       {"restrict ssh-ed25519 " + body, "command=\"x\" ssh-ed25519 " + body, " ssh-ed25519 " + body, "ssh-ed25519  " + body, "ssh-ed25519\t" + body,
        "ssh-ed25519 " + body +
            " a\x01"
            "b",
        "ssh-ed25519 " + body + " a\nb", std::string("ssh-ed25519"), "ssh-ed25519 " + body + "\n\n"}) {
    SCOPED_TRACE(line);
    EXPECT_THROW(parse_key_line(line), KeyRefused);
  }
}

TEST(SshPublicKey, TheLimitsHold) {
  const std::string line = "ssh-ed25519 " + b64(ed25519_blob()) + " " + std::string(40, 'c');
  EXPECT_NO_THROW(parse_key_line(line, KeyLimits{line.size(), 40}));
  EXPECT_THROW(parse_key_line(line, KeyLimits{line.size() - 1, 40}), KeyRefused);
  EXPECT_THROW(parse_key_line(line, KeyLimits{line.size(), 39}), KeyRefused);
  const std::string body = b64(ed25519_blob());
  EXPECT_THROW(parse_key("ssh-ed25519", body, KeyLimits{body.size() - 1, 0}), KeyRefused);
}

TEST(SshPublicKey, ARefusalNeverEchoesTheKey) {
  const std::string body = b64(ed25519_blob(31));
  try {
    parse_key_line("ssh-ed25519 " + body + " secret-comment");
    FAIL() << "not refused";
  } catch (const KeyRefused& refused) {
    const std::string what = refused.what();
    EXPECT_EQ(what.find(body.substr(0, 16)), std::string::npos);
    EXPECT_EQ(what.find("secret"), std::string::npos);
  }
}

TEST(SshPublicKey, FingerprintTextIsReadBack) {
  const auto fingerprint = fingerprint_of(parse_key_line(fixture("ed25519.pub")).blob);
  EXPECT_EQ(parse_fingerprint_text("SHA256:L1kMpxIhx/NkYuossa3vJkKussqJPvI4iZbQkYqykiE"), fingerprint);
  for (const char* text : {"", "SHA256:", "sha256:L1kMpxIhx/NkYuossa3vJkKussqJPvI4iZbQkYqykiE", "SHA256:L1kMpxIhx/NkYuossa3vJkKussqJPvI4iZbQkYqykiE=",
                           "SHA256:L1kMpxIhx/NkYuossa3vJkKussqJPvI4iZbQkYqyki", "MD5:aa:bb", "L1kMpxIhx/NkYuossa3vJkKussqJPvI4iZbQkYqykiE"}) {
    SCOPED_TRACE(text);
    EXPECT_FALSE(parse_fingerprint_text(text).has_value());
  }
}

}  // namespace
}  // namespace ilmarinen::ssh
