//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// What git writes to `ilm auth git-credential get`, from a URL that may be a
// stranger's. Whatever it is, the token is printed for its own host alone, and
// the answer is git's four lines and no more, so that a line cannot be put into
// it from the question.

#include <algorithm>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/cli/auth.h"
#include "ilmarinen/test/cli_fakes.h"

namespace {

using namespace ilmarinen;

struct Said {
  std::string printed;
  std::string complained;
};

Said said(std::span<const uint8_t> data, const std::string& token) {
  using Reply = dannan::contract::Outcome<dannan::http::ClientResponse>;
  cli::testing::FakeEnvironment environment;
  environment.set["ILM_CONFIG_DIR"] = "/c";
  cli::testing::FakeFiles files;
  files.held["/c/hosts.yml"] = "h.example: {user: ada, users: {ada: {oauth_token: " + token + "}}}\n";
  cli::testing::FakeRequester requester;
  requester.answer = [](const dannan::http::ClientRequest&) { return Reply::failure(dannan::contract::Fault::unavailable, "no route"); };
  cli::testing::FakeTerminal terminal;
  terminal.input.assign(data.begin(), data.end());
  cli::testing::FakeRunner runner;
  const cli::testing::FakeWall wall;
  const cli::testing::FakeZone zone;
  const cli::testing::FakeVariables variables;
  cli::testing::FakeStack stack;
  const cli::Surroundings surroundings{wall, zone, variables, stack, cli::testing::few_jq_limits};
  cli::Configuration configuration(environment, files);
  cli::Forge forge(requester, configuration, "ilm/1");
  cli::Command root;
  root.name = "ilm";
  root.commands.push_back(cli::auth_command(forge, configuration, terminal, runner, surroundings, "/usr/bin/ilm"));
  const int status = cli::dispatch(root, {"auth", "git-credential", "get"}, terminal);
  if (!requester.asked.empty() || !runner.ran.empty()) throw std::logic_error("a credential was asked for and something else was done");
  if (!terminal.printed.empty() && status != 0) throw std::logic_error("an answer from a command that failed");
  return {terminal.printed, terminal.complained};
}

void check(std::span<const uint8_t> data) {
  const auto answer = said(data, "ilm_ada");
  // The question may hold the token's own text, and a message may say the
  // question back: so what is asked is whether another token changes it.
  if (answer.complained != said(data, "ilm_eve").complained) throw std::logic_error("a token in a message");
  const std::string_view printed = answer.printed;
  if (printed.empty()) return;
  constexpr std::string_view before = "protocol=https\nhost=";
  constexpr std::string_view after = "\nusername=ada\npassword=ilm_ada\n";
  if (!printed.starts_with(before) || !printed.ends_with(after) || std::ranges::count(printed, '\n') != 4)
    throw std::logic_error("an answer that is not git's four lines");
  const auto host = printed.substr(before.size(), printed.size() - before.size() - after.size());
  if (cli::host_name(std::string(host)) != "h.example") throw std::logic_error("a token for another host");
}

const dannan::fuzz::Registration registration("git_credential", check, [] {
  const auto of = [](std::string_view text) { return std::vector<uint8_t>(text.begin(), text.end()); };
  return std::vector<std::vector<uint8_t>>{
      of("protocol=https\nhost=h.example\n\n"),      of("protocol=https\nhost=H.example\nusername=ADA\n\n"),
      of("url=https://ada:x@h.example/a/b.git\n\n"), of("protocol=https\nhost=h.example:443\npath=a/b\nwwwauth[]=Basic\n"),
      of("protocol=http\nhost=h.example\n\n"),       of("url=https://ilm_ada.example/a/b.git\n\n"),
  };
});

}  // namespace
