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
// value that happens to spell it.

#include <gtest/gtest.h>

#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dannan/crypto/algorithm.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/encoding/base.h"
#include "dannan/storage/file_system.h"
#include "dannan/test/fixtures/temp_dir.h"
#include "ilmarinen/node/settings.h"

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

TEST(NodeSettings, TheStoresDataDirectoryIsRequired) {
  EXPECT_THROW((void)store_options(read(with({})), a_node()), config::ConfigError);
  EXPECT_THROW((void)store_options(read(with({"--storage-data-path", "/srv/data"})), a_node()), config::ConfigError);
  const auto options = store_options(read(with({"--storage-data-path", "/srv/data", "--storage-data-limit", "1000000"})), a_node());
  ASSERT_EQ(options.pool.backends.size(), 1u);
  EXPECT_EQ(options.state, std::filesystem::path("/var/lib/ilmarinen/dagda"));
  EXPECT_TRUE(options.heads);
}

// The answer is the one Dannan and Dagda pin for version 1 of this file: another
// key, version 2's included, opens nothing a store holds.
TEST(NodeSettings, TheStoresKeyIsTheClusterKeyFilesVersionOne) {
  dannan::test::TempDir directory;
  const auto path = directory.path() / "cluster.key";
  std::ofstream(path, std::ios::binary) << "known answer secret\n";
  dannan::storage::PosixFileSystem files;
  const dannan::crypto::openssl::EvpHash sha256(dannan::crypto::algorithm::sha256);
  const auto hkdf = std::make_shared<const dannan::crypto::openssl::EvpHkdf>(dannan::crypto::algorithm::sha256);
  EXPECT_THROW((void)storage_key(read({}), files, sha256, hkdf), config::ConfigError);
  const auto key = storage_key(read({"--cluster-key", path.string()}), files, sha256, hkdf);
  ASSERT_TRUE(key);
  EXPECT_EQ(dannan::encoding::hex(key->bytes()), "57632772427dd7afc4b4523f54d127611d6f3bc1d1611897957ef88d23c1cb21");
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
  EXPECT_FALSE(defaults.https.public_url);
  EXPECT_EQ(node_settings(read({"--init-admin", "root"}), a_node()).init_admin, "root");
  for (const char* bad : {"-root", "ro ot", ""}) EXPECT_THROW((void)node_settings(read({"--init-admin", bad}), a_node()), config::ConfigError) << bad;

  EXPECT_EQ(node_settings(read({"--https-public-url", "https://git.example.org"}), a_node()).https.public_url, "https://git.example.org");
  for (const char* good : {"https://git.example.org:8443", "https://[2001:db8::1]", "https://[2001:db8::1]:443", "https://localhost"})
    EXPECT_TRUE(valid_public_url(good)) << good;
  for (const char* bad : {"http://git.example.org", "https://", "https://git.example.org/", "https://git.example.org/x", "https://git.example.org:0",
                          "https://git.example.org:65536", "https://git.example.org:", "https://user@git.example.org", "https://[]", "git.example.org"})
    EXPECT_FALSE(valid_public_url(bad)) << bad;
  EXPECT_THROW((void)node_settings(read({"--https-public-url", "http://git.example.org"}), a_node()), config::ConfigError);
}

TEST(NodeSettings, ClassicalTlsIsTakenUnlessRefusedByName) {
  const auto defaults = node_settings(read({}), a_node()).https;
  EXPECT_FALSE(defaults.key_exchange.refuse);
  EXPECT_FALSE(defaults.certificate.refuse);
  const auto strict = node_settings(read({"--tls-relaxations-https-key-exchange-refuse"}), a_node()).https;
  EXPECT_TRUE(strict.key_exchange.refuse);
  EXPECT_FALSE(strict.certificate.refuse);
  EXPECT_TRUE(node_settings(read({"--tls-relaxations-https-certificate-refuse"}), a_node()).https.certificate.refuse);
}

TEST(NodeSettings, TheBoundOnRefPrefixesIsGitsUnlessSet) {
  EXPECT_EQ(node_settings(read({}), a_node()).ls_refs_max_prefixes, 65536u);
  EXPECT_EQ(node_settings(read({"--ls-refs-max-prefixes", "1"}), a_node()).ls_refs_max_prefixes, 1u);
  EXPECT_EQ(node_settings(read({"--ls-refs-max-prefixes", "1048576"}), a_node()).ls_refs_max_prefixes, 1048576u);
  for (const char* bad : {"0", "1048577", "many"})
    EXPECT_THROW((void)node_settings(read({"--ls-refs-max-prefixes", bad}), a_node()), config::ConfigError) << bad;
}

