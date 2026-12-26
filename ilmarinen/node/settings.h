//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// ilmarinend's own settings. Its main is Dannan's node-program helper, which
// reads cluster.*, log.* and node.* for every node program of the stack, in
// the stack's pattern (Dannan's docs/config.md): defaults, the YAML file
// (--config, $ILMARINEN_CONFIG, else /etc/ilmarinen/config.yaml if it
// exists), secrets.yaml beside it, ILMARINEN_* variables, then flags.
// Ilmarinen adds:
//
//   storage.data.path, storage.data.limit, storage.data.reserve_free: the
//     node's Dagda store's DATA backend, where packs' bytes live (design
//     4.1). Required: a node without one could hold no pack.
//   storage.spool.path: where a push's pack is spooled before its pieces are
//     written; default `<cluster.state>/ilmarinen/spool`.
//   storage.blocking_threads: the threads Dagda's blocking CONTROL calls and
//     the spool's reads run on (repo/pack_store.h), 1 to 64, default 4.
//   init.shards: the shard count `ilmarinend init` makes the cluster with
//     (design 4.2), 1 to 1024, default 16; read only by init, and fixed after.
//   init.admin: the name of the administrator `ilmarinend init` makes, default
//     `admin`; read only by init.
//   https.listen.address, https.listen.port (default 443), https.tls.certificate,
//     https.tls.key, https.tls.ca: the HTTPS listener smart HTTP is served on
//     (design 6.1), named as Dannan's helper names every listener. TLS always:
//     a node serving without a certificate and its key is refused at start.
//   tls.relaxations.https.key_exchange.refuse and
//     tls.relaxations.https.certificate.refuse: whether the listener turns
//     away clients with no post-quantum key exchange, and a classical
//     certificate of its own (http/tls.h); default no, with a WARN at each use.
//   https.trusted_proxies: the load balancers (CIDRs) whose PROXY protocol v2
//     header is required and believed, and whose forwarded fields are
//     (design 6.4); empty by default.
//   https.idle_ms: a git route's no-progress deadline, 1000 to 3600000,
//     default 120000 (design 6.4); a load balancer's timeouts must be at least
//     this.
//   https.drain_grace_ms: how long a stopping node serves on once it says it
//     is not ready, before its listener closes, 0 to 600000, default 15000;
//     shorter than node.drain_ms (default 30000). The default is HAProxy's
//     check, (fall + 1) x inter = (2 + 1) x 5 s: by then every load balancer
//     has marked the node down and sends it nothing new. A change to that
//     check changes this (the haproxy.cfg backend says so too).
//   https.public_url: what the cluster is called by its clients (design 6.4),
//     `https://<host>[:<port>]` with no path, as the REST API's clone URLs
//     give it; none: no clone URL is given, and an LFS action's URL is
//     the request's own host.
//   lfs.max_object_bytes: the longest Git LFS object taken (design 6.5), 1
//     to 64 GiB, default 2 GiB; never past what lfs_pieces_max pieces of
//     this node's extent size hold.
//   ls_refs.max_prefixes: the ref-prefixes of one ls-refs past which every
//     ref is listed, as git does; 1 to 1048576, default git's 65536.
//   gate.backoff_most_ms: the longest a node coming into service waits
//     before it asks afresh whether a space has caught up, after reads of
//     its peers' heads fail in a row (node/caught_up_gate.h), 1000 to
//     3600000, default 30000.
//   admin.cors_origins: the origins the administration API answers from a
//     browser (Tir Admin's console), each `https://<host>[:<port>]` as a
//     browser sends it: lower case, no path, no `:443`; none by default.
//   admin.plugin_path: the directory of the built Tir Admin plugin
//     (admin/plugin_manifest.h); none: the node offers no plugin.
//   lugh.issuers: each Lugh whose access tokens are believed, as they name it
//     (`iss`, an https URL); none: no Lugh is asked.
//   lugh.ca: the roots the issuers' certificates chain to; default the
//     system's.
//   tls.relaxations.lugh.key_exchange.refuse and
//     tls.relaxations.lugh.certificate.refuse: whether a Lugh with no
//     post-quantum key exchange, or with a classical certificate, is not
//     connected to (http/tls.h); default no, with a WARN at each use.
//
// The Dagda store is the one Lir's is (its state in "dagda" under the node's
// state directory, its key derived from the cluster key, heads on), with its
// DATA backend required. Every refusal is a dannan::config::ConfigError
// naming the key, so a setting that cannot be used stops the start (exit 2).

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dagda/domain/storage_key.h"
#include "dagda/node.h"
#include "dannan/config/config.h"
#include "dannan/crypto/relaxation.h"
#include "dannan/crypto/suite.h"
#include "dannan/listen/limits.h"
#include "dannan/node.h"
#include "dannan/storage/file_system.h"
#include "dannan/supervise/node_program.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/shard.h"

