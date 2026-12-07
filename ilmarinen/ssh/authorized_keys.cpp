//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/ssh/authorized_keys.h"

#include <algorithm>
#include <boost/asio/post.hpp>
#include <stdexcept>
#include <utility>

namespace ilmarinen::ssh {

namespace {

// Characters that need neither sshd's option quoting nor the shell's.
bool plain_path(std::string_view path) {
  return !path.empty() && path.front() == '/' && std::all_of(path.begin(), path.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '.' || c == '_' || c == '-';
  });
}

void check_helper(std::string_view helper) {
  if (!plain_path(helper)) throw std::invalid_argument("the helper's path must be absolute, of letters, digits, '/', '.', '_' and '-'");
}

}  // namespace

std::string authorized_line(const PublicKey& key, std::string_view helper) {
  check_helper(helper);
  return "restrict,command=\"" + std::string(helper) + " serve " + fingerprint_text(fingerprint_of(key.blob)) + "\" " + key_line(key.type, key.blob) + "\n";
}

void keys_command(std::string_view type, std::string_view base64, KeyDirectory& keys, std::string_view helper, std::chrono::milliseconds deadline,
                  boost::asio::any_io_executor executor, std::function<void(KeysOutput)> done) {
  check_helper(helper);
  PublicKey key;
  try {
    key = parse_key(type, base64);
  } catch (const KeyRefused&) {
    // Refused before the cluster is asked; the reason is not given, as it
    // could quote the key.
    KeysOutput refused;
    refused.err = "ilmarinen-ssh keys: refused: only ssh-ed25519 and ecdsa-sha2-nistp256 keys are taken\n";
    boost::asio::post(executor, [refused = std::move(refused), done = std::move(done)] { done(refused); });
    return;
  }
  keys.holds(key, deadline, executor, [key, helper = std::string(helper), done = std::move(done)](KeyAnswer answer) {
    KeysOutput out;
    switch (answer.outcome) {
      case KeyAnswer::Outcome::held:
        out.out = authorized_line(key, helper);
        break;
      case KeyAnswer::Outcome::absent:
        break;
      case KeyAnswer::Outcome::failed:
        out.err = "ilmarinen-ssh keys: the cluster could not be asked: " + answer.why + "\n";
        out.status = 1;
        break;
    }
    done(std::move(out));
  });
}

}  // namespace ilmarinen::ssh
