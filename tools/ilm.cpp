//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// ilm, the forge's command line (TODO/2026-12-14-ilm.md): its composition
// root. The real adapters are made here, then what they serve, then the
// commands, and the words given are run as one of them.

#include <unistd.h>

#include <boost/asio/io_context.hpp>
#include <cstdio>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/config/config.h"
#include "dannan/contract/time_source.h"
#include "dannan/dns/resolver.h"
#include "dannan/storage/file_system.h"
#include "ilmarinen/cli/api.h"
#include "ilmarinen/cli/auth.h"
#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/config.h"
#include "ilmarinen/cli/configuration.h"
#include "ilmarinen/cli/forge.h"
#include "ilmarinen/cli/node.h"
#include "ilmarinen/cli/pager.h"
#include "ilmarinen/cli/repo.h"
#include "ilmarinen/cli/repository.h"
#include "ilmarinen/cli/root.h"
#include "ilmarinen/cli/system.h"
#include "ilmarinen/cli/token.h"
#include "ilmarinen/cli/user.h"
#include "ilmarinen/version.h"

int main(int argc, char** argv) try {
  using namespace ilmarinen;

  const auto& environment = dannan::config::process_environment();
  boost::asio::io_context context;
  std::optional<dannan::dns::Resolver> resolver;
  const auto resolve = [&]() -> dannan::dns::Resolver& {
    if (!resolver) resolver.emplace(context.get_executor(), dannan::dns::ResolverOptions{});
    return *resolver;
  };

  const cli::SystemTimeZone zone;
  const cli::SystemVariables variables;
  cli::StreamTerminal streams(STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO, environment);
  cli::DiskFiles files(dannan::storage::posix_file_system());
  cli::ProcessRunner runner;
  cli::SleepingPause pause;
  cli::HttpRequester requester(context, resolve, {}, dannan::contract::steady_time_source());

  const std::string version(kVersion);
  cli::Configuration configuration(environment, files);
  cli::ProcessPager pager;
  cli::PagedTerminal terminal(streams, pager, environment, variables, configuration);
  cli::ThreadStack stack;
  const cli::Surroundings surroundings{dannan::contract::system_wall_clock(), zone, variables, stack, [&] { return configuration.jq_limits(); }};
  cli::Forge forge(requester, configuration, "ilm/" + version);
  const auto placeholder = [&](const std::string& name) {
    if (name == "branch") return cli::current_branch(runner);
    const auto found = cli::find_repository(std::nullopt, environment, configuration, runner);
    return name == "owner" ? found.owner : found.name;
  };

  std::vector<cli::Command> commands;
  const auto self = cli::program_path(argc > 0 ? argv[0] : "ilm");
  commands.push_back(cli::auth_command(forge, configuration, terminal, runner, surroundings, self));
  commands.push_back(cli::api_command(forge, files, terminal, surroundings, placeholder));
  commands.push_back(cli::config_command(configuration, terminal));
  commands.push_back(cli::repo_command(forge, configuration, environment, terminal, runner, surroundings, self));
  commands.push_back(cli::user_command(forge, configuration, terminal, surroundings));
  commands.push_back(cli::token_command(forge, configuration, files, terminal, surroundings));
  commands.push_back(cli::node_command(forge, configuration, environment, terminal, runner, pause, dannan::contract::steady_time_source(), surroundings));
  auto root = cli::root_command(version, std::move(commands), terminal);
  cli::page_output(root, terminal);
  root.commands.push_back(cli::manuals_command(root, version, files));
  return cli::dispatch(root, std::vector<std::string>(argv + (argc > 0 ? 1 : 0), argv + argc), terminal);
} catch (const std::exception& e) {
  std::fprintf(stderr, "ilm: %s\n", e.what());
  return 1;
}
