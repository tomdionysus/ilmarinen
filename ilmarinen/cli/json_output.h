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
#include "ilmarinen/cli/template.h"

namespace ilmarinen::cli {

// What `--json`, `--jq` and `--template` ask of a command that has an answer to
// print: the fields to put in it, and a filter or a template to put it through,
// the filter where both are given, as gh's exporter has it. Read before the
// command does anything, so that a mistake in any costs nothing.

// The three flags. `shorthand` is whether `-q` is --jq's and `-t` --template's,
// for a command that has no such letters of its own.
std::vector<Flag> json_flags(bool shorthand);

// Immutable; thread-safe but for the terminal it prints to.
class JsonOutput {
 public:
  // Nothing when `--json` was not given. Throws std::runtime_error for a field
  // that is not among `allowed`, a filter or a template that cannot be read,
  // and `--jq` or `--template` alone. A filter's stack, of `surroundings`, must
  // outlive it.
  static std::optional<JsonOutput> asked(const Arguments& arguments, const std::vector<std::string>& allowed, const Surroundings& surroundings);

  // In order of name, as gh prints them.
  const std::vector<std::string>& fields() const noexcept { return _fields; }

  // Prints it, each result of the filter, or what the template makes of it. An
  // escape character the forge sent is shown as "^[", for what it holds is other
  // people's text; a template's own colours are drawn. Throws JqError or
  // TemplateError where the filter or the template fails, after what came before.
  void print(const dannan::json::value& answer, Terminal& terminal, const Surroundings& surroundings) const;

 private:
  JsonOutput(std::vector<std::string> fields, std::optional<Jq> filter, std::optional<Template> made);

  std::vector<std::string> _fields;
  std::optional<Jq> _filter;
  std::optional<Template> _template;
};

}  // namespace ilmarinen::cli
