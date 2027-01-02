//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// ilmarinend's own settings (node/settings.h), read as the node-program helper reads them: the
// store's DATA directory is required, since packs' bytes live there (design 4.1); a pack's pieces
// are cut at the store's extent size; the spool defaults under the node's state; the blocking
// threads and init's shard count are bounded (design 4.2: K from 1, fixed at init). The init
// command's word is taken out of the command line as the helper's reader finds it, never a flag's
// value that happens to spell it. The six cluster settings
// (TODO/2027-01-01-cluster-settings.md, "The node file", red 3) are refused
// in a node's flags or variables, naming the key and its route and never
// the value; their bounds and defaults are the ones the node file had.
// A node whose extent is under 16 KiB is refused at start, naming its
// extent and lfs.max_object_bytes's upper bound (TODO/2027-01-01-cluster-
// settings.md, "The piece cap"): below it, the longest object the setting
// allows would need a name list of more than lfs_pieces_max pieces.
// The example node file the package installs names none of the six, so a
// node started as shipped is not refused.

#include <gtest/gtest.h>

#include <cctype>
#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ilmarinen/directory/cluster_settings.h"
#include "ilmarinen/node/settings.h"
#include "ilmarinen/repo/records.h"

namespace ilmarinen::node {
namespace {

namespace config = dannan::config;

// No variables: the test process's environment never leaks into a read.
class NoEnvironment : public config::Environment {
 public:
  std::optional<std::string> get(const std::string&) const override { return std::nullopt; }
};

const NoEnvironment no_environment;

config::Reader reader() {
  auto out = program_reader(no_environment);
  out.default_path.clear();
  return out;
}

config::Settings read(const std::vector<std::string>& arguments) { return reader().read(arguments); }

dannan::NodeConfig a_node() {
  dannan::NodeConfig node;
  node.state_path = "/var/lib/ilmarinen";
  return node;
}

const std::vector<std::string> keyed{"--cluster-key", std::string(64, 'a')};

std::vector<std::string> with(std::vector<std::string> more) {
  auto out = keyed;
  out.insert(out.end(), more.begin(), more.end());
  return out;
}

// The variables given, and no others.
class SomeEnvironment : public config::Environment {
 public:
  explicit SomeEnvironment(std::map<std::string, std::string> variables) : _variables(std::move(variables)) {}
  std::optional<std::string> get(const std::string& name) const override {
    const auto found = _variables.find(name);
    return found == _variables.end() ? std::nullopt : std::optional<std::string>(found->second);
  }

