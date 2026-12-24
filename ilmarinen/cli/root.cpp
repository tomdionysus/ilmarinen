//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/root.h"

#include <algorithm>
#include <utility>

#include "ilmarinen/cli/jq.h"
#include "ilmarinen/cli/template.h"

namespace ilmarinen::cli {
namespace {

Command topic(const std::string& name, const std::string& summary, const std::string& text) {
  Command out;
  out.name = name;
  out.summary = summary;
  out.description = text;
  out.topic = true;
  return out;
}

constexpr const char* environment =
    R"(ILM_TOKEN: a token to use in place of those stored by `ilm auth login`. It is for the
default host alone, and is never sent to another host that a command names.

ILM_HOST: the host for commands where none has been named, or can be told from the
git remotes of the directory worked in.

ILM_REPO: the repository, as [HOST/]OWNER/REPO, for commands that otherwise work on
that of the directory worked in.

ILM_CONFIG_DIR: the directory of the configuration files. Where it is not set, they
are in the first of these there is a setting for:
  - $XDG_CONFIG_HOME/ilm
  - $HOME/.config/ilm

ILM_PAGER, PAGER (in order of precedence): a terminal paging program to send standard
output to, e.g. `less`. The `pager` setting comes between the two. Setting ILM_PAGER
to nothing, or to `cat`, turns paging off.

NO_COLOR: set to any value to keep colour out of what is printed.

CLICOLOR: set to "0" to keep colour out of what is printed.

CLICOLOR_FORCE: set to any value but "0" to colour what is printed even when it does
not go to a terminal, whatever NO_COLOR and CLICOLOR say.
)";

constexpr const char* exit_codes =
    R"(ilm follows normal conventions regarding exit codes.

- If a command completes successfully, the exit code will be 0

- If a command fails for any reason, the exit code will be 1

- If a command is running but gets cancelled, the exit code will be 2

- If a command requires authentication, the exit code will be 4

- If a `--jq` filter calls `halt_error`, the exit code will be 5, or the one the filter
  gives; with `halt` it will be 0
)";

constexpr const char* formatting =
    R"(Commands that print data for a person to read can print it as JSON instead, for a
script:

- `--json` takes the fields wanted, separated by commas. With no value it lists those
  there are.

- `--jq` takes a filter in the jq query language and prints each of its results: a
  string as it is, anything else as JSON. jq itself need not be installed.

- `--template` takes a Go template (text/template), and prints what it makes of the
  JSON. Where both are given, `--jq` is used.

`ilm api` prints JSON already, and takes `--jq` or `--template` alone.

The filter may have paths, iteration, slices, `..`, pipes, commas, `?`, `try`,
`as $name`, `if`, `//`, `and`, `or`, comparison, arithmetic, strings with `\( )`,
arrays, objects, the formats @base64, @base64d, @csv, @html, @json, @sh, @text, @tsv,
@uri and @urid, and these functions, by name and count of arguments:

)";

// Words in lines short enough to read.
std::string filled(const std::string& words) {
  constexpr size_t longest = 78;
  std::string out;
  size_t line = 0;
  for (size_t at = 0; at < words.size();) {
    const auto end = std::min(words.find_first_of(" \n", at), words.size());
    if (end > at) {
      const bool breaks = line > 0 && line + 1 + (end - at) > longest;
      if (breaks) out += "\n";
      if (breaks) line = 0;
      out += (line == 0 ? "  " : " ") + words.substr(at, end - at);
      line += (line == 0 ? 2 : 1) + end - at;
    }
    at = end + 1;
  }
  return out + "\n";
}

constexpr const char* formatting_rest = R"(
It may also have definitions, `reduce`, `foreach`, `label` and `break`, assignment,
patterns that take a value apart, and `$ENV`, the environment as an object. `debug`
and `stderr` write to the error stream. `halt` ends ilm with exit code 0, and
`halt_error` with 5 or the code it is given. Modules, `input` and `inputs` are
refused, before any request is made. A fraction is printed exactly, where gh rounds
it to two places.

A template has Go's actions, pipelines, variables and its functions, and gh's: these,
by name:

)";

constexpr const char* formatting_template = R"(
`tablerow` adds a row to a table, laid out in columns to the terminal's width (80 when
there is none) and printed by `tablerender`, or at the end. `color` and `autocolor`
take a colour such as "red" or "green+b"; `autocolor` colours only where colour is
wanted (`ilm help environment`). An escape character from the forge is shown as "^[".
A template is read before any request is made. It may be 64 KiB long; as it runs,
templates it calls nest at most 1000 deep, and calls and control structures together
at most 2000, where Go's grow until memory runs out.

EXAMPLES
  $ ilm auth status --json hosts --jq '.hosts | keys[]'
  $ ilm api users --paginate --jq '.[] | select(.admin) | .name'
  $ ilm repo list --json name,url -t '{{range .}}{{tablerow .name .url}}{{end}}'
)";

}  // namespace

Command root_command(const std::string& version, std::vector<Command> commands, Terminal& terminal) {
  Command out;
  out.name = "ilm";
  out.summary = "Work with an Ilmarinen forge from the command line.";
  out.version = "ilm version " + version + "\n";
  out.flags = {{"version", 0, Flag::Kind::toggle, "", "Show ilm version"}};
  out.examples =
      "$ ilm auth login --with-token -h forge.example.com < token.txt\n"
      "$ ilm api user";
  out.commands = std::move(commands);

  Command shown;
  shown.name = "version";
  shown.summary = "Show the version of ilm";
  shown.hidden = true;
  shown.run = [&terminal, text = out.version](const Arguments&) {
    terminal.out(text);
    return 0;
  };
  out.commands.push_back(std::move(shown));

  const std::string all = reference(out);
  out.commands.push_back(topic("environment", "Environment variables that can be used with ilm", environment));
  out.commands.push_back(topic("exit-codes", "Exit codes used by ilm", exit_codes));
  out.commands.push_back(topic("formatting", "Formatting options for JSON data exported from ilm",
                               formatting + filled(jq_functions()) + formatting_rest + filled(template_functions()) + formatting_template));
  out.commands.push_back(topic("reference", "A comprehensive reference of all ilm commands", all));
  return out;
}

}  // namespace ilmarinen::cli
