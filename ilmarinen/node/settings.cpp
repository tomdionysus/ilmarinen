//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/node/settings.h"

#include <cctype>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

#include "dannan/identity/cluster_key.h"
#include "dannan/supervise/node_program.h"
#include "ilmarinen/directory/records.h"
#include "ilmarinen/http/tls.h"

namespace ilmarinen::node {

namespace config = dannan::config;
using Kind = config::Setting::Kind;

namespace {

// The flag and the variable made from the key, by Dannan's docs/config.md rule.
config::Setting setting(std::string key, Kind kind, std::string what) {
  std::string flag = "--";
  std::string variable = std::string(settings_prefix) + "_";
  for (const char c : key) {
    flag += (c == '.' || c == '_') ? '-' : c;
    variable += (c == '.' || c == '-') ? '_' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  }
  return {std::move(key), kind, std::move(flag), std::move(variable), std::move(what)};
}

constexpr int64_t blocking_threads_max = 64;
constexpr uint64_t https_idle_least = 1000;
constexpr uint64_t https_idle_most = 3600000;
constexpr int64_t drain_grace_most = 600000;
// Dannan's node.drain_ms default (supervise/node_program.cpp).
constexpr int64_t drain_default_ms = 30000;
constexpr int64_t lfs_object_most = int64_t{1} << 36;
constexpr int64_t gate_backoff_least = 1000;
constexpr int64_t gate_backoff_most = 3600000;

}  // namespace

bool valid_public_url(std::string_view url) noexcept {
  constexpr std::string_view scheme = "https://";
  if (!url.starts_with(scheme) || url.size() > 253 + scheme.size() + 6) return false;
  auto rest = url.substr(scheme.size());
  if (rest.empty()) return false;
  if (rest.front() == '[') {
    const auto close = rest.find(']');
    if (close == std::string_view::npos || close == 1) return false;
    for (const char c : rest.substr(1, close - 1))
      if (!std::isxdigit(static_cast<unsigned char>(c)) && c != ':' && c != '.') return false;
    rest.remove_prefix(close + 1);
  } else {
    size_t host = 0;
    while (host < rest.size() && rest[host] != ':') {
      const char c = rest[host];
      if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '.') return false;
      ++host;
    }
    if (host == 0) return false;
    rest.remove_prefix(host);
  }
  if (rest.empty()) return true;
  if (rest.front() != ':' || rest.size() < 2 || rest.size() > 6) return false;
  uint32_t port = 0;
  for (const char c : rest.substr(1)) {
    if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    port = port * 10 + static_cast<uint32_t>(c - '0');
  }
  return port >= 1 && port <= 65535;
}

bool valid_origin(std::string_view origin) noexcept {
  if (!valid_public_url(origin) || origin.ends_with(":443")) return false;
  for (const char c : origin)
    if (std::isupper(static_cast<unsigned char>(c))) return false;
  return true;
}

