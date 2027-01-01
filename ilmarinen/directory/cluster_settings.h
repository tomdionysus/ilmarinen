//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The cluster-wide settings (TODO/2027-01-01-cluster-settings.md): the six
// every node must agree on, so that a fetch served by one node and an LFS
// upload taken by another meet one limit and one URL (stack rule 2: a hosted
// system's configuration lives in Dagda). Each is one register of the
// directory, `settings/<name>`, absent while it holds its default; the rest of
// a node's settings stay in its own file. Each has git's value, or the host's
// own where git has none, as its default, and the bounds the node file held
// it to: no limit is new.
//
// Values, with no state: thread-safe.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "ilmarinen/directory/records.h"

namespace ilmarinen::directory {

// Whether `url` is a public URL as https.public_url takes it: "https://", a
// host of letters, digits, '-' and '.', or a bracketed address, an optional
// port, and nothing after.
bool valid_public_url(std::string_view url) noexcept;

enum class SettingForm : uint8_t { number, text };

// One cluster-wide setting: its name, its form, a number's bounds and
// default (a text's default is none), and what a value must be, as whoever
// sets one is told.
struct SettingSpec {
  std::string_view name;
  SettingForm form = SettingForm::number;
  uint64_t least = 0;
  uint64_t most = 0;
  uint64_t number_default = 0;
  std::string_view bounds;
};

// The most lfs.max_object_bytes may be set to: the longest LFS object a
// repository entry names (repo/records.h).
inline constexpr uint64_t lfs_object_bytes_most = uint64_t{1} << 36;

inline constexpr std::array<SettingSpec, 6> cluster_settings{{
    {"lfs.max_object_bytes", SettingForm::number, 1, lfs_object_bytes_most, uint64_t{2} << 30, "a number of bytes, 1 to 68719476736 (64 GiB)"},
    {"ls_refs.max_prefixes", SettingForm::number, 1, uint64_t{1} << 20, 65536, "a number, 1 to 1048576"},
    {"https.public_url", SettingForm::text, 0, 0, 0, "https://<host>[:<port>], with no path"},
    {"https.idle_ms", SettingForm::number, 1000, 3600000, 120000, "milliseconds, 1000 to 3600000"},
    {"maintenance.index.max_unnamed_packs", SettingForm::number, 0, uint64_t{1} << 20, 16, "a number, 0 to 1048576"},
    {"maintenance.index.growth_divisor", SettingForm::number, 0, uint64_t{1} << 20, 4, "a number, 0 (the objects uncounted) to 1048576"},
}};

// The setting named so; none for a name that is not one.
const SettingSpec* find_setting(std::string_view name) noexcept;

// Why `value` cannot be `spec`'s, naming the setting; empty when it can.
std::string refusal(const SettingSpec& spec, const SettingValue& value);

// What the six are, as a node uses them.
struct ClusterValues {
  uint64_t lfs_max_object_bytes = uint64_t{2} << 30;
  size_t ls_refs_max_prefixes = 65536;
  // None: no clone URL is given, and an LFS action's URL is the request's own host.
  std::optional<std::string> public_url;
  // A git route's no-progress deadline; a load balancer's timeouts must be at least this.
  std::chrono::milliseconds idle{120000};
  size_t max_unnamed_packs = 16;
  uint32_t growth_divisor = 4;
  bool operator==(const ClusterValues&) const = default;
};

// The defaults, each of `set` in its place. Throws std::invalid_argument,
// naming the setting, for a name that is not one or a value it refuses.
ClusterValues values_of(const std::map<std::string, SettingValue>& set);

// The snapshot a node serves by (node/cluster_settings.h's current()), as its
// services are handed it: each request or run reads it once.
using CurrentValues = std::function<std::shared_ptr<const ClusterValues>()>;

// git's values, for a service handed no cluster's settings.
inline CurrentValues default_values() {
  return [] { return std::make_shared<const ClusterValues>(); };
}

}  // namespace ilmarinen::directory
