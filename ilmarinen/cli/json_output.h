//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <optional>
#include <string>
#include <vector>

#include "dannan/json/json.h"
#include "ilmarinen/cli/flags.h"
#include "ilmarinen/cli/jq.h"
#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli {

// What `--json` and `--jq` ask of a command that has an answer to print: the
// fields to put in it, and a filter to put it through. Read before the command
// does anything, so that a mistake in either costs nothing.

// Both flags. `shorthand` is whether `-q` is --jq's, for a command that has no
// such letter of its own.
std::vector<Flag> json_flags(bool shorthand);

// Immutable; thread-safe but for the terminal it prints to.
class JsonOutput {
 public:
  // Nothing when `--json` was not given. Throws std::runtime_error for a field
  // that is not among `allowed`, a filter that cannot be read, and `--jq` alone.
  static std::optional<JsonOutput> asked(const Arguments& arguments, const std::vector<std::string>& allowed);

  // In order of name, as gh prints them.
  const std::vector<std::string>& fields() const noexcept { return _fields; }

  // Prints it, or each result of the filter. An escape character in a result is
  // shown as "^[", for what the forge holds is other people's text. Throws
  // JqError where the filter fails, after the results before it.
  void print(const dannan::json::value& answer, Terminal& terminal) const;

 private:
  JsonOutput(std::vector<std::string> fields, std::optional<Jq> filter);

  std::vector<std::string> _fields;
  std::optional<Jq> _filter;
};

}  // namespace ilmarinen::cli
