//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/repository.h"

#include <algorithm>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#include "ilmarinen/cli/command.h"
#include "ilmarinen/cli/flags.h"

namespace ilmarinen::cli {
namespace {

constexpr size_t longest_git_answer = size_t{16} << 20;

struct Location {
  // Empty when the text names none.
  std::string host;
  std::string path;
  // An SSH URL's port is not the API's.
  bool ssh = false;
};

// The host and path of a URL as git takes one, or nothing for any other text.
std::optional<Location> location_of(const std::string& text) {
  const size_t scheme = text.find("://");
  if (scheme == std::string::npos) {
    // git's short form: "git@host:owner/repo".
    const size_t colon = text.find(':');
    const size_t slash = text.find('/');
    if (colon == std::string::npos || colon > slash) return std::nullopt;
    const size_t at = text.find('@');
    const size_t from = at != std::string::npos && at < colon ? at + 1 : 0;
    return Location{text.substr(from, colon - from), text.substr(colon + 1), true};
  }
  const std::string name = text.substr(0, scheme);
  const bool ssh = name == "ssh" || name == "git+ssh";
  if (!ssh && name != "https" && name != "http") return std::nullopt;
  const size_t from = scheme + 3;
  const size_t slash = std::min(text.find('/', from), text.size());
  std::string host = text.substr(from, slash - from);
  if (const size_t at = host.rfind('@'); at != std::string::npos) host.erase(0, at + 1);
  return Location{std::move(host), slash < text.size() ? text.substr(slash + 1) : "", ssh};
}

std::string without_port(const std::string& host) {
  const size_t colon = host.rfind(':');
  return colon == std::string::npos || host.ends_with(']') ? host : host.substr(0, colon);
}

bool is_name(const std::string& text) {
  return !text.empty() && text != "." && text != ".." && std::all_of(text.begin(), text.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
  });
}

std::vector<std::string> split(const std::string& text) {
  std::vector<std::string> out;
  for (size_t at = 0; at <= text.size();) {
    const size_t end = std::min(text.find('/', at), text.size());
    out.push_back(text.substr(at, end - at));
    at = end + 1;
  }
  return out;
}

// The owner and name that a URL's path gives.
std::optional<std::pair<std::string, std::string>> owner_and_name(std::string path) {
  while (path.starts_with('/')) path.erase(0, 1);
  while (path.ends_with('/')) path.pop_back();
  if (path.ends_with(".git")) path.erase(path.size() - 4);
  const auto parts = split(path);
  if (parts.size() != 2 || !is_name(parts[0]) || !is_name(parts[1])) return std::nullopt;
  return std::pair(parts[0], parts[1]);
}

struct Remote {
  std::string name;
  std::string url;
};

// What each remote is fetched from, in git's order.
std::vector<Remote> remotes(Runner& git) {
  const auto ended = git.capture({"git", "remote", "-v"}, longest_git_answer);
  if (ended.status != 0) throw std::runtime_error("failed to run git: git remote ended with status " + std::to_string(ended.status));
  std::vector<Remote> out;
  for (size_t at = 0; at < ended.out.size();) {
    const size_t end = std::min(ended.out.find('\n', at), ended.out.size());
    const std::string line = ended.out.substr(at, end - at);
    at = end + 1;
    const size_t tab = line.find('\t');
    const size_t last = line.rfind(" (fetch)");
    if (tab != std::string::npos && last != std::string::npos && last > tab) out.push_back({line.substr(0, tab), line.substr(tab + 1, last - tab - 1)});
  }
  return out;
}

int rank(const std::string& remote) { return remote == "upstream" ? 0 : remote == "origin" ? 1 : 2; }

}  // namespace