void add_settings(config::Reader& reader) {
  for (auto s : {
           setting("storage.data.path", Kind::value, "the store's DATA directory, where packs' bytes live"),
           setting("storage.data.limit", Kind::value, "the most bytes the DATA directory holds"),
           setting("storage.data.reserve_free", Kind::value, "free bytes the DATA directory's filesystem keeps"),
           setting("storage.spool.path", Kind::value, "where a push's pack is spooled before it is stored; default <cluster.state>/ilmarinen/spool"),
           setting("storage.blocking_threads", Kind::value, "threads for the store's blocking calls, 1 to 64"),
           setting("init.shards", Kind::value, "the shard count `ilmarinend init` makes the cluster with, 1 to 1024; fixed after"),
           setting("init.admin", Kind::value, "the name of the administrator `ilmarinend init` makes; default admin"),
           setting("https.public_url", Kind::value, "the cluster's URL as its clients call it, https://<host>[:<port>]"),
           setting("https.trusted_proxies", Kind::list, "load balancers (CIDRs) whose PROXY v2 header and forwarded fields are believed"),
           setting("https.idle_ms", Kind::value, "a git transfer's no-progress deadline in milliseconds, 1000 to 3600000"),
           setting("https.drain_grace_ms", Kind::value,
                   "how long a stopping node serves on after it says it is not ready, 0 to 600000, under node.drain_ms; default 15000"),
           setting("lfs.max_object_bytes", Kind::value, "the longest Git LFS object taken, 1 to 64 GiB; default 2 GiB"),
           setting("ls_refs.max_prefixes", Kind::value,
                   "the ref-prefixes one ls-refs may name before it is answered with every ref, as git does, 1 to 1048576; default 65536"),
           setting("gate.backoff_most_ms", Kind::value,
                   "the longest wait before a node coming into service asks afresh after failed reads, 1000 to 3600000; default 30000"),
           setting("admin.cors_origins", Kind::list, "the origins the administration API answers from a browser, each https://<host>[:<port>]; default none"),
           setting("admin.plugin_path", Kind::value, "the directory of the built Tir Admin plugin; default none"),
           setting("lugh.issuers", Kind::list, "each Lugh whose access tokens are believed, as they name it; default none"),
           setting("lugh.ca", Kind::value, "the roots the issuers' certificates chain to; default the system's"),
       })
    reader.settings.push_back(std::move(s));
  dannan::supervise::add_listener_settings(reader, std::string(settings_prefix), "https", https_default_port);
  dannan::supervise::add_relaxation_setting(reader, std::string(settings_prefix), http::key_exchange_relaxation, http::key_exchange_allows);
  dannan::supervise::add_relaxation_setting(reader, std::string(settings_prefix), http::certificate_relaxation, http::certificate_allows);
  dannan::supervise::add_relaxation_setting(reader, std::string(settings_prefix), http::lugh_key_exchange_relaxation, http::lugh_key_exchange_allows);
  dannan::supervise::add_relaxation_setting(reader, std::string(settings_prefix), http::lugh_certificate_relaxation, http::lugh_certificate_allows);
}

void require_node(const config::Settings& settings, const dannan::NodeConfig& node) {
  if (node.state_path.empty()) throw config::ConfigError("cluster.state is required: the node's state directory");
  if (!settings.find("cluster.key")) throw config::ConfigError("cluster.key is required: the store's key is derived from it");
}

NodeSettings node_settings(const config::Settings& settings, const dannan::NodeConfig& node) {
  NodeSettings out;
  if (const auto spool = settings.path_of("storage.spool.path"))
    out.spool = *spool;
  else
    out.spool = node.state_path / "ilmarinen" / "spool";
  if (const auto threads = settings.number("storage.blocking_threads", 1, blocking_threads_max)) out.blocking_threads = static_cast<size_t>(*threads);
  out.init_shards = static_cast<uint32_t>(settings.number("init.shards", 1, directory::shards_max).value_or(repo::default_shards));
  if (const auto admin = settings.text("init.admin")) {
    if (!directory::valid_owner_name(*admin)) throw settings.refuse("init.admin", "a user name: letters, digits and single hyphens, 1 to 39");
    out.init_admin = *admin;
  }
  if (const auto url = settings.text("https.public_url")) {
    if (!valid_public_url(*url)) throw settings.refuse("https.public_url", "https://<host>[:<port>], with no path");
    out.https.public_url = *url;
  }
  out.https.listener = dannan::supervise::listener_settings(settings, "https", https_default_port);
  out.https.key_exchange = dannan::supervise::relaxation_setting(settings, http::key_exchange_relaxation, http::key_exchange_allows);
  out.https.certificate = dannan::supervise::relaxation_setting(settings, http::certificate_relaxation, http::certificate_allows);
  for (const auto& text : settings.list("https.trusted_proxies")) {
    try {
      out.https.trusted_proxies.push_back(dannan::listen::Prefix::parse(text));
    } catch (const std::invalid_argument&) {
      throw settings.refuse("https.trusted_proxies", "a list of addresses or CIDRs");
    }
  }
  if (const auto idle = settings.number("https.idle_ms", https_idle_least, https_idle_most)) out.https.idle = std::chrono::milliseconds(*idle);
  if (const auto grace = settings.number("https.drain_grace_ms", 0, drain_grace_most)) out.https.drain_grace = std::chrono::milliseconds(*grace);
  const auto drain = settings.number("node.drain_ms", 0, INT64_MAX).value_or(drain_default_ms);
  if (out.https.drain_grace.count() >= static_cast<int64_t>(drain))
    throw settings.refuse("https.drain_grace_ms", "shorter than node.drain_ms (" + std::to_string(drain) + "), or the drain ends before the listener closes");
  if (const auto most = settings.number("lfs.max_object_bytes", 1, lfs_object_most)) out.lfs_max_object_bytes = static_cast<uint64_t>(*most);
  if (const auto most = settings.number("ls_refs.max_prefixes", 1, 1 << 20)) out.ls_refs_max_prefixes = static_cast<size_t>(*most);
  if (const auto most = settings.number("gate.backoff_most_ms", gate_backoff_least, gate_backoff_most))
    out.gate_backoff_most = std::chrono::milliseconds(*most);
  out.admin.cors_origins = settings.list("admin.cors_origins");
  for (const auto& origin : out.admin.cors_origins)
    if (!valid_origin(origin))
      throw settings.refuse("admin.cors_origins", "a list of https://<host>[:<port>] as a browser sends them: lower case, no path, no :443");
  if (const auto plugin = settings.path_of("admin.plugin_path")) out.admin.plugin = *plugin;
  out.lugh.issuers = settings.list("lugh.issuers");
  constexpr std::string_view scheme = "https://";
  for (const auto& issuer : out.lugh.issuers)
    if (!issuer.starts_with(scheme) || issuer.size() == scheme.size())
      throw settings.refuse("lugh.issuers", "a list of https URLs, as the issuers' tokens name them");
  if (const auto ca = settings.path_of("lugh.ca")) out.lugh.ca = *ca;
  out.lugh.key_exchange = dannan::supervise::relaxation_setting(settings, http::lugh_key_exchange_relaxation, http::lugh_key_exchange_allows);
  out.lugh.certificate = dannan::supervise::relaxation_setting(settings, http::lugh_certificate_relaxation, http::lugh_certificate_allows);
  return out;
}

