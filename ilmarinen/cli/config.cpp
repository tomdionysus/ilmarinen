//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/config.h"

namespace ilmarinen::cli {
namespace {

std::optional<std::string> host_flag(const Arguments& arguments) {
  const auto named = arguments.value("host");
  return named && !named->empty() ? std::optional(host_name(*named)) : std::nullopt;
}

}  // namespace

Command config_command(Configuration& configuration, Terminal& terminal) {
  using enum Flag::Kind;
  Command get;
  get.name = "get";
  get.summary = "Print the value of a given configuration key";
  get.operands = "<key>";
  get.least = get.most = 1;
  get.flags = {{"host", 'h', value, "string", "Get per-host setting"}};
  get.examples = "$ ilm config get git_protocol";
  get.run = [&configuration, &terminal](const Arguments& arguments) {
    const auto& key = arguments.positional()[0];
    const auto found = configuration.get(key, host_flag(arguments));
    if (!found) throw std::runtime_error("could not find key \"" + key + "\"");
    if (!found->empty()) terminal.out(*found + "\n");
    return 0;
  };

  Command set;
  set.name = "set";
  set.summary = "Update configuration with a value for the given key";
  set.operands = "<key> <value>";
  set.least = set.most = 2;
  set.flags = {{"host", 'h', value, "string", "Set per-host setting"}};
  set.examples = "$ ilm config set editor vim\n$ ilm config set git_protocol ssh --host git.example.com\n$ ilm config set prompt disabled";
  set.run = [&configuration, &terminal](const Arguments& arguments) {
    const auto& key = arguments.positional()[0];
    if (!configuration.set(key, arguments.positional()[1], host_flag(arguments))) terminal.error("! warning: '" + key + "' is not a known configuration key\n");
    return 0;
  };

  Command listing;
  listing.name = "list";
  listing.summary = "Print a list of configuration keys and values";
  listing.flags = {{"host", 'h', value, "string", "Get per-host configuration"}};
  listing.run = [&configuration, &terminal](const Arguments& arguments) {
    for (const auto& [key, held] : configuration.list(host_flag(arguments))) terminal.out(key + "=" + held + "\n");
    return 0;
  };

  Command out;
  out.name = "config";
  out.summary = "Manage configuration for ilm";
  out.description =
      "Display or change configuration settings for ilm.\n\n"
      "Current respected settings:\n"
      "- `git_protocol`: the protocol to use for git clone and push operations `{https | ssh}` (default `https`)\n"
      "- `editor`: the text editor program to use for authoring text\n"
      "- `prompt`: toggle interactive prompting in the terminal `{enabled | disabled}` (default `enabled`)\n"
      "- `pager`: the terminal pager program to send standard output to\n"
      "- `api.max_body`: the longest answer taken from a forge, in bytes (default `67108864`)\n"
      "- `jq.max_bytes`: the longest `--jq` filter, and the longest string it may make by repeating one, in bytes (default `16777216`)\n"
      "- `jq.max_depth`: how deep a `--jq` filter may nest (default `10000`)\n"
      "- `jq.max_calls`: how deep a `--jq` filter's definitions may call one another (default `10000`)\n"
      "- `jq.max_value_depth`: how deep a value a `--jq` filter makes may nest (default `100000`)";
  out.commands = {std::move(get), std::move(listing), std::move(set)};
  return out;
}

}  // namespace ilmarinen::cli
