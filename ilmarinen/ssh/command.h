//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The command git's SSH transport asks the server to run, as sshd hands it
// to the git account's forced command in SSH_ORIGINAL_COMMAND
// (gitprotocol-pack, "SSH Transport"; git's connect.c, which quotes the path
// with sq_quote, and quote.c's sq_dequote): the program, one space, then the
// repository's path quoted.
//
//   git-upload-pack '<owner>/<repo>[.git]'
//   git-receive-pack '/<owner>/<repo>[.git]'
//
// The program may be spelt with a space for the dash ("git upload-pack"),
// as a client given --upload-pack or --receive-pack may send it. The path
// has a leading "/" from an ssh:// URL and none from an scp-like one, and a
// trailing "/" is passed over; the repository's segment is kept as sent,
// ".git" and all, and resolved as smart HTTP resolves its own
// (http::repo_name_of).
//
// It is a parser of untrusted input, bounded, and refuses what it does not
// understand: another program (git-upload-archive included, not served), a
// path not quoted as sq_quote quotes it or followed by anything, a path that
// is not exactly two segments, a segment that is empty, "." or "..", a
// control byte, and a command longer than its limit.

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ilmarinen::ssh {

enum class Service : uint8_t { upload_pack, receive_pack };

struct Command {
  Service service;
  std::string owner;
  // The repository's segment as sent, ".git" and all.
  std::string repo;
  friend bool operator==(const Command&, const Command&) = default;
};

struct CommandLimits {
  // The longest command taken, in bytes.
  size_t max_bytes = 4096;
};

// What a command refused is; its message says why, in words fit for the
// client, and never echoes the command.
class CommandRefused : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// The command `text` asks for. Throws CommandRefused for anything else.
Command parse_command(std::string_view text, CommandLimits limits = {});

}  // namespace ilmarinen::ssh
