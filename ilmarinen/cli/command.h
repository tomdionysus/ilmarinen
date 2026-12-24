//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <cstddef>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include "ilmarinen/cli/flags.h"
#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli {

// The tree of commands, and what happens to a command line given to it: the
// command found, its flags read, its help or usage printed, and every failure
// turned into `gh`'s words and exit status (0 done, 1 failed, 2 cancelled, 4
// not signed in). Help goes to standard output, failures to standard error.
// Not thread-safe.

struct Command {
  // The word that names it: "login".
  std::string name = {};
  // Other words for it: "ls" for "list".
  std::vector<std::string> aliases = {};
  // One line, for its parent's help.
  std::string summary = {};
  // The help's text; the summary when empty.
  std::string description = {};
  // What follows its name in the usage: "<endpoint>".
  std::string operands = {};
  // How many arguments it takes besides flags.
  size_t least = 0;
  size_t most = 0;
  std::vector<Flag> flags = {};
  // What `--json` may name, for a command that takes it.
  std::vector<std::string> json_fields = {};
  std::string examples = {};
  // Left out of its parent's help.
  bool hidden = false;
  // Only something to read: its help is its description alone.
  bool topic = false;
  // What `--version` prints, for the root.
  std::string version = {};
  // A group has commands and no `run`.
  std::vector<Command> commands = {};
  // Whether what it prints is shown through the pager (cli/pager.h); never when unset.
  std::function<bool(const Arguments&)> pages = {};
  // Answers the exit status.
  std::function<int(const Arguments&)> run = {};
};

// No account, or no host, to run the command as: exit status 4.
class SignInNeeded : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// The user stopped it: exit status 2, with nothing more said.
class Cancelled : public std::runtime_error {
 public:
  Cancelled() : std::runtime_error("cancelled") {}
};

// Every command under `root` with its flags, as `ilm help reference` shows.
std::string reference(const Command& root);

// A manual page in roff, section 1: its name is the command's words joined
// by '-', "ilm-repo-list".
struct ManualPage {
  std::string name;
  std::string text;
};

// A page for each command and help topic under `root`, itself included, and
// none for a hidden one, from what their help says (gh's man pages); in the
// order of the tree, each command before what is under it.
std::vector<ManualPage> manual_pages(const Command& root, const std::string& version);

// `manuals <directory>`, hidden: writes each of `root`'s pages there as
// <name>.1, for the build. `root` and `files` outlive it.
Command manuals_command(const Command& root, std::string version, Files& files);

// Runs `words`, what follows the program's name, and answers the exit status.
int dispatch(const Command& root, const std::vector<std::string>& words, Terminal& terminal);

// Fields' names for a message, in order, each on a line of its own after a newline.
std::string field_lines(std::vector<std::string> fields);

}  // namespace ilmarinen::cli