 private:
  std::map<std::string, std::string> _variables;
};

// The flag and the variable made from a key, by Dannan's docs/config.md rule.
std::string flag_of(std::string_view key) {
  std::string out = "--";
  for (const char c : key) out += (c == '.' || c == '_') ? '-' : c;
  return out;
}

std::string variable_of(std::string_view key) {
  std::string out = "ILMARINEN_";
  for (const char c : key) out += (c == '.' || c == '-') ? '_' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return out;
}

// What node_settings refused, or empty when it took the settings.
std::string refused(const config::Settings& settings) {
  try {
    (void)node_settings(settings, a_node());
  } catch (const config::ConfigError& error) {
    return error.what();
  }
  return "";
}

TEST(NodeSettings, TheStoresDataDirectoryIsRequired) {
  EXPECT_THROW((void)store_options(read(with({})), a_node()), config::ConfigError);
  EXPECT_THROW((void)store_options(read(with({"--storage-data-path", "/srv/data"})), a_node()), config::ConfigError);
  const auto options = store_options(read(with({"--storage-data-path", "/srv/data", "--storage-data-limit", "1000000"})), a_node());
  ASSERT_EQ(options.pool.backends.size(), 1u);
  EXPECT_EQ(options.state, std::filesystem::path("/var/lib/ilmarinen/dagda"));
  EXPECT_TRUE(options.heads);
  ASSERT_TRUE(options.key);
}

TEST(NodeSettings, TheControlObjectsMayHoldWhatTheDataDirectoryMayUnlessSet) {
  const auto options = [](std::vector<std::string> more) {
    more.insert(more.end(), {"--storage-data-path", "/srv/data", "--storage-data-limit", "107374182400"});
    return store_options(read(with(std::move(more))), a_node());
  };
  EXPECT_EQ(options({}).control.limit, uint64_t{107374182400});
  EXPECT_EQ(options({"--storage-control-limit", "8589934592"}).control.limit, uint64_t{8589934592});
  EXPECT_GT(options({}).control.reserve_free, 0u);
  for (const char* bad : {"0", "-1", "big"}) EXPECT_THROW((void)options({"--storage-control-limit", bad}), config::ConfigError) << bad;
}

TEST(NodeSettings, ANodeNeedsItsStateAndTheClusterKey) {
  EXPECT_THROW(require_node(read({}), a_node()), config::ConfigError);
  EXPECT_THROW(require_node(read(keyed), dannan::NodeConfig{}), config::ConfigError);
  EXPECT_NO_THROW(require_node(read(keyed), a_node()));
}

TEST(NodeSettings, PiecesAreCutAtTheStoresExtentSize) {
  dagda::NodeOptions store;
  store.store.extent_size = 4 << 20;
  EXPECT_EQ(pack_options(store).piece_bytes, uint64_t{4} << 20);
}

// A push's index offer waits on a peer that never answers for the store's
// control_call and metadata_call on Dagda 0.8.6: the node's own, as set.
TEST(NodeSettings, AnIndexOffersSilentPeerIsTheStoresControlAndMetadataCalls) {
  dagda::NodeOptions store;
  store.store.control_call = std::chrono::seconds(7);
  store.store.metadata_call = std::chrono::seconds(11);
  EXPECT_EQ(pack_options(store).silent_peer, std::chrono::seconds(18));
}

TEST(NodeSettings, AnExtentUnder16KiBIsRefusedNamingItAndTheLongestObject) {
  dagda::NodeOptions store;
  store.store.extent_size = 16 << 10;
  EXPECT_EQ(pack_options(store).piece_bytes, uint64_t{16} << 10);
  store.store.extent_size = (16 << 10) - 1;
  try {
    (void)pack_options(store);
    ADD_FAILURE() << "an extent of 16383 bytes was taken";
  } catch (const config::ConfigError& error) {
    const std::string what = error.what();
    EXPECT_NE(what.find("16383"), std::string::npos) << what;
    EXPECT_NE(what.find(std::to_string(repo::lfs_length_max)), std::string::npos) << what;
  }
}

TEST(NodeSettings, TheSpoolDefaultsUnderTheNodesState) {
  EXPECT_EQ(node_settings(read({}), a_node()).spool, std::filesystem::path("/var/lib/ilmarinen/ilmarinen/spool"));
  EXPECT_EQ(node_settings(read({"--storage-spool-path", "/srv/spool"}), a_node()).spool, std::filesystem::path("/srv/spool"));
}

TEST(NodeSettings, TheBlockingThreadsAndInitsShardCountAreBounded) {
  const auto defaults = node_settings(read({}), a_node());
  EXPECT_EQ(defaults.blocking_threads, 4u);
  EXPECT_EQ(defaults.init_shards, repo::default_shards);
  EXPECT_EQ(node_settings(read({"--init-shards", "1"}), a_node()).init_shards, 1u);
  EXPECT_EQ(node_settings(read({"--init-shards", "1024"}), a_node()).init_shards, 1024u);
  for (const char* bad : {"0", "1025", "many"}) EXPECT_THROW((void)node_settings(read({"--init-shards", bad}), a_node()), config::ConfigError) << bad;
  for (const char* bad : {"0", "65"}) EXPECT_THROW((void)node_settings(read({"--storage-blocking-threads", bad}), a_node()), config::ConfigError) << bad;
}

TEST(NodeSettings, InitsAdministratorIsANameAndThePublicUrlIsAnHttpsOrigin) {
  const auto defaults = node_settings(read({}), a_node());
  EXPECT_EQ(defaults.init_admin, "admin");
  EXPECT_EQ(node_settings(read({"--init-admin", "root"}), a_node()).init_admin, "root");
  for (const char* bad : {"-root", "ro ot", ""}) EXPECT_THROW((void)node_settings(read({"--init-admin", bad}), a_node()), config::ConfigError) << bad;

  EXPECT_FALSE(directory::ClusterValues{}.public_url);
  EXPECT_NE(refused(read({"--https-public-url", "https://git.example.org"})), "");
  for (const char* good : {"https://git.example.org:8443", "https://[2001:db8::1]", "https://[2001:db8::1]:443", "https://localhost"})
    EXPECT_TRUE(directory::valid_public_url(good)) << good;
  for (const char* bad : {"http://git.example.org", "https://", "https://git.example.org/", "https://git.example.org/x", "https://git.example.org:0",
                          "https://git.example.org:65536", "https://git.example.org:", "https://user@git.example.org", "https://[]", "git.example.org"})
    EXPECT_FALSE(directory::valid_public_url(bad)) << bad;
}

// Each bound keeps the node file's numbers, now the cluster's.
void expect_cluster_bounds(std::string_view key, uint64_t least, uint64_t most, uint64_t fallback) {
  const auto* spec = directory::find_setting(key);
  ASSERT_NE(spec, nullptr) << key;
  EXPECT_EQ(spec->least, least) << key;
  EXPECT_EQ(spec->most, most) << key;
  EXPECT_EQ(spec->number_default, fallback) << key;
  EXPECT_NE(refused(read({flag_of(key), std::to_string(least)})), "") << key << " taken from a node's flags";
}

TEST(NodeSettings, TheBoundOnRefPrefixesIsGitsUnlessSet) {
  EXPECT_EQ(directory::ClusterValues{}.ls_refs_max_prefixes, 65536u);
  expect_cluster_bounds("ls_refs.max_prefixes", 1, 1048576, 65536);
}

TEST(NodeSettings, AnLfsObjectsLengthIsBounded) {
  EXPECT_EQ(directory::ClusterValues{}.lfs_max_object_bytes, uint64_t{2} << 30);
  expect_cluster_bounds("lfs.max_object_bytes", 1, uint64_t{1} << 36, uint64_t{2} << 30);
}

TEST(NodeSettings, TheGatesBackOffIsBounded) {
  EXPECT_EQ(node_settings(read({}), a_node()).gate_backoff_most, std::chrono::milliseconds(30000));
  EXPECT_EQ(node_settings(read({"--gate-backoff-most-ms", "1000"}), a_node()).gate_backoff_most, std::chrono::milliseconds(1000));
  EXPECT_EQ(node_settings(read({"--gate-backoff-most-ms", "3600000"}), a_node()).gate_backoff_most, std::chrono::milliseconds(3600000));
  for (const char* bad : {"999", "3600001", "-1", "soon"})
    EXPECT_THROW((void)node_settings(read({"--gate-backoff-most-ms", bad}), a_node()), config::ConfigError) << bad;
}

TEST(NodeSettings, TheShardCountsRetryIsBounded) {
  const auto defaults = node_settings(read({}), a_node());
  EXPECT_EQ(defaults.await_retry_first, std::chrono::milliseconds(1000));
  EXPECT_EQ(defaults.await_retry_longest, std::chrono::milliseconds(60000));
  const auto set = node_settings(read({"--await-retry-first-ms", "1", "--await-retry-longest-ms", "3600000"}), a_node());
  EXPECT_EQ(set.await_retry_first, std::chrono::milliseconds(1));
  EXPECT_EQ(set.await_retry_longest, std::chrono::milliseconds(3600000));
  for (const char* bad : {"0", "3600001", "-1", "soon"})
    EXPECT_THROW((void)node_settings(read({"--await-retry-first-ms", bad}), a_node()), config::ConfigError) << bad;
  for (const char* bad : {"999", "3600001", "soon"})
    EXPECT_THROW((void)node_settings(read({"--await-retry-longest-ms", bad}), a_node()), config::ConfigError) << bad;
  EXPECT_THROW((void)node_settings(read({"--await-retry-first-ms", "5000", "--await-retry-longest-ms", "4999"}), a_node()), config::ConfigError);
}

TEST(NodeSettings, HowFarTheIndexesMayFallBehindIsBounded) {
  EXPECT_EQ(directory::ClusterValues{}.max_unnamed_packs, 16u);
  EXPECT_EQ(directory::ClusterValues{}.growth_divisor, 4u);
  expect_cluster_bounds("maintenance.index.max_unnamed_packs", 0, 1048576, 16);
  expect_cluster_bounds("maintenance.index.growth_divisor", 0, 1048576, 4);
}

TEST(NodeSettings, AClusterSettingInANodesFlagsOrVariablesIsRefusedNamingItsRoute) {
  EXPECT_EQ(refused(read({})), "");
  for (const auto& spec : directory::cluster_settings) {
    const std::string value = spec.form == directory::SettingForm::text ? "https://git.example.org" : std::to_string(spec.least + 7);
    const std::string route = "a cluster setting: PUT /api/v1/settings/" + std::string(spec.name);
    const SomeEnvironment environment({{variable_of(spec.name), value}});
    auto from_variables = program_reader(environment);
    from_variables.default_path.clear();
    for (const auto& why : {refused(read({flag_of(spec.name), value})), refused(from_variables.read({}))}) {
      EXPECT_NE(why.find(std::string(spec.name)), std::string::npos) << spec.name << ": " << why;
      EXPECT_NE(why.find(route), std::string::npos) << spec.name << ": " << why;
      EXPECT_EQ(why.find(value), std::string::npos) << spec.name << " told its value: " << why;
    }
  }
}

TEST(NodeSettings, TheExampleNodeFileNamesNoClusterSetting) {
  std::string why;
  try {
    why = refused(read({"--config", ILMARINEN_SOURCE_DIR "/config/config.yaml"}));
  } catch (const config::ConfigError& error) {
    why = error.what();
  }
  EXPECT_EQ(why.find("a cluster setting"), std::string::npos) << why;
}

TEST(NodeSettings, TheDrainGraceIsTheLoadBalancersCheckAndEndsBeforeTheDrain) {
  // The default is (fall + 1) x inter of HAProxy's check, (2 + 1) x 5 s, under
  // Dannan's node.drain_ms default of 30 s.
  EXPECT_EQ(node_settings(read({}), a_node()).https.drain_grace, std::chrono::milliseconds(15000));
  EXPECT_EQ(node_settings(read({"--https-drain-grace-ms", "0"}), a_node()).https.drain_grace, std::chrono::milliseconds(0));
  EXPECT_EQ(node_settings(read({"--https-drain-grace-ms", "40000", "--node-drain-ms", "60000"}), a_node()).https.drain_grace, std::chrono::milliseconds(40000));
  for (const char* bad : {"30000", "600001", "-1", "soon"})
    EXPECT_THROW((void)node_settings(read({"--https-drain-grace-ms", bad}), a_node()), config::ConfigError) << bad;
  EXPECT_THROW((void)node_settings(read({"--https-drain-grace-ms", "20000", "--node-drain-ms", "20000"}), a_node()), config::ConfigError);
}

TEST(NodeSettings, TheCommandWordIsTakenOutAsTheReaderFindsIt) {
  const auto r = reader();
  EXPECT_EQ(arguments_without(r, {"init", "--init-shards", "4"}, "init"), (std::vector<std::string>{"--init-shards", "4"}));
  EXPECT_EQ(arguments_without(r, {"--init-shards", "4", "init"}, "init"), (std::vector<std::string>{"--init-shards", "4"}));
  // A flag's value spelled as the word is kept; the word after it goes.
  EXPECT_EQ(arguments_without(r, {"--storage-spool-path", "init", "init"}, "init"), (std::vector<std::string>{"--storage-spool-path", "init"}));
  EXPECT_EQ(arguments_without(r, {"--storage-spool-path", "init"}, "init"), std::nullopt);
  EXPECT_EQ(arguments_without(r, {}, "init"), std::nullopt);
}

}  // namespace
}  // namespace ilmarinen::node
