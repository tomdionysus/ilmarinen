//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// `ilmarinen-ssh keys %t %k`, sshd's AuthorizedKeysCommand (plan
// TODO/2026-12-07-ssh.md, "The pieces" and "The helper"): for a key the
// cluster holds it prints one line in sshd(8)'s AUTHORIZED_KEYS FILE FORMAT,
// `restrict,command="<helper> serve SHA256:<fp>" <type> <base64>`, and
// nothing otherwise. A key of any type but ssh-ed25519 and
// ecdsa-sha2-nistp256 (RSA, DSA, P-384, P-521, the sk- and -cert-v01 forms,
// an unknown name, a type its blob does not name) is refused before the
// cluster is asked, so it is never printed, even when its bytes match a held
// key (Lir, 2026-12-07). The executor rule: the answer is posted, never
// given inline.

#include <gtest/gtest.h>

#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <chrono>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/ssh/authorized_keys.h"
#include "ilmarinen/ssh/public_key.h"

namespace ilmarinen::ssh {
namespace {

using namespace std::chrono_literals;

std::string fixture(const std::string& name) {
  std::ifstream in(std::string(ILMARINEN_TEST_FIXTURES) + "/ssh-keys/" + name, std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}

// A .pub file's type and base64, as sshd hands them over in %t and %k.
std::pair<std::string, std::string> type_and_base64(const std::string& name) {
  std::istringstream line(fixture(name));
  std::pair<std::string, std::string> out;
  line >> out.first >> out.second;
  return out;
}

// The cluster, faked: it answers `answer` for every key, and keeps what it
// was asked.
class FakeKeyDirectory : public KeyDirectory {
 public:
  explicit FakeKeyDirectory(KeyAnswer answer) : _answer(std::move(answer)) {}

  void holds(const PublicKey& key, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(KeyAnswer)> done) override {
    asked.push_back(key);
    deadlines.push_back(deadline);
    boost::asio::post(executor, [answer = _answer, done = std::move(done)] { done(answer); });
  }

  std::vector<PublicKey> asked;
  std::vector<std::chrono::milliseconds> deadlines;

 private:
  KeyAnswer _answer;
};

KeyAnswer held() { return {KeyAnswer::Outcome::held, ""}; }

// The command run to its answer; none if it gave none.
std::optional<KeysOutput> run(KeyDirectory& keys, std::string_view type, std::string_view base64, std::string helper = "/usr/bin/ilmarinen-ssh") {
  boost::asio::io_context io;
  std::optional<KeysOutput> out;
  int answers = 0;
  keys_command(type, base64, keys, helper, 5s, io.get_executor(), [&](KeysOutput got) {
    ++answers;
    out = std::move(got);
  });
  EXPECT_FALSE(out) << "the answer was given inline";
  io.run();
  EXPECT_EQ(answers, 1);
  return out;
}

TEST(SshAuthorizedKeys, AHeldKeyIsOneRestrictedLineWithTheServeCommand) {
  FakeKeyDirectory keys(held());
  const auto [type, base64] = type_and_base64("ed25519.pub");
  const auto out = run(keys, type, base64);
  ASSERT_TRUE(out);
  EXPECT_EQ(out->out, "restrict,command=\"/usr/bin/ilmarinen-ssh serve SHA256:L1kMpxIhx/NkYuossa3vJkKussqJPvI4iZbQkYqykiE\" ssh-ed25519 " + base64 + "\n");
  EXPECT_EQ(out->err, "");
  EXPECT_EQ(out->status, 0);
  ASSERT_EQ(keys.asked.size(), 1u);
  EXPECT_EQ(keys.asked[0].type, KeyType::ed25519);
  EXPECT_EQ(keys.asked[0].comment, "");
  EXPECT_EQ(keys.asked[0], parse_key(type, base64));
  EXPECT_EQ(keys.deadlines[0], 5s);

  const auto [p256_type, p256_base64] = type_and_base64("p256.pub");
  const auto p256 = parse_key(p256_type, p256_base64);
  const auto p256_out = run(keys, p256_type, p256_base64, "/opt/ilmarinen/bin/ilmarinen-ssh");
  ASSERT_TRUE(p256_out);
  EXPECT_EQ(p256_out->out, "restrict,command=\"/opt/ilmarinen/bin/ilmarinen-ssh serve " + fingerprint_text(fingerprint_of(p256.blob)) +
                               "\" ecdsa-sha2-nistp256 " + p256_base64 + "\n");
  EXPECT_EQ(p256_out->status, 0);
}

TEST(SshAuthorizedKeys, AKeyNoOneHoldsPrintsNothing) {
  FakeKeyDirectory keys({KeyAnswer::Outcome::absent, ""});
  const auto [type, base64] = type_and_base64("ed25519.pub");
  const auto out = run(keys, type, base64);
  ASSERT_TRUE(out);
  EXPECT_EQ(out->out, "");
  EXPECT_EQ(out->status, 0);
  EXPECT_EQ(keys.asked.size(), 1u);
}

TEST(SshAuthorizedKeys, AnUnansweredQuestionPrintsNothingAndFailsWithoutTheKey) {
  FakeKeyDirectory keys({KeyAnswer::Outcome::failed, "ilmarinend did not answer within 5000 ms"});
  const auto [type, base64] = type_and_base64("ed25519.pub");
  const auto out = run(keys, type, base64);
  ASSERT_TRUE(out);
  EXPECT_EQ(out->out, "");
  EXPECT_NE(out->status, 0);
  EXPECT_NE(out->err.find("ilmarinend did not answer within 5000 ms"), std::string::npos) << out->err;
  EXPECT_EQ(out->err.find(base64), std::string::npos);
}

TEST(SshAuthorizedKeys, NoOtherTypeIsPrintedEvenWhenItsBytesMatchAHeldKey) {
  const auto [rsa_type, rsa] = type_and_base64("rsa.pub");
  const auto [p384_type, p384] = type_and_base64("p384.pub");
  const auto [cert_type, p256_cert] = type_and_base64("p256-cert.pub");
  const auto ed25519 = type_and_base64("ed25519.pub").second;
  const auto p256 = type_and_base64("p256.pub").second;
  const std::vector<std::pair<std::string, std::string>> refused = {
      {rsa_type, rsa},
      {"rsa-sha2-256", rsa},
      {"rsa-sha2-512", rsa},
      {"ssh-dss", ed25519},
      {p384_type, p384},
      {"ecdsa-sha2-nistp521", p256},
      {"sk-ssh-ed25519@openssh.com", ed25519},
      {"sk-ecdsa-sha2-nistp256@openssh.com", p256},
      {"ssh-ed25519-cert-v01@openssh.com", ed25519},
      {cert_type, p256_cert},
      {"ecdsa-sha2-nistp256", ed25519},
      {"ssh-ed25519", p256},
      {"x-unknown@example.com", ed25519},
      {"", ed25519},
      {"ssh-ed25519", ""},
      {"ssh-ed25519", ed25519.substr(0, ed25519.size() - 4)},
      {"ssh-ed25519", ed25519 + " "},
      {"SSH-ED25519", ed25519},
  };
  for (const auto& [type, base64] : refused) {
    SCOPED_TRACE(type + " " + base64);
    FakeKeyDirectory keys(held());
    const auto out = run(keys, type, base64);
    ASSERT_TRUE(out);
    EXPECT_EQ(out->out, "");
    EXPECT_EQ(out->status, 0);
    EXPECT_TRUE(keys.asked.empty()) << "the cluster was asked";
    if (!base64.empty()) {
      EXPECT_EQ(out->err.find(base64), std::string::npos);
    }
  }
}

TEST(SshAuthorizedKeys, TheHelperPathNeedsNoQuotingInsideTheCommand) {
  const auto key = parse_key_line(fixture("ed25519.pub"));
  EXPECT_EQ(authorized_line(key, "/usr/bin/ilmarinen-ssh"),
            "restrict,command=\"/usr/bin/ilmarinen-ssh serve SHA256:L1kMpxIhx/NkYuossa3vJkKussqJPvI4iZbQkYqykiE\" " + key_line(key.type, key.blob) + "\n");
  for (const std::string bad : {"", "ilmarinen-ssh", "bin/ilmarinen-ssh", "/usr/bin/ilmarinen\"-ssh", "/usr/bin/ilmarinen\\-ssh", "/usr/bin/ilmarinen ssh",
                                "/usr/bin/ilmarinen-ssh\n", "/usr/bin/$(id)", "/usr/bin/a;b", "/usr/bin/a'b"}) {
    SCOPED_TRACE(bad);
    EXPECT_THROW(authorized_line(key, bad), std::invalid_argument);
    FakeKeyDirectory keys(held());
    EXPECT_THROW(keys_command(key_type_name(key.type), "x", keys, bad, 5s, boost::asio::io_context().get_executor(), [](KeysOutput) {}), std::invalid_argument);
  }
}

}  // namespace
}  // namespace ilmarinen::ssh
