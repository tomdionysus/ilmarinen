//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/cli/configuration.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <span>
#include <stdexcept>
#include <string_view>

#include "ilmarinen/cli/flags.h"

namespace ilmarinen::cli {
namespace {

constexpr size_t file_limit = size_t{1} << 20;

struct Known {
  std::string_view key;
  std::string_view value;
  // What it may be; any text when these are empty.
  std::array<std::string_view, 2> choices;
  bool number = false;
};
constexpr std::string_view max_body = "api.max_body";
constexpr std::string_view jq_bytes = "jq.max_bytes";
constexpr std::string_view jq_depth = "jq.max_depth";
constexpr std::string_view jq_calls = "jq.max_calls";
constexpr std::string_view jq_value_depth = "jq.max_value_depth";
constexpr std::array<Known, 9> known{{{"git_protocol", "https", {"https", "ssh"}},
                                      {"editor", "", {}},
                                      {"prompt", "enabled", {"enabled", "disabled"}},
                                      {"pager", "", {}},
                                      {max_body, "67108864", {}, true},
                                      {jq_bytes, "16777216", {}, true},
                                      {jq_depth, "10000", {}, true},
                                      {jq_calls, "10000", {}, true},
                                      {jq_value_depth, "100000", {}, true}}};

// Digits alone, above 0.
std::optional<uint64_t> number_of(const std::string& text) {
  uint64_t out = 0;
  const auto read = std::from_chars(text.data(), text.data() + text.size(), out);
  if (read.ec != std::errc() || read.ptr != text.data() + text.size() || out == 0) return std::nullopt;
  return out;
}

std::string text_of(const dannan::identity::Secret& secret) {
  const auto bytes = secret.reveal();
  return {bytes.begin(), bytes.end()};
}

dannan::identity::Secret secret_of(const std::string& text) {
  return dannan::identity::Secret(std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}

// A map's scalar, without adding the key to the map as the plain operator
// does on a node that may be changed.
std::optional<std::string> scalar(const YAML::Node& map, const std::string& key) {
  if (!map || !map.IsMap()) return std::nullopt;
  const YAML::Node found = map[key];
  if (!found || !found.IsScalar()) return std::nullopt;
  return found.Scalar();
}

// The keys that are names: a list or a map may be a key in YAML, and names no
// host, account or setting.
std::vector<std::string> keys(const YAML::Node& map) {
  std::vector<std::string> out;
  if (map && map.IsMap())
    for (const auto& each : map)
      if (each.first.IsScalar()) out.push_back(each.first.Scalar());
  std::sort(out.begin(), out.end());
  return out;
}

// As a file's text; nothing when it cannot be written.
std::optional<std::string> emitted(const YAML::Node& document) {
  YAML::Emitter text;
  text << document;
  if (!text.good()) return std::nullopt;
  return std::string(text.c_str(), text.size()) + "\n";
}

// Whether the text is read as what it was written from. The emitter has faults
// (what follows an empty list as a key is lost), and they are not the file's.
bool reads_back(const std::string& text) {
  try {
    return emitted(YAML::Load(text)) == text;
  } catch (const YAML::Exception&) {
    return false;
  }
}

}  // namespace

std::string host_name(const std::string& text) {
  std::string out = text;
  std::transform(out.begin(), out.end(), out.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
  const auto fits = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == ':' || c == '[' || c == ']'; };
  if (out.empty() || out.ends_with(':') || !std::all_of(out.begin(), out.end(), fits)) throw UsageError("\"" + text + "\" is not a host name");
  try {
    dannan::http::parse_url("https://" + out);
  } catch (const std::invalid_argument&) {
    throw UsageError("\"" + text + "\" is not a host name");
  }
  return out;
}

Configuration::Configuration(const dannan::config::Environment& environment, Files& files) : _environment(environment), _files(files) {}

std::filesystem::path Configuration::directory() const {
  const auto set = [&](const char* name) {
    auto value = _environment.get(name);
    if (value && value->empty()) value.reset();
    return value;
  };
  if (const auto own = set("ILM_CONFIG_DIR")) return *own;
  if (const auto base = set("XDG_CONFIG_HOME")) return std::filesystem::path(*base) / "ilm";
  if (const auto home = set("HOME")) return std::filesystem::path(*home) / ".config" / "ilm";
  throw std::runtime_error("no configuration directory: set ILM_CONFIG_DIR or HOME");
}

YAML::Node& Configuration::load(std::optional<YAML::Node>& document, const char* name) {
  if (document) return *document;
  const auto path = directory() / name;
  YAML::Node read(YAML::NodeType::Map);
  if (const auto text = _files.read(path, file_limit)) {
    // The parser's own message may quote the line, so only the place is told.
    try {
      const auto parsed = YAML::Load(*text);
      if (parsed.IsMap())
        read = parsed;
      else if (!parsed.IsNull())
        throw std::runtime_error(path.string() + " is not a map of settings");
    } catch (const YAML::Exception& error) {
      throw std::runtime_error(path.string() + " cannot be read: line " + std::to_string(error.mark.line + 1));
    }
  }
  document.emplace(read);
  return *document;
}

void Configuration::save(const YAML::Node& document, const char* name) {
  const auto path = directory() / name;
  const auto text = emitted(document);
  if (!text || !reads_back(*text)) throw std::runtime_error(path.string() + " is left as it was: what is in it cannot be written again without loss");
  _files.replace(path, *text);
}

std::vector<std::string> Configuration::hosts() { return keys(signed_in()); }

std::optional<std::string> Configuration::default_host() {
  if (const auto named = _environment.get("ILM_HOST"); named && !named->empty()) return host_name(*named);
  const auto all = hosts();
  if (all.size() != 1) return std::nullopt;
  return all.front();
}

std::vector<Configuration::Account> Configuration::accounts(const std::optional<std::string>& host) {
  std::vector<Account> out;
  const YAML::Node& all = signed_in();
  for (const auto& name : hosts()) {
    if (host && name != *host) continue;
    const YAML::Node entry = all[name];
    const auto active = scalar(entry, "user");
    if (!entry.IsMap()) continue;
    for (const auto& user : keys(entry["users"])) out.push_back({name, user, active == user});
  }
  return out;
}

std::optional<Configuration::Token> Configuration::token(const std::string& host, const std::optional<std::string>& user) {
  if (!user) {
    if (const auto given = _environment.get("ILM_TOKEN"); given && !given->empty()) {
      const auto its = default_host();
      if (!its || *its == host) return Token{secret_of(*given), "ILM_TOKEN"};
    }
  }
  for (const auto& account : accounts(host)) {
    if (user ? account.user != *user : !account.active) continue;
    const YAML::Node& all = signed_in();
    const YAML::Node entry = all[host]["users"][account.user];
    if (const auto text = scalar(entry, "oauth_token"); text && !text->empty()) return Token{secret_of(*text), (directory() / "hosts.yml").string()};
  }
  return std::nullopt;
}

void Configuration::refuse_unless_map(const YAML::Node& entry, const std::string& name) const {
  if (entry && !entry.IsNull() && !entry.IsMap()) throw std::runtime_error((directory() / "hosts.yml").string() + ": " + name + " is not a map");
}

void Configuration::sign_in(const std::string& host, const std::string& user, const dannan::identity::Secret& token) {
  const YAML::Node& all = signed_in();
  const YAML::Node entry = all[host];
  refuse_unless_map(entry, host);
  if (entry && entry.IsMap()) {
    const YAML::Node users = entry["users"];
    refuse_unless_map(users, "users of " + host);
    if (users && users.IsMap()) {
      const YAML::Node its = users[user];
      refuse_unless_map(its, user + " of " + host);
    }
  }
  auto changed = YAML::Clone(signed_in());
  changed[host]["users"][user]["oauth_token"] = text_of(token);
  changed[host]["user"] = user;
  save(changed, "hosts.yml");
  _hosts.emplace(changed);
}

bool Configuration::sign_out(const std::string& host, const std::string& user) {
  const auto all = accounts(host);
  const auto found = std::find_if(all.begin(), all.end(), [&](const Account& each) { return each.user == user; });
  if (found == all.end()) return false;
  auto changed = YAML::Clone(signed_in());
  if (all.size() == 1) {
    changed.remove(host);
  } else {
    changed[host]["users"].remove(user);
    if (found->active) changed[host]["user"] = all[found == all.begin() ? 1 : 0].user;
  }
  save(changed, "hosts.yml");
  _hosts.emplace(changed);
  return true;
}

bool Configuration::switch_to(const std::string& host, const std::string& user) {
  const auto all = accounts(host);
  if (std::none_of(all.begin(), all.end(), [&](const Account& each) { return each.user == user; })) return false;
  auto changed = YAML::Clone(signed_in());
  changed[host]["user"] = user;
  save(changed, "hosts.yml");
  _hosts.emplace(changed);
  return true;
}

std::optional<std::string> Configuration::get(const std::string& key, const std::optional<std::string>& host) {
  if (host) {
    const auto all = hosts();
    if (std::find(all.begin(), all.end(), *host) != all.end()) {
      const YAML::Node& entries = signed_in();
      if (key != "users" && key != "user")
        if (auto own = scalar(entries[*host], key)) return own;
    }
  }
  if (auto set = scalar(settings(), key)) return set;
  for (const auto& each : known)
    if (key == each.key) return std::string(each.value);
  return std::nullopt;
}

bool Configuration::set(const std::string& key, const std::string& value, const std::optional<std::string>& host) {
  const auto found = std::find_if(known.begin(), known.end(), [&](const Known& each) { return key == each.key; });
  if (found != known.end() && !found->choices[0].empty() && std::find(found->choices.begin(), found->choices.end(), value) == found->choices.end()) {
    throw UsageError("failed to set \"" + key + "\" to \"" + value + "\": valid values are '" + std::string(found->choices[0]) + "', '" +
                     std::string(found->choices[1]) + "'");
  }
  if (found != known.end() && found->number && !number_of(value))
    throw UsageError("failed to set \"" + key + "\" to \"" + value + "\": it is a number above 0");
  if (host) {
    if (key == "users" || key == "user") throw UsageError("\"" + key + "\" is not a setting: see `ilm auth`");
    const auto all = hosts();
    if (std::find(all.begin(), all.end(), *host) == all.end()) throw UsageError("not signed in to " + *host);
    const YAML::Node& entries = signed_in();
    const YAML::Node entry = entries[*host];
    refuse_unless_map(entry, *host);
    auto changed = YAML::Clone(signed_in());
    changed[*host][key] = value;
    save(changed, "hosts.yml");
    _hosts.emplace(changed);
  } else {
    auto changed = YAML::Clone(settings());
    changed[key] = value;
    save(changed, "config.yml");
    _settings.emplace(changed);
  }
  return found != known.end();
}

uint64_t Configuration::number(std::string_view key) {
  const auto out = number_of(get(std::string(key)).value_or(""));
  if (!out) throw std::runtime_error((directory() / "config.yml").string() + ": " + std::string(key) + " is not a number above 0");
  return *out;
}

uint64_t Configuration::longest_answer() { return number(max_body); }

JqLimits Configuration::jq_limits() { return {number(jq_bytes), number(jq_depth), number(jq_calls), number(jq_value_depth)}; }

std::vector<std::pair<std::string, std::string>> Configuration::list(const std::optional<std::string>& host) {
  std::vector<std::pair<std::string, std::string>> out;
  for (const auto& each : known) {
    const std::string key(each.key);
    out.emplace_back(key, get(key, host).value_or(""));
  }
  return out;
}

}  // namespace ilmarinen::cli
