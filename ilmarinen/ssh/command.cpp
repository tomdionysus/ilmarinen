//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/ssh/command.h"

#include <array>

namespace ilmarinen::ssh {
namespace {

struct Program {
  std::string_view prefix;
  Service service;
};

// Each program as git sends it, with the one space before the path.
constexpr std::array<Program, 4> programs{{
    {"git-upload-pack ", Service::upload_pack},
    {"git upload-pack ", Service::upload_pack},
    {"git-receive-pack ", Service::receive_pack},
    {"git receive-pack ", Service::receive_pack},
}};

[[noreturn]] void refuse(const char* why) { throw CommandRefused(why); }

// quote.c's sq_dequote, whole: the text opens with a quote, and after each
// closing quote comes either the end or \' or \! and a quote that reopens.
std::string dequote(std::string_view quoted) {
  if (quoted.empty() || quoted.front() != '\'') refuse("the repository's path is not quoted");
  std::string out;
  size_t at = 1;
  for (;;) {
    const size_t close = quoted.find('\'', at);
    if (close == std::string_view::npos) refuse("the repository's path is not quoted");
    out.append(quoted.substr(at, close - at));
    at = close + 1;
    if (at == quoted.size()) return out;
    if (quoted.size() - at < 3 || quoted[at] != '\\' || (quoted[at + 1] != '\'' && quoted[at + 1] != '!') || quoted[at + 2] != '\'')
      refuse("the repository's path is not quoted");
    out.push_back(quoted[at + 1]);
    at += 3;
  }
}

bool dot_or_empty(std::string_view segment) { return segment.empty() || segment == "." || segment == ".."; }

}  // namespace

Command parse_command(std::string_view text, CommandLimits limits) {
  if (text.size() > limits.max_bytes) refuse("the command is too long");
  for (const char c : text) {
    const auto byte = static_cast<unsigned char>(c);
    if (byte < 0x20 || byte == 0x7f) refuse("the command holds a control character");
  }

  const Program* program = nullptr;
  for (const auto& candidate : programs) {
    if (text.starts_with(candidate.prefix)) {
      program = &candidate;
      break;
    }
  }
  if (program == nullptr) refuse("only git-upload-pack and git-receive-pack are served");

  std::string path = dequote(text.substr(program->prefix.size()));
  std::string_view rest = path;
  if (rest.starts_with('/')) rest.remove_prefix(1);
  if (rest.ends_with('/')) rest.remove_suffix(1);
  const size_t slash = rest.find('/');
  if (slash == std::string_view::npos) refuse("the repository's path is not <owner>/<repository>");
  const std::string_view owner = rest.substr(0, slash);
  const std::string_view repo = rest.substr(slash + 1);
  if (repo.find('/') != std::string_view::npos) refuse("the repository's path is not <owner>/<repository>");
  if (dot_or_empty(owner) || dot_or_empty(repo)) refuse("the repository's path is not <owner>/<repository>");
  return Command{program->service, std::string(owner), std::string(repo)};
}

}  // namespace ilmarinen::ssh
