//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/auth.h"

#include <algorithm>
#include <map>
#include <span>

#include "dannan/json/json.h"
#include "ilmarinen/cli/git.h"
#include "ilmarinen/cli/json_output.h"
#include "ilmarinen/cli/prompt.h"

namespace ilmarinen::cli {
namespace {

using Account = Configuration::Account;

constexpr size_t token_limit = 64 * 1024;
constexpr size_t git_output_limit = 64 * 1024;
// git's credential helper is told who to sign in as when the token names
// no account.
constexpr const char* token_user = "x-access-token";

std::string text_of(const dannan::identity::Secret& secret) {
  const auto bytes = secret.reveal();
  return {bytes.begin(), bytes.end()};
}

dannan::identity::Secret secret_of(const std::string& text) {
  return dannan::identity::Secret(std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}

std::string trimmed(const std::string& text) {
  constexpr const char* space = " \t\r\n";
  const auto first = text.find_first_not_of(space);
  return first == std::string::npos ? "" : text.substr(first, text.find_last_not_of(space) - first + 1);
}

std::optional<std::string> flag(const Arguments& arguments, const char* name) {
  const auto given = arguments.value(name);
  return given && !given->empty() ? given : std::nullopt;
}

std::optional<std::string> host_flag(const Arguments& arguments) {
  const auto given = flag(arguments, "hostname");
  return given ? std::optional(host_name(*given)) : std::nullopt;
}

// Whether the host's token is the environment's, which no command here can
// change; says so.
bool held_outside(Configuration& configuration, Terminal& terminal, const std::string& host, const std::string& to_change) {
  const auto token = configuration.token(host);
  if (!token || token->source != "ILM_TOKEN") return false;
  terminal.error("The value of the ILM_TOKEN environment variable is being used for authentication.\n" + to_change +
                 ", first clear the value from the environment.\n");
  return true;
}

// The accounts a command may mean by the host and user it was given.
std::vector<Account> candidates(Configuration& configuration, const Arguments& arguments) {
  const auto host = host_flag(arguments);
  const auto user = flag(arguments, "user");
  const auto hosts = configuration.hosts();
  if (hosts.empty()) throw std::runtime_error("not logged in to any hosts");
  if (host && std::find(hosts.begin(), hosts.end(), *host) == hosts.end()) throw std::runtime_error("not logged in to " + *host);
  auto out = configuration.accounts(host);
  if (user) std::erase_if(out, [&](const Account& each) { return each.user != *user; });
  if (out.empty() && host && user) throw std::runtime_error("not logged in to " + *host + " account " + *user);
  if (out.empty()) throw std::runtime_error("no accounts matched that criteria");
  return out;
}

Account pick(Configuration& configuration, Terminal& terminal, const std::vector<Account>& among, const std::string& doing) {
  if (among.size() == 1) return among.front();
  if (!can_prompt(terminal, configuration))
    throw std::runtime_error("unable to determine which account to " + doing + ", please specify `--hostname` and `--user`");
  std::vector<std::string> options;
  for (const auto& each : among) options.push_back(each.user + " (" + each.host + ")" + (each.active ? " - active" : ""));
  return among[choose(terminal, "What account do you want to " + doing + "?", options)];
}

int login(Forge& forge, Configuration& configuration, Terminal& terminal, const Arguments& arguments) {
  const auto protocol = flag(arguments, "git-protocol");
  if (protocol && *protocol != "ssh" && *protocol != "https")
    throw UsageError("invalid argument \"" + *protocol + "\" for \"-p, --git-protocol\" flag: valid values are {ssh|https}");
  if (!arguments.on("with-token")) throw UsageError("`--with-token` required: ilm signs in with a token on standard input, never through a browser");
  auto host = host_flag(arguments);
  if (!host) host = configuration.default_host();
  if (!host) throw UsageError("`--hostname` required: there is no default host");
  if (held_outside(configuration, terminal, *host, "To have ilm store credentials instead")) return 1;

  const auto token = secret_of(trimmed(terminal.read_all(token_limit)));
  const auto bytes = token.reveal();
  if (bytes.empty()) throw std::runtime_error("no token on standard input");
  if (!std::all_of(bytes.begin(), bytes.end(), [](uint8_t c) { return c > ' ' && c < 0x7f; })) throw std::runtime_error("standard input is not a token");
  Owner owner;
  try {
    owner = owner_of(forge, *host, &token);
  } catch (const std::runtime_error& error) {
    throw std::runtime_error(std::string("error validating token: ") + error.what());
  }
  configuration.sign_in(*host, owner.name, token);
  if (protocol) configuration.set("git_protocol", *protocol, *host);
  return 0;
}

struct Entry {
  bool active = false;
  // Empty when a token from the environment could not say.
  std::string user;
  std::string source;
  dannan::identity::Secret token;
  std::string protocol;
  std::vector<std::string> scopes;
  // Why it could not be asked; empty when it signed in.
  std::string why;
  // The forge refused the token itself.
  bool refused = false;
};

Entry entry_of(Forge& forge, Configuration& configuration, const std::string& host, const Configuration::Token& token, const std::string& user, bool active) {
  Entry out{active, user, token.source, secret_of(text_of(token.text)), configuration.get("git_protocol", host).value_or(""), {}, {}, false};
  try {
    auto owner = owner_of(forge, host, &token.text);
    out.user = owner.name;
    out.scopes = std::move(owner.scopes);
  } catch (const HttpFailure& failure) {
    out.why = failure.what();
    out.refused = failure.status() == 401;
  } catch (const std::runtime_error& error) {
    out.why = error.what();
  }
  return out;
}

// A host's accounts, the one its commands run as first.
std::vector<Entry> entries_of(Forge& forge, Configuration& configuration, const std::string& host, bool active_only) {
  std::vector<Entry> out;
  const auto running = configuration.token(host);
  const bool outside = running && running->source == "ILM_TOKEN";
  if (outside) out.push_back(entry_of(forge, configuration, host, *running, "", true));
  auto accounts = configuration.accounts(host);
  std::stable_sort(accounts.begin(), accounts.end(), [](const Account& a, const Account& b) { return a.active && !b.active; });
  for (const auto& each : accounts) {
    const bool active = each.active && !outside;
    if (active_only && !active) continue;
    if (const auto token = configuration.token(host, each.user)) out.push_back(entry_of(forge, configuration, host, *token, each.user, active));
  }
  return out;
}

// What kind of token it is, and as many stars as it has characters besides.
std::string masked(const std::string& token) {
  const auto prefix = token.rfind('_') == std::string::npos ? 0 : token.rfind('_') + 1;
  return token.substr(0, prefix) + std::string(token.size() - prefix, '*');
}

std::string shown(const std::string& host, const Entry& entry, bool whole_token) {
  std::string out = entry.why.empty() ? "  Logged in to " + host : "  X Failed to log in to " + host;
  out += (entry.user.empty() ? " using token (" : " account " + entry.user + " (") + entry.source + ")\n";
  out += std::string("  - Active account: ") + (entry.active ? "true" : "false") + "\n";
  if (entry.why.empty()) {
    std::string scopes;
    for (const auto& each : entry.scopes) scopes += (scopes.empty() ? "'" : ", '") + each + "'";
    const auto token = text_of(entry.token);
    out += "  - Git operations protocol: " + entry.protocol + "\n  - Token: " + (whole_token ? token : masked(token)) +
           "\n  - Token scopes: " + (scopes.empty() ? "none" : scopes) + "\n";
    return out;
  }
  if (!entry.refused) return out + "  - Error: " + entry.why + "\n";
  out += "  - The token in " + entry.source + " is invalid.\n";
  if (entry.source != "ILM_TOKEN")
    out += "  - To re-authenticate, run: ilm auth login --with-token -h " + host + "\n  - To forget about this account, run: ilm auth logout -h " + host +
           " -u " + entry.user + "\n";
  return out;
}

dannan::json::object object_of(const std::string& host, const Entry& entry, bool with_token) {
  dannan::json::object out;
  out["state"] = entry.why.empty() ? "success" : "error";
  if (!entry.why.empty()) out["error"] = entry.why;
  out["active"] = entry.active;
  out["host"] = host;
  out["login"] = entry.user;
  out["tokenSource"] = entry.source;
  if (with_token) out["token"] = text_of(entry.token);
  std::string scopes;
  for (const auto& each : entry.scopes) scopes += (scopes.empty() ? "" : ", ") + each;
  if (!scopes.empty()) out["scopes"] = scopes;
  out["gitProtocol"] = entry.protocol;
  return out;
}

int status(Forge& forge, Configuration& configuration, Terminal& terminal, const Surroundings& surroundings, const Arguments& arguments) {
  const auto json = JsonOutput::asked(arguments, {"hosts"}, surroundings);
  auto hosts = configuration.hosts();
  // One that only the environment signs in to.
  if (const auto its = configuration.default_host(); its && std::find(hosts.begin(), hosts.end(), *its) == hosts.end() && configuration.token(*its))
    hosts.push_back(*its);
  const auto named = host_flag(arguments);
  const bool none = hosts.empty();
  if (named) std::erase_if(hosts, [&](const std::string& each) { return each != *named; });

  dannan::json::object all;
  std::string text;
  bool failed = false;
  for (const auto& host : hosts) {
    dannan::json::array listed;
    if (!text.empty()) text += "\n";
    text += host + "\n";
    for (const auto& entry : entries_of(forge, configuration, host, arguments.on("active"))) {
      if (!listed.empty()) text += "\n";
      text += shown(host, entry, arguments.on("show-token"));
      listed.emplace_back(object_of(host, entry, arguments.on("show-token")));
      failed = failed || !entry.why.empty();
    }
    all[host] = std::move(listed);
  }
  if (json) {
    dannan::json::object whole;
    whole["hosts"] = std::move(all);
    json->print(whole, terminal, surroundings);
    return 0;
  }
  if (hosts.empty()) {
    terminal.error(none ? "You are not logged into any hosts. To log in, run: ilm auth login --with-token -h <hostname>\n"
                        : "You are not logged into any accounts on " + *named + "\n");
    return 1;
  }
  failed ? terminal.error(text) : terminal.out(text);
  return failed ? 1 : 0;
}

int logout(Configuration& configuration, Terminal& terminal, const Arguments& arguments) {
  const auto account = pick(configuration, terminal, candidates(configuration, arguments), "log out of");
  if (held_outside(configuration, terminal, account.host, "To erase credentials stored by ilm")) return 1;
  configuration.sign_out(account.host, account.user);
  terminal.error("Logged out of " + account.host + " account " + account.user + "\n");
  if (account.active)
    for (const auto& each : configuration.accounts(account.host))
      if (each.active) terminal.error("Switched active account for " + each.host + " to " + each.user + "\n");
  return 0;
}

int switch_account(Configuration& configuration, Terminal& terminal, const Arguments& arguments) {
  auto among = candidates(configuration, arguments);
  // Of one host's two, the other is meant.
  if (among.size() == 2 && among[0].host == among[1].host) among.erase(among.begin() + (among[0].active ? 0 : 1));
  const auto account = pick(configuration, terminal, among, "switch to");
  if (held_outside(configuration, terminal, account.host, "To have ilm manage credentials instead")) return 1;
  configuration.switch_to(account.host, account.user);
  terminal.error("Switched active account for " + account.host + " to " + account.user + "\n");
  return 0;
}

int token(Forge& forge, Configuration& configuration, Terminal& terminal, const Arguments& arguments) {
  const auto host = forge.host(flag(arguments, "hostname"));
  const auto user = flag(arguments, "user");
  const auto found = configuration.token(host, user);
  if (!found) throw std::runtime_error("no oauth token found for " + host + (user ? " account " + *user : ""));
  terminal.out(text_of(found->text) + "\n");
  return 0;
}

int setup_git(Configuration& configuration, Terminal& terminal, Runner& runner, const std::string& self, const Arguments& arguments) {
  const auto named = host_flag(arguments);
  if (arguments.on("force") && !named) throw UsageError("`--force` must be used in conjunction with `--hostname`");
  auto hosts = configuration.hosts();
  if (named) {
    if (!arguments.on("force") && std::find(hosts.begin(), hosts.end(), *named) == hosts.end())
      throw std::runtime_error("You are not logged into the host \"" + *named + "\". Run ilm auth login --with-token -h " + *named +
                               " to authenticate or provide `--force`");
    hosts = {*named};
  }
  if (hosts.empty()) {
    terminal.error("You are not logged into any hosts. Run ilm auth login --with-token to authenticate.\n");
    return 1;
  }
  for (const auto& host : hosts) {
    const std::string key = "credential.https://" + host + ".helper";
    // The empty one first: git forgets the helpers named before it.
    for (const std::vector<std::string>& words : {std::vector<std::string>{"git", "config", "--global", "--replace-all", key, ""},
                                                  std::vector<std::string>{"git", "config", "--global", "--add", key, credential_helper(self)}}) {
      if (const auto ended = runner.capture(words, git_output_limit); ended.status != 0)
        throw std::runtime_error("failed to set up git credential helper: git config ended with status " + std::to_string(ended.status));
    }
  }
  return 0;
}

// What git says it wants, in its credential format.
std::map<std::string, std::string> wanted(Terminal& terminal) {
  std::map<std::string, std::string> out;
  while (const auto line = terminal.read_line(token_limit)) {
    if (line->empty()) break;
    const auto equals = line->find('=');
    if (equals == std::string::npos) continue;
    const auto key = line->substr(0, equals);
    auto value = line->substr(equals + 1);
    if (key != "url") {
      out[key] = std::move(value);
      continue;
    }
    const auto scheme = value.find("://");
    if (scheme == std::string::npos) continue;
    out["protocol"] = value.substr(0, scheme);
    auto rest = value.substr(scheme + 3);
    rest = rest.substr(0, rest.find('/'));
    if (const auto at = rest.rfind('@'); at != std::string::npos) {
      out["username"] = rest.substr(0, std::min(rest.find(':'), at));
      rest = rest.substr(at + 1);
    }
    out["host"] = rest;
  }
  return out;
}

// Says nothing when it has no answer, so that git asks its next helper.
int git_credential(Configuration& configuration, Terminal& terminal, const Arguments& arguments) {
  const auto& operation = arguments.positional()[0];
  if (operation == "store" || operation == "erase") return 0;
  if (operation != "get") throw std::runtime_error("ilm auth git-credential: \"" + operation + "\" operation not supported");
  auto asked = wanted(terminal);
  if (asked["protocol"] != "https" || asked["host"].empty()) return 1;
  const auto host = host_name(asked["host"]);
  const auto found = configuration.token(host);
  if (!found) return 1;
  std::string user = token_user;
  if (found->source != "ILM_TOKEN")
    for (const auto& each : configuration.accounts(host))
      if (each.active) user = each.user;
  const auto same = [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); };
  const auto& other = asked["username"];
  if (!other.empty() && !std::equal(other.begin(), other.end(), user.begin(), user.end(), same)) return 1;
  terminal.out("protocol=https\nhost=" + asked["host"] + "\nusername=" + user + "\npassword=" + text_of(found->text) + "\n");
  return 0;
}

}  // namespace

Command auth_command(Forge& forge, Configuration& configuration, Terminal& terminal, Runner& runner, const Surroundings& surroundings,
                     const std::string& self) {
  using enum Flag::Kind;
  const Flag hostname{"hostname", 'h', value, "string", "The hostname of the forge"};
  const Flag user{"user", 'u', value, "string", "The account to use"};
  const auto make = [](std::string name, std::string summary, std::vector<Flag> flags, std::function<int(const Arguments&)> run) {
    Command out;
    out.name = std::move(name);
    out.summary = std::move(summary);
    out.flags = std::move(flags);
    out.run = std::move(run);
    return out;
  };

  auto in = make("login", "Log in to a forge",
                 {hostname,
                  {"git-protocol", 'p', value, "string", "The protocol to use for git operations on this host: {ssh|https}"},
                  {"with-token", 0, toggle, "", "Read token from standard input"}},
                 [&](const Arguments& arguments) { return login(forge, configuration, terminal, arguments); });
  in.examples = "$ ilm auth login --hostname git.example.com --with-token < mytoken.txt";

  auto state = make("status", "Display active account and authentication state on each known host",
                    {{"active", 'a', toggle, "", "Display the active account only"}, hostname, {"show-token", 't', toggle, "", "Display the auth token"}},
                    [&](const Arguments& arguments) { return status(forge, configuration, terminal, surroundings, arguments); });
  for (auto& each : json_flags(false)) state.flags.push_back(std::move(each));
  state.json_fields = {"hosts"};

  auto helper = make("git-credential", "Implements git credential helper protocol", {},
                     [&](const Arguments& arguments) { return git_credential(configuration, terminal, arguments); });
  helper.hidden = true;
  helper.operands = "<operation>";
  helper.least = helper.most = 1;

  Command out;
  out.name = "auth";
  out.summary = "Authenticate ilm and git with a forge";
  out.commands = {
      std::move(in),
      make("logout", "Log out of a forge account", {hostname, user}, [&](const Arguments& arguments) { return logout(configuration, terminal, arguments); }),
      make("setup-git", "Setup git with ilm",
           {{"force", 'f', toggle, "", "Force setup even if the host is not known. Must be used in conjunction with `--hostname`"}, hostname},
           [&, self](const Arguments& arguments) { return setup_git(configuration, terminal, runner, self, arguments); }),
      std::move(state),
      make("switch", "Switch active forge account", {hostname, user},
           [&](const Arguments& arguments) { return switch_account(configuration, terminal, arguments); }),
      make("token", "Print the authentication token ilm uses for a hostname and account", {hostname, user},
           [&](const Arguments& arguments) { return token(forge, configuration, terminal, arguments); }),
      std::move(helper)};
  return out;
}

}  // namespace ilmarinen::cli
