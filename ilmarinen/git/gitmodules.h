//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The .gitmodules checks of git's fsck (fsck.c, fsck_gitmodules_fn;
// submodule-config.c), which close the submodule attacks on clients:
// a submodule name that climbs out of .git/modules (CVE-2018-11235), a path
// or url that a client's git would read as an option (CVE-2018-17456), an
// update command that runs a shell, and a url whose newline would smuggle a
// line into a credential helper (CVE-2020-11008). A blob found at
// .gitmodules in any tree is parsed as git's config syntax, bounded, and
// each submodule's name, path, url and update are checked. Each finding at
// most once, by git's message ids and default severities: gitmodulesLarge,
// gitmodulesName, gitmodulesPath, gitmodulesUrl and gitmodulesUpdate are
// errors; gitmodulesParse, a file git cannot parse, is info.
//
// The url checks are git's: a leading '-'; for a relative url and a git://
// url, a newline once percent-decoded; for an http, https, ftp or ftps url,
// a newline or carriage return once decoded, or no host. Other urls (scp-like
// "host:path", local paths) are not checked, as git does not check them.

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ilmarinen/git/object.h"

namespace ilmarinen::git {

struct ConfigEntry {
  // Lower-cased, as git compares them.
  std::string section;
  // As written: subsections are case-sensitive.
  std::optional<std::string> subsection;
  std::string key;
  // Nothing for a key with no '=' (git's implicit true).
  std::optional<std::string> value;
};

class MalformedConfig : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// git's config syntax: sections, quoted subsections with escapes, keys,
// values with quotes, escapes and continuation lines, comments. Throws
// MalformedConfig for what git's parser refuses.
std::vector<ConfigEntry> parse_config(std::string_view text);

// The checks of a blob found at .gitmodules. `max_size`: past it,
// gitmodulesLarge and no parse.
std::vector<Finding> check_gitmodules(std::span<const uint8_t> blob, size_t max_size = size_t{1} << 20);

// git's check_submodule_name: not empty, and no ".." path component, with '/'
// or '\' as separators.
bool valid_submodule_name(std::string_view name) noexcept;
// git's check_submodule_url, as above.
bool valid_submodule_url(std::string_view url);

}  // namespace ilmarinen::git