std::shared_ptr<const dagda::domain::StorageKey> storage_key(const config::Settings& settings, dannan::storage::FileSystem& files,
                                                             const dannan::crypto::Hash& sha256, std::shared_ptr<const dannan::crypto::Kdf> hkdf_sha256) {
  const auto path = settings.path_of("cluster.key");
  if (!path) throw config::ConfigError("cluster.key is required: the store's key is derived from it");
  const auto cluster = dannan::identity::load_cluster_key(files, *path, sha256, std::move(hkdf_sha256), dannan::identity::cluster_key_v1);
  return std::make_shared<const dagda::domain::StorageKey>(cluster.derive(dagda::domain::storage_key_label_v1, 32));
}

dagda::NodeOptions store_options(const config::Settings& settings, const dannan::NodeConfig& node) {
  require_node(settings, node);
  dagda::NodeOptions out;
  out.state = node.state_path / "dagda";
  out.heads = true;
  constexpr int64_t most = std::numeric_limits<int64_t>::max();
  const auto path = settings.path_of("storage.data.path");
  const auto limit = settings.number("storage.data.limit", 1, most);
  const auto reserve = settings.number("storage.data.reserve_free", 0, most);
  if (!path) throw config::ConfigError("storage.data.path is required: packs' bytes live in the store's DATA directory");
  if (!limit) throw config::ConfigError("storage.data.limit is required with storage.data.path");
  out.pool.backends.push_back({*path, static_cast<uint64_t>(*limit), static_cast<uint64_t>(reserve.value_or(0))});
  return out;
}

config::Reader program_reader(const config::Environment& environment) {
  config::Reader reader;
  dannan::supervise::add_program_settings(reader, std::string(settings_prefix));
  add_settings(reader);
  reader.config_variable = std::string(settings_prefix) + "_CONFIG";
  reader.default_path = default_config;
  reader.environment = &environment;
  return reader;
}

std::optional<std::vector<std::string>> arguments_without(const config::Reader& reader, const std::vector<std::string>& arguments, const std::string& word) {
  for (size_t i = 0; i < arguments.size(); ++i) {
    if (arguments[i] != word) continue;
    auto rest = arguments;
    rest.erase(rest.begin() + static_cast<std::ptrdiff_t>(i));
    // A flag's value taken away leaves the flag without one, which the reader refuses.
    try {
      if (reader.read(rest).positional.empty()) return rest;
    } catch (const config::ConfigError&) {
    }
  }
  return std::nullopt;
}

repo::PackStoreOptions pack_options(const dagda::NodeOptions& store) {
  repo::PackStoreOptions out;
  out.piece_bytes = store.store.extent_size;
  return out;
}

}  // namespace ilmarinen::node
