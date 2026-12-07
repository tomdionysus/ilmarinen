//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The command sshd hands the git account's forced command, from any client.
// Only CommandRefused may escape the parser. A command taken names two
// segments, neither empty, "." nor "..", with no "/" and no control byte;
// quoted again as git's sq_quote quotes it, it parses to the same command.

#include <span>
#include <stdexcept>
#include <string>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/fuzz/seeds.h"
#include "ilmarinen/ssh/command.h"

namespace {

using namespace ilmarinen::ssh;

void fail(const char* what) { throw std::logic_error(std::string("ssh_command: ") + what); }

// quote.c's sq_quote.
std::string sq_quote(std::string_view text) {
  std::string out = "'";
  for (const char c : text) {
    if (c == '\'' || c == '!') {
      out += "'\\";
      out += c;
      out += '\'';
    } else {
      out += c;
    }
  }
  return out + "'";
}

void check_segment(const std::string& segment) {
  if (segment.empty() || segment == "." || segment == "..") fail("an empty or dot segment taken");
  for (const char c : segment) {
    const auto byte = static_cast<unsigned char>(c);
    if (c == '/' || byte < 0x20 || byte == 0x7f) fail("a slash or control byte in a segment");
  }
}

void check(std::span<const uint8_t> data) {
  const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
  Command command{};
  try {
    command = parse_command(text);
  } catch (const CommandRefused&) {
    return;
  }
  check_segment(command.owner);
  check_segment(command.repo);
  const std::string program = command.service == Service::upload_pack ? "git-upload-pack " : "git-receive-pack ";
  const std::string again = program + sq_quote(command.owner + "/" + command.repo);
  try {
    if (parse_command(again, CommandLimits{again.size()}) != command) fail("quoted again, a different command");
  } catch (const CommandRefused&) {
    fail("quoted again, refused");
  }
}

const dannan::fuzz::Registration registration("ssh_command", check, [] {
  return ilmarinen::fuzz::seeds({
      "git-upload-pack 'owner/repo.git'",
      "git receive-pack '/own'\\''er/re'\\!'po/'",
      "git-upload-pack '/a//b'",
      "git-upload-archive 'owner/repo'",
  });
});

}  // namespace
