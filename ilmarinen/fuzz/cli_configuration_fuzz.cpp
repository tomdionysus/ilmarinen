//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// config.yml, and after a NUL hosts.yml (cli/configuration.h), as a person or
// another program may have left them. Each is read or refused with a
// std::runtime_error of our own, never YAML's; and an account signed in to on
// top of a file that is read is there when it is read again.

#include <algorithm>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dannan/fuzz/fuzz.h"
#include "dannan/identity/secure_memory.h"
#include "ilmarinen/cli/configuration.h"
#include "ilmarinen/test/cli_fakes.h"

namespace {

using namespace ilmarinen;

// What is before the first NUL, and what is after it.
std::pair<std::string_view, std::string_view> halves(std::span<const uint8_t> data) {
  const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
  const auto end = std::min(text.find('\0'), text.size());
  return {text.substr(0, end), end < text.size() ? text.substr(end + 1) : std::string_view()};
}

std::vector<uint8_t> of(std::string_view first, std::string_view second) {
  std::vector<uint8_t> out(first.begin(), first.end());
  out.push_back(0);
  out.insert(out.end(), second.begin(), second.end());
  return out;
}

// On one line, for the message of a finding.
std::string one_line(std::string_view text) {
  constexpr std::string_view digits = "0123456789abcdef";
  std::string out;
  for (const char each : text) {
    const auto byte = static_cast<uint8_t>(each);
    if (byte >= 0x20 && byte < 0x7f && each != '\\')
      out += each;
    else
      out += {'\\', 'x', digits[byte >> 4], digits[byte & 15]};
  }
  return "'" + out + "'";
}

// False when it was refused.
template <typename Step>
bool taken(const Step& step) {
  try {
    step();
    return true;
  } catch (const YAML::Exception& error) {
    throw std::logic_error(std::string("YAML's own error got out: ") + error.what());
  } catch (const std::runtime_error&) {
    return false;
  }
}

void check(std::span<const uint8_t> data) {
  const auto [settings, hosts] = halves(data);
  cli::testing::FakeEnvironment environment;
  environment.set["ILM_CONFIG_DIR"] = "/c";
  cli::testing::FakeFiles files;
  files.held["/c/config.yml"] = settings;
  files.held["/c/hosts.yml"] = hosts;
  cli::Configuration read(environment, files);
  taken([&] { (void)read.list(); });
  taken([&] { (void)read.jq_limits(); });
  taken([&] { (void)read.longest_answer(); });
  taken([&] { (void)read.default_host(); });
  taken([&] {
    for (const auto& account : read.accounts()) (void)read.token(account.host, account.user);
  });
  constexpr uint8_t token[] = {'i', 'l', 'm', '_', 'x'};
  if (!taken([&] { read.sign_in("h.example", "ada", dannan::identity::Secret(std::span<const uint8_t>(token))); })) return;
  const auto lost = [&](const std::string& why) {
    return std::logic_error("an account signed in to was not kept: " + why + ": from " + one_line(hosts) + " to " + one_line(files.held["/c/hosts.yml"]));
  };
  cli::Configuration again(environment, files);
  bool found = false;
  try {
    for (const auto& account : again.accounts("h.example")) found = found || (account.user == "ada" && account.active);
  } catch (const std::runtime_error& error) {
    throw lost(error.what());
  }
  if (!found) throw lost("it is not there");
}

const dannan::fuzz::Registration registration("cli_configuration", check, [] {
  return std::vector<std::vector<uint8_t>>{
      of("git_protocol: https\njq.max_depth: 100\n", "h.example: {user: bob, users: {bob: {oauth_token: ilm_b}}}\n"),
      of("api.max_body: -1\n", "h: {user: ada}\no: {users: [a]}\n"),
      of("a: &a [1]\nb: *a\n", "? [x]\n: y\n"),
      of("", "? []\n: y\n"),
      of("", "h.example: x\n"),
      of("", "h.example: {users: {ada: x}}\n"),
      of("", ""),
  };
});

}  // namespace
