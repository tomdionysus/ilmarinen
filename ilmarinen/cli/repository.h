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

#include "dannan/config/config.h"
#include "ilmarinen/cli/configuration.h"
#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli {

// The repository a command is for, found as `gh` finds it: the one named with
// `--repo`, else ILM_REPO, else the one that the working tree's git remotes
// point to. Failures are std::runtime_error. A name is checked only for what
// a path of the API cannot hold; whether it exists is the forge's to say.

struct Repository {
  // As hosts.yml names it.
  std::string host;
  std::string owner;
  std::string name;

  std::string path() const { return owner + "/" + name; }
  bool operator==(const Repository&) const = default;
};

// "[HOST/]OWNER/REPO", or a URL as git takes one. `host` is for text with none.
Repository parse_repository(const std::string& text, const std::optional<std::string>& host);

// Whether the text is a repository's SSH URL, git's short form included.
bool is_ssh_url(const std::string& text);

// A git remote that points to a repository on a host signed in to.
struct KnownRemote {
  std::string name;
  Repository repository;
};

// The working tree's, "upstream" first, then "origin", then in git's order.
// Throws when it has no remotes at all.
std::vector<KnownRemote> known_remotes(const dannan::config::Environment& environment, Configuration& configuration, Runner& git);

// The remote `ilm repo set-default` chose, by the setting it leaves in the
// repository's own git configuration.
std::optional<std::string> default_remote(Runner& git);
std::string default_remote_key(const std::string& remote);

// Finds it, asking git when it must. Of several known remotes the default one
// is meant, else the first.
Repository find_repository(const std::optional<std::string>& named, const dannan::config::Environment& environment, Configuration& configuration, Runner& git);

// The branch checked out.
std::string current_branch(Runner& git);

}  // namespace ilmarinen::cli
