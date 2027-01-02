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
//   https.trusted_proxies: the load balancers (CIDRs) whose PROXY protocol v2
//     header is required and believed, and whose forwarded fields are
//     (design 6.4); empty by default.
//   https.drain_grace_ms: how long a stopping node serves on once it says it
//     is not ready, before its listener closes, 0 to 600000, default 15000;
//     shorter than node.drain_ms (default 30000). The default is HAProxy's
//     check, (fall + 1) x inter = (2 + 1) x 5 s: by then every load balancer
//     has marked the node down and sends it nothing new. A change to that
//     check changes this (the haproxy.cfg backend says so too).
//   gate.backoff_most_ms: the longest a node coming into service waits
//     before it asks afresh whether a space has caught up, after reads of
//     its peers' heads fail in a row (node/caught_up_gate.h), 1000 to
//     3600000, default 30000.
//   await.retry_first_ms: the wait before a starting node reads the shard
//     count again after a read that could not happen (node/await_shards.h),
//     1 to 3600000, default 1000; it doubles at each failure in a row up to
//   await.retry_longest_ms: 1000 to 3600000 and not under the first, default
//     60000. The wait never gives up while the node starts.
//
// https.public_url, https.idle_ms, lfs.max_object_bytes,
// ls_refs.max_prefixes and maintenance.index.{max_unnamed_packs,
// growth_divisor} are the cluster's (directory/cluster_settings.h), set
// through PUT /api/v1/settings/<key>: a node that names one is refused at
// start, naming the key and its route, so a value an operator set is never
// silently ignored.
//
// The Dagda store is the one Lir's is (its state in "dagda" under the node's
// state directory, its key derived from the cluster key, heads on), with its
// DATA backend required. Every refusal is a dannan::config::ConfigError
// naming the key, so a setting that cannot be used stops the start (exit 2).

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dagda/node.h"
#include "dannan/config/config.h"
#include "dannan/listen/limits.h"
#include "dannan/node.h"
#include "dannan/supervise/node_program.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/shard.h"
#include "ilmarinen/repo/snapshot.h"

namespace ilmarinen::node {

inline constexpr std::string_view settings_prefix = "ILMARINEN";
// Read when no file is named and it exists.
inline constexpr const char* default_config = "/etc/ilmarinen/config.yaml";

struct HttpsSettings {
  dannan::supervise::ListenerSettings listener;
  std::vector<dannan::listen::Prefix> trusted_proxies;
  // (fall + 1) x inter of HAProxy's health check: see https.drain_grace_ms.
  std::chrono::milliseconds drain_grace{15000};
};

inline constexpr uint16_t https_default_port = 443;

struct NodeSettings {
  std::filesystem::path spool;
  size_t blocking_threads = 4;
  uint32_t init_shards = repo::default_shards;
  std::string init_admin = "admin";
  HttpsSettings https;
  std::chrono::milliseconds gate_backoff_most{30000};
  std::chrono::milliseconds await_retry_first{1000};
  std::chrono::milliseconds await_retry_longest{60000};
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

// Ilmarinen's settings, checked.
NodeSettings node_settings(const dannan::config::Settings& settings, const dannan::NodeConfig& node);

// The node's Dagda store, as the header says.
dagda::NodeOptions store_options(const dannan::config::Settings& settings, const dannan::NodeConfig& node);

// The least extent a node may run with. An LFS object past
// lfs_pieces_max pieces is named by a manifest, which holds
// lfs_pieces_max name pieces of E / 32 names each: 256 * E^2 bytes, the
// setting's bound of 64 GiB at 16 KiB.
inline constexpr uint64_t lfs_extent_least = 16 << 10;

// The pack store's options on this node: its pieces cut at the store's
// extent size (design 4.1). An extent under lfs_extent_least is refused,
// naming it and the longest object, rather than let an object the
// setting allows be refused at its upload. A silent peer holds an index
// offer for the store's control_call and metadata_call.
repo::PackStoreOptions pack_options(const dagda::NodeOptions& store);

}  // namespace ilmarinen::node
