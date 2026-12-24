//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/config/config.h"
#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/configuration.h"
#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli {

// Long output through a pager, by gh's rules: the one ILM_PAGER names when it is
// set, even to nothing; else the `pager` setting; else PAGER. There is none when
// that is empty or `cat`, or when standard output is no terminal.

// A command line's words, split as a shell splits them (gh's shlex): quotes, a
// backslash and a comment are read, and nothing is expanded. Throws
// std::runtime_error when a quote or a backslash is left open.
std::vector<std::string> shell_words(std::string_view line);

// A terminal whose output goes through the pager while a command that is paged
// runs. Its width and its colour stay the terminal's own. All that it is given
// must outlive it. Not thread-safe.
class PagedTerminal : public Terminal {
 public:
  PagedTerminal(Terminal& terminal, Pager& pager, const dannan::config::Environment& environment, const Variables& variables, Configuration& configuration);

  // Runs `body`, with the pager started at its first output, and waits for the
  // pager's user to leave it. Answers what `body` does, or 0 when it was cut
  // short because they left, and hands on what else it throws. A pager that
  // cannot start is told of on standard error, and the output is not paged.
  int paged(const std::function<int()>& body);

  bool input_is_terminal() const override { return _terminal.input_is_terminal(); }
  bool output_is_terminal() const override { return _terminal.output_is_terminal(); }
  bool output_is_exposed() const override { return _terminal.output_is_exposed(); }
  std::optional<size_t> width() const override { return _terminal.width(); }
  bool colour() const override { return _terminal.colour(); }
  void out(std::string_view text) override;
  void error(std::string_view text) override { _terminal.error(text); }
  std::string read_all(size_t limit) override { return _terminal.read_all(limit); }
  std::optional<std::string> read_line(size_t limit) override { return _terminal.read_line(limit); }

 private:
  enum class State { off, wanted, open };

  // The command line of the pager to use; empty for none.
  std::string chosen() const;
  // Whether it was started.
  bool start();

  Terminal& _terminal;
  Pager& _pager;
  const dannan::config::Environment& _environment;
  const Variables& _variables;
  Configuration& _configuration;
  State _state = State::off;
};

// Has every command under `root` that says it `pages` run through `terminal`'s
// pager. `terminal` must outlive the commands, and be the one they print to.
void page_output(Command& root, PagedTerminal& terminal);

}  // namespace ilmarinen::cli