TEST(NodeSettings, AnLfsObjectsLengthIsBounded) {
  EXPECT_EQ(node_settings(read({}), a_node()).lfs_max_object_bytes, uint64_t{2} << 30);
  EXPECT_EQ(node_settings(read({"--lfs-max-object-bytes", "1"}), a_node()).lfs_max_object_bytes, 1u);
  EXPECT_EQ(node_settings(read({"--lfs-max-object-bytes", "68719476736"}), a_node()).lfs_max_object_bytes, uint64_t{1} << 36);
  for (const char* bad : {"0", "68719476737", "big"})
    EXPECT_THROW((void)node_settings(read({"--lfs-max-object-bytes", bad}), a_node()), config::ConfigError) << bad;
}

TEST(NodeSettings, TheGatesBackOffIsBounded) {
  EXPECT_EQ(node_settings(read({}), a_node()).gate_backoff_most, std::chrono::milliseconds(30000));
  EXPECT_EQ(node_settings(read({"--gate-backoff-most-ms", "1000"}), a_node()).gate_backoff_most, std::chrono::milliseconds(1000));
  EXPECT_EQ(node_settings(read({"--gate-backoff-most-ms", "3600000"}), a_node()).gate_backoff_most, std::chrono::milliseconds(3600000));
  for (const char* bad : {"999", "3600001", "-1", "soon"})
    EXPECT_THROW((void)node_settings(read({"--gate-backoff-most-ms", bad}), a_node()), config::ConfigError) << bad;
}

TEST(NodeSettings, TheConsolesOriginsArePlainHttpsOriginsAndNoneByDefault) {
  EXPECT_TRUE(node_settings(read({}), a_node()).admin.cors_origins.empty());
  EXPECT_EQ(node_settings(read({"--admin-cors-origins", "https://admin.example.org", "--admin-cors-origins", "https://[2001:db8::1]:8443"}), a_node())
                .admin.cors_origins,
            (std::vector<std::string>{"https://admin.example.org", "https://[2001:db8::1]:8443"}));
  // Each could never equal what a browser sends, or would answer everyone.
  for (const char* bad :
       {"*", "null", "http://admin.example.org", "https://admin.example.org/", "https://Admin.example.org", "https://admin.example.org:443"}) {
    try {
      (void)node_settings(read({"--admin-cors-origins", bad}), a_node());
      ADD_FAILURE() << "taken: " << bad;
    } catch (const config::ConfigError& refused) {
      EXPECT_NE(std::string(refused.what()).find("admin.cors_origins"), std::string::npos) << refused.what();
    }
  }
}

TEST(NodeSettings, ThePluginAndLughAreNoneUnlessSet) {
  const auto defaults = node_settings(read({}), a_node());
  EXPECT_FALSE(defaults.admin.plugin);
  EXPECT_TRUE(defaults.lugh.issuers.empty());
  EXPECT_FALSE(defaults.lugh.ca);
  const auto set = node_settings(read({"--admin-plugin-path", "/usr/share/ilmarinen/plugin", "--lugh-issuers", "https://lugh.example.org", "--lugh-issuers",
                                       "https://sso.example.net/lugh", "--lugh-ca", "/etc/ilmarinen/lugh-ca.pem"}),
                                 a_node());
  EXPECT_EQ(set.admin.plugin, std::filesystem::path("/usr/share/ilmarinen/plugin"));
  EXPECT_EQ(set.lugh.issuers, (std::vector<std::string>{"https://lugh.example.org", "https://sso.example.net/lugh"}));
  EXPECT_EQ(set.lugh.ca, std::filesystem::path("/etc/ilmarinen/lugh-ca.pem"));
}

TEST(NodeSettings, ALughsClassicalTlsIsTakenUnlessRefusedByName) {
  const auto defaults = node_settings(read({}), a_node());
  EXPECT_FALSE(defaults.lugh.key_exchange.refuse);
  EXPECT_FALSE(defaults.lugh.certificate.refuse);
  EXPECT_EQ(defaults.lugh.key_exchange.name, "lugh.key_exchange");
  EXPECT_EQ(defaults.lugh.certificate.name, "lugh.certificate");
  const auto exchange = node_settings(read({"--tls-relaxations-lugh-key-exchange-refuse"}), a_node());
  EXPECT_TRUE(exchange.lugh.key_exchange.refuse);
  EXPECT_FALSE(exchange.lugh.certificate.refuse);
  // The listener's own are other settings.
  EXPECT_FALSE(exchange.https.key_exchange.refuse);
  const auto certificate = node_settings(read({"--tls-relaxations-lugh-certificate-refuse"}), a_node());
  EXPECT_TRUE(certificate.lugh.certificate.refuse);
  EXPECT_FALSE(certificate.lugh.key_exchange.refuse);
  EXPECT_FALSE(certificate.https.certificate.refuse);
}

TEST(NodeSettings, AnIssuerNotReachedOverTlsIsRefusedByName) {
  for (const char* bad : {"http://lugh.example.org", "lugh.example.org", "https://"}) {
    try {
      (void)node_settings(read({"--lugh-issuers", bad}), a_node());
      ADD_FAILURE() << "taken: " << bad;
    } catch (const config::ConfigError& refused) {
      EXPECT_NE(std::string(refused.what()).find("lugh.issuers"), std::string::npos) << refused.what();
    }
  }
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