namespace ilmarinen::node {

inline constexpr std::string_view settings_prefix = "ILMARINEN";
// Read when no file is named and it exists.
inline constexpr const char* default_config = "/etc/ilmarinen/config.yaml";

struct HttpsSettings {
  dannan::supervise::ListenerSettings listener;
  // What it takes that is not post-quantum: http/tls.h.
  dannan::crypto::Relaxation key_exchange;
  dannan::crypto::Relaxation certificate;
  std::vector<dannan::listen::Prefix> trusted_proxies;
  std::chrono::milliseconds idle{120000};
  // (fall + 1) x inter of HAProxy's health check: see https.drain_grace_ms.
  std::chrono::milliseconds drain_grace{15000};
  std::optional<std::string> public_url;
};

inline constexpr uint16_t https_default_port = 443;

struct AdminSettings {
  std::vector<std::string> cors_origins;
  std::optional<std::filesystem::path> plugin;
};

struct LughSettings {
  std::vector<std::string> issuers;
  std::optional<std::filesystem::path> ca;
  // What of a Lugh's TLS is taken that is not post-quantum: http/tls.h.
  dannan::crypto::Relaxation key_exchange;
  dannan::crypto::Relaxation certificate;
};

struct NodeSettings {
  std::filesystem::path spool;
  size_t blocking_threads = 4;
  uint32_t init_shards = repo::default_shards;
  std::string init_admin = "admin";
  HttpsSettings https;
  uint64_t lfs_max_object_bytes = uint64_t{2} << 30;
  size_t ls_refs_max_prefixes = 65536;
  std::chrono::milliseconds gate_backoff_most{30000};
  AdminSettings admin;
  LughSettings lugh;
};

// Adds Ilmarinen's own settings to the helper's reader.
void add_settings(dannan::config::Reader& reader);

// The reader the node-program helper reads ilmarinend's command line with:
// Dannan's program settings and Ilmarinen's, under its prefix.
dannan::config::Reader program_reader(const dannan::config::Environment& environment);

// `arguments` without the command word `word`, as `reader` finds it: the
// first argument equal to the word whose removal leaves no positional word
// (so a flag's value that happens to be the word is kept). None when there is
// none. For a command that runs with a node (`ilmarinend init`): the helper
// runs a command word before any node is built, so the command runs the
// helper again without it.
std::optional<std::vector<std::string>> arguments_without(const dannan::config::Reader& reader, const std::vector<std::string>& arguments,
                                                          const std::string& word);

// Ilmarinen's rule for a node, after Dannan's: a state directory, and a
// cluster key, from which the store's key is derived.
void require_node(const dannan::config::Settings& settings, const dannan::NodeConfig& node);

// Whether `url` is a public URL as https.public_url takes it: "https://", a
// host of letters, digits, '-' and '.', or a bracketed address, an optional
// port, and nothing after.
bool valid_public_url(std::string_view url) noexcept;

// Whether `origin` is an https origin as a browser writes it, which is how
// admin.cors_origins is matched: a public URL in lower case without the
// scheme's own port.
bool valid_origin(std::string_view origin) noexcept;

// Ilmarinen's settings, checked.
NodeSettings node_settings(const dannan::config::Settings& settings, const dannan::NodeConfig& node);

// The key the store's data is sealed under, from the cluster key file read
// through `files`. The file is read as version 1 of the cluster key, with
// SHA-256 and its HKDF, which is what every store was sealed under: the key a
// node of today proves itself with is version 2's, and opens none of it.
std::shared_ptr<const dagda::domain::StorageKey> storage_key(const dannan::config::Settings& settings, dannan::storage::FileSystem& files,
                                                             const dannan::crypto::Hash& sha256, std::shared_ptr<const dannan::crypto::Kdf> hkdf_sha256);

// The node's Dagda store, as the header says; its ports are the root's to set.
dagda::NodeOptions store_options(const dannan::config::Settings& settings, const dannan::NodeConfig& node);

// The pack store's options on this node: its pieces cut at the store's
// extent size (design 4.1).
repo::PackStoreOptions pack_options(const dagda::NodeOptions& store);

}  // namespace ilmarinen::node
