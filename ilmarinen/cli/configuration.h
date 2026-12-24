//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

#include <yaml-cpp/yaml.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dannan/config/config.h"
#include "dannan/identity/secure_memory.h"
#include "ilmarinen/cli/ports.h"

namespace ilmarinen::cli {

// `ilm`'s configuration, laid out as `gh` lays out its own: config.yml holds
// the settings, hosts.yml each host with its users, their tokens and the
// settings that are for that host alone. Both are in ILM_CONFIG_DIR, else
// $XDG_CONFIG_HOME/ilm, else ~/.config/ilm. What it does not know in either
// file is kept as it is. Each file is read when first asked for and written
// whole, for its owner alone, by every change. Failures are
// std::runtime_error; a message names the file, never a token. Not
// thread-safe.
class Configuration {
 public:
  // Both must outlive it.
  Configuration(const dannan::config::Environment& environment, Files& files);

  struct Account {
    std::string host;
    std::string user;
    // The one its host's commands run as.
    bool active = false;
  };
  struct Token {
    dannan::identity::Secret text;
    // "ILM_TOKEN", or the file it is in.
    std::string source;
  };

  std::filesystem::path directory() const;

  // The hosts signed in to, by name.
  std::vector<std::string> hosts();
  // The host meant when none is named: ILM_HOST, else the only one signed in
  // to. With none or several, there is none.
  std::optional<std::string> default_host();
  // A host's accounts, by name, or every host's.
  std::vector<Account> accounts(const std::optional<std::string>& host = std::nullopt);
  // The token for a host: ILM_TOKEN first, else its active user's, or that of
  // `user`. ILM_TOKEN is for one host, the default one when there is one, so
  // it is never sent to another that a command names.
  std::optional<Token> token(const std::string& host, const std::optional<std::string>& user = std::nullopt);

  // Adds an account and makes it its host's active one.
  void sign_in(const std::string& host, const std::string& user, const dannan::identity::Secret& token);
  // Removes an account; false when there is none. Another of the host's
  // becomes its active one, and a host with none left is removed.
  bool sign_out(const std::string& host, const std::string& user);
  // Makes another account the host's active one; false when there is none.
  bool switch_to(const std::string& host, const std::string& user);

  // A setting: the host's own when it has one, else config.yml's, else its
  // default. Nothing for a name that is neither known nor set.
  std::optional<std::string> get(const std::string& key, const std::optional<std::string>& host = std::nullopt);
  // Sets it, for a host alone when one is named. Throws UsageError for a
  // value a known setting does not take. Answers whether the key is a known
  // one; one that is not is set all the same, as `gh` sets it.
  bool set(const std::string& key, const std::string& value, const std::optional<std::string>& host = std::nullopt);
  // The setting api.max_body: the longest answer taken from a forge, in bytes.
  uint64_t longest_answer();
  // The settings jq.max_bytes, jq.max_depth, jq.max_calls and
  // jq.max_value_depth.
  JqLimits jq_limits();
  // Every known setting with its value.
  std::vector<std::pair<std::string, std::string>> list(const std::optional<std::string>& host = std::nullopt);

 private:
  // A setting that is a number above 0; std::runtime_error, naming the file, when it is not.
  uint64_t number(std::string_view key);
  YAML::Node& load(std::optional<YAML::Node>& document, const char* name);
  YAML::Node& settings() { return load(_settings, "config.yml"); }
  YAML::Node& signed_in() { return load(_hosts, "hosts.yml"); }
  // Throws, and leaves the file as it was, when the text would not be read
  // back as the document.
  void save(const YAML::Node& document, const char* name);
  // Throws for something in hosts.yml that is there and is not a map, which
  // writing under it would lose.
  void refuse_unless_map(const YAML::Node& entry, const std::string& name) const;

  const dannan::config::Environment& _environment;
  Files& _files;
  std::optional<YAML::Node> _settings;
  std::optional<YAML::Node> _hosts;
};

// A host as it is held and compared: lower case, with its port if it has one.
// Throws UsageError for what is not a host: a scheme, a path, a user.
std::string host_name(const std::string& text);

}  // namespace ilmarinen::cli