Repository parse_repository(const std::string& text, const std::optional<std::string>& host) {
  const auto wrong = [&] { return std::runtime_error("expected the \"[HOST/]OWNER/REPO\" format, got \"" + text + "\""); };
  // "host:8443/owner/repo" has a port; git's short form is known by its user.
  const bool is_url = text.find("://") != std::string::npos || text.find('@') != std::string::npos;
  if (const auto at = is_url ? location_of(text) : std::nullopt) {
    const auto found = owner_and_name(at->path);
    if (!found || at->host.empty()) throw wrong();
    return {host_name(at->ssh ? without_port(at->host) : at->host), found->first, found->second};
  }
  auto parts = split(text);
  if (parts.size() < 2 || parts.size() > 3 || !is_name(parts[parts.size() - 2]) || !is_name(parts.back())) throw wrong();
  if (parts.size() == 3) return {host_name(parts[0]), parts[1], parts[2]};
  if (!host) throw SignInNeeded("no host for " + text + ": name it as HOST/OWNER/REPO, or run:  ilm auth login --with-token -h <hostname>");
  return {*host, parts[0], parts[1]};
}

bool is_ssh_url(const std::string& text) {
  if (text.find("://") == std::string::npos && text.find('@') == std::string::npos) return false;
  const auto at = location_of(text);
  return at && at->ssh;
}

std::vector<KnownRemote> known_remotes(const dannan::config::Environment& environment, Configuration& configuration, Runner& git) {
  auto found = remotes(git);
  if (found.empty()) throw std::runtime_error("no git remotes found");
  std::stable_sort(found.begin(), found.end(), [](const Remote& a, const Remote& b) { return rank(a.name) < rank(b.name); });
  auto hosts = configuration.hosts();
  // ILM_HOST chooses among the remotes, and needs no sign-in with ILM_TOKEN.
  if (const auto set = environment.get("ILM_HOST"); set && !set->empty()) hosts = {host_name(*set)};
  std::vector<KnownRemote> out;
  for (const auto& remote : found) {
    const auto at = location_of(remote.url);
    if (!at) continue;
    const auto path = owner_and_name(at->path);
    if (!path) continue;
    std::string theirs = at->host;
    std::transform(theirs.begin(), theirs.end(), theirs.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; });
    if (!at->ssh && theirs.ends_with(":443")) theirs.erase(theirs.size() - 4);
    const auto host = std::find_if(hosts.begin(), hosts.end(),
                                   [&](const std::string& each) { return at->ssh ? without_port(theirs) == without_port(each) : theirs == each; });
    if (host != hosts.end()) out.push_back({remote.name, {*host, path->first, path->second}});
  }
  return out;
}

std::string default_remote_key(const std::string& remote) { return "remote." + remote + ".ilm-resolved"; }

std::optional<std::string> default_remote(Runner& git) {
  // Ends with 1 when there is none.
  const auto ended = git.capture({"git", "config", "--local", "--name-only", "--get-regexp", "^remote\\..*\\.ilm-resolved$"}, longest_git_answer);
  const auto line = ended.out.substr(0, ended.out.find('\n'));
  const auto around = default_remote_key("").size();
  if (ended.status != 0 || line.size() <= around) return std::nullopt;
  return line.substr(std::string_view("remote.").size(), line.size() - around);
}

Repository find_repository(const std::optional<std::string>& named, const dannan::config::Environment& environment, Configuration& configuration, Runner& git) {
  if (named) return parse_repository(*named, configuration.default_host());
  if (const auto set = environment.get("ILM_REPO"); set && !set->empty()) return parse_repository(*set, configuration.default_host());
  const auto known = known_remotes(environment, configuration, git);
  if (known.empty())
    throw std::runtime_error(
        "none of the git remotes configured for this repository point to a known host. To tell ilm about a new host, please use `ilm auth login "
        "--with-token`");
  if (known.size() > 1)
    if (const auto chosen = default_remote(git))
      for (const auto& each : known)
        if (each.name == *chosen) return each.repository;
  return known.front().repository;
}

std::string current_branch(Runner& git) {
  const auto ended = git.capture({"git", "symbolic-ref", "--quiet", "--short", "HEAD"}, longest_git_answer);
  const std::string name = ended.out.substr(0, ended.out.find('\n'));
  if (ended.status != 0 || name.empty()) throw std::runtime_error("unable to determine the current branch: not on any branch");
  return name;
}

}  // namespace ilmarinen::cli
