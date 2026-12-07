//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// `ilmarinen-ssh keys %t %k`, run by sshd as its AuthorizedKeysCommand for
// the `git` user (plan TODO/2026-12-07-ssh.md, "The pieces"). For a key the
// cluster holds it prints one line of sshd(8)'s AUTHORIZED_KEYS FILE FORMAT,
//
//   restrict,command="<helper> serve SHA256:<fp>" <type> <base64>
//
// so the session can do nothing but run the helper's `serve` for that key;
// for any other key it prints nothing. Only ssh-ed25519 and
// ecdsa-sha2-nistp256 are taken (design, section 6.3): every other type is
// refused by ssh/public_key.h before the cluster is asked, so no key of
// another type is ever printed, whatever its bytes.
//
// The cluster is asked through KeyDirectory, a port: the node's own
// ilmarinend over its internal endpoint, or a fake.
//
// keys_command waits on the KeyDirectory, within the deadline it is given;
// its answer is posted to the caller's executor. Thread-compatible.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include "ilmarinen/ssh/public_key.h"

namespace ilmarinen::ssh {

// What the cluster says of a key.
struct KeyAnswer {
  enum class Outcome : uint8_t {
    held,    // a user holds it
    absent,  // no one does
    failed   // the question could not be answered
  };
  Outcome outcome = Outcome::failed;
  // Why it failed: never the key.
  std::string why;
};

// Whether the cluster holds a key.
class KeyDirectory {
 public:
  virtual ~KeyDirectory() = default;
  // `done` is posted to `executor` once, within `deadline`.
  virtual void holds(const PublicKey& key, std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(KeyAnswer)> done) = 0;
};

// What the command writes, and its exit status: 0 with nothing written is
// "no key" to sshd.
struct KeysOutput {
  std::string out;
  std::string err;
  int status = 0;
};

// The authorized_keys line for `key`, its comment left out, `helper` the
// absolute path of ilmarinen-ssh. Throws std::invalid_argument for a helper
// path that is not absolute or holds anything but letters, digits, '/', '.',
// '_' and '-': it is placed in a quoted option and run by a shell.
std::string authorized_line(const PublicKey& key, std::string_view helper);

// sshd's %t and %k answered: the line for a held key, nothing otherwise.
// Throws std::invalid_argument for a helper path authorized_line refuses.
void keys_command(std::string_view type, std::string_view base64, KeyDirectory& keys, std::string_view helper, std::chrono::milliseconds deadline,
                  boost::asio::any_io_executor executor, std::function<void(KeysOutput)> done);

}  // namespace ilmarinen::ssh
