//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The HTTPS listener's TLS lists and ilm's (http/tls.h), by handshakes over loopback with the ECDSA
// certificate a public authority issues. The post-quantum design of 2026-12-06: the hybrid first, a
// classical key exchange a named relaxation that WARNs at each use and can be refused, so that git
// clients without the hybrid are served and none that has it is let off.

#include <gtest/gtest.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "dannan/contract/time_source.h"
#include "dannan/listen/certificates.h"
#include "dannan/listen/connector.h"
#include "dannan/listen/listener.h"
#include "dannan/listen/stream.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/temp_dir.h"
#include "ilmarinen/http/tls.h"

namespace ilmarinen::http {
namespace {

using dannan::status::LogLevel;
using dannan::test::RecordingSink;

constexpr const char* hybrid = "X25519MLKEM768";
constexpr const char* all_signatures = "mldsa65:ECDSA+SHA256";

// A P-256 certificate of its own signing for 127.0.0.1, and its key, as PEM files.
class EcdsaCertificate {
 public:
  EcdsaCertificate() {
    const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "P-256"), EVP_PKEY_free);
    const std::unique_ptr<X509, decltype(&X509_free)> made(X509_new(), X509_free);
    if (!key || !made) throw std::runtime_error("cannot make a certificate");
    X509_set_version(made.get(), 2);
    ASN1_INTEGER_set(X509_get_serialNumber(made.get()), 1);
    X509_gmtime_adj(X509_getm_notBefore(made.get()), -60);
    X509_gmtime_adj(X509_getm_notAfter(made.get()), 3600);
    X509_NAME_add_entry_by_txt(X509_get_subject_name(made.get()), "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("forge"), -1, -1, 0);
    X509_set_issuer_name(made.get(), X509_get_subject_name(made.get()));
    X509_set_pubkey(made.get(), key.get());
    X509V3_CTX context;
    X509V3_set_ctx_nodb(&context);
    X509V3_set_ctx(&context, made.get(), made.get(), nullptr, nullptr, 0);
    for (const auto& [nid, value] : {std::pair{NID_basic_constraints, "critical,CA:TRUE"}, std::pair{NID_subject_alt_name, "IP:127.0.0.1"}}) {
      const std::unique_ptr<X509_EXTENSION, decltype(&X509_EXTENSION_free)> extension(X509V3_EXT_conf_nid(nullptr, &context, nid, value), X509_EXTENSION_free);
      if (!extension || X509_add_ext(made.get(), extension.get(), -1) != 1) throw std::runtime_error("cannot extend a certificate");
    }
    if (X509_sign(made.get(), key.get(), EVP_sha256()) == 0) throw std::runtime_error("cannot sign a certificate");
    write(chain(), [&](std::FILE* file) { return PEM_write_X509(file, made.get()); });
    write(this->key(), [&](std::FILE* file) { return PEM_write_PrivateKey(file, key.get(), nullptr, nullptr, 0, nullptr, nullptr); });
  }

  std::filesystem::path chain() const { return _directory.path() / "chain.pem"; }
  std::filesystem::path key() const { return _directory.path() / "key.pem"; }

 private:
  struct Close {
    void operator()(std::FILE* file) const { std::fclose(file); }
  };

  template <class Write>
  static void write(const std::filesystem::path& path, Write&& put) {
    const std::unique_ptr<std::FILE, Close> file(std::fopen(path.c_str(), "wb"));
    if (!file || put(file.get()) != 1) throw std::runtime_error("cannot write " + path.string());
  }

  dannan::test::TempDir _directory;
};

struct HttpTls : testing::Test {
  struct Met {
    std::shared_ptr<dannan::listen::Stream> stream;
    std::string why;
    // As OpenSSL names it.
    std::string group;
  };

  dannan::listen::TlsTuning serving(bool refuse_key_exchange = false, bool refuse_certificate = false) {
    return server_tuning({key_exchange_relaxation, key_exchange_allows, refuse_key_exchange}, {certificate_relaxation, certificate_allows, refuse_certificate},
                         {server_log, "tls"});
  }

  void listen(dannan::listen::TlsTuning tuning) {
    dannan::listen::ListenerConfig config;
    config.name = "https";
    config.host = "127.0.0.1";
    config.certificates = std::make_shared<dannan::listen::Certificates>(
        dannan::listen::CertificatePaths{.chain = certificate.chain(), .key = certificate.key(), .client_ca = {}});
    config.tls.tuning = std::move(tuning);
    listener.emplace(context, std::move(config), &time);
    listener->start(context.get_executor(), [this](std::shared_ptr<dannan::listen::Stream> stream) { served.push_back(std::move(stream)); });
  }

  // A client of others' making, which offers `groups`, a share for the first of them alone.
  static dannan::listen::TlsTuning offering(const std::string& groups) {
    dannan::listen::TlsTuning out;
    out.groups = groups;
    out.signature_algorithms = all_signatures;
    out.classical.logger.emplace(std::make_shared<RecordingSink>(), "client");
    out.classical.groups = dannan::crypto::Relaxation{"test.groups", "a classical group", false};
    out.classical.peer = dannan::crypto::Relaxation{"test.peer", "an ECDSA certificate", false};
    return out;
  }

  static dannan::listen::ConnectorConfig named_client() {
    dannan::listen::ConnectorConfig out;
    out.name = "client";
    return out;
  }

  Met meet(dannan::listen::TlsTuning tuning) {
    dannan::listen::ClientTls tls;
    tls.trust = std::make_shared<const dannan::listen::ClientTrust>(certificate.chain());
    tls.tuning = std::move(tuning);
    std::optional<Met> met;
    connector.connect(context.get_executor(), "127.0.0.1", listener->port(), std::move(tls), std::chrono::seconds(10),
                      [&met](std::shared_ptr<dannan::listen::Stream> stream, std::string why) {
                        auto group = stream ? stream->group() : std::string();
                        met.emplace(Met{std::move(stream), std::move(why), std::move(group)});
                      });
    while (!met && context.run_one() != 0) {
    }
    if (!met) throw std::logic_error("the connector ended without an answer");
    return std::move(*met);
  }

  void TearDown() override {
    if (!listener) return;
    // From the context's own thread: from outside it, stopping waits for a
    // context that nothing runs.
    size_t left = 2;
    const auto one_less = [&left] { --left; };
    context.restart();
    boost::asio::post(context, [this, one_less] {
      listener->stop_accepting();
      listener->close_all(context.get_executor(), one_less);
      connector.close_all(context.get_executor(), one_less);
    });
    while (left != 0 && context.run_one() != 0) {
    }
    EXPECT_EQ(left, 0u) << "a connection did not close";
    context.stop();
  }

  const EcdsaCertificate certificate;
  const dannan::contract::SteadyTimeSource time;
  std::shared_ptr<RecordingSink> server_log = std::make_shared<RecordingSink>();
  boost::asio::io_context context;
  std::vector<std::shared_ptr<dannan::listen::Stream>> served;
  std::optional<dannan::listen::StreamListener> listener;
  dannan::listen::StreamConnector connector{context.get_executor(), named_client(), &time};
};

// Debian 13's git, Apple's and GitHub's runners have no hybrid.
TEST_F(HttpTls, AClientWithoutTheHybridIsServedAndNamedInTheLog) {
  listen(serving());
  const std::vector<std::pair<std::string, std::string>> groups{{"X25519", "x25519"}, {"P-256", "secp256r1"}, {"P-384", "secp384r1"}};
  for (const auto& [offered, named] : groups) {
    const auto met = meet(offering(offered));
    ASSERT_TRUE(met.stream) << offered << ": " << met.why;
    EXPECT_EQ(met.group, named);
    // In TLS 1.3 the client's handshake ends first; the server names the group as its own ends.
    const auto before = served.size();
    while (served.size() == before && server_log->count(LogLevel::warn, named) == 0 && context.run_one() != 0) {
    }
    EXPECT_GE(server_log->count(LogLevel::warn, named), 1u) << server_log->text();
  }
}

// With the groups in one tier the server would take the share it was sent.
TEST_F(HttpTls, AClientThatHasTheHybridIsAskedForItWhateverItOpenedWith) {
  listen(serving());
  for (const char* offered : {"X25519MLKEM768:X25519", "X25519:X25519MLKEM768", "P-256:X25519:X25519MLKEM768"}) {
    const auto met = meet(offering(offered));
    ASSERT_TRUE(met.stream) << offered << ": " << met.why;
    EXPECT_EQ(met.group, hybrid) << offered;
  }
}

TEST_F(HttpTls, AClassicalKeyExchangeRefusedLeavesTheHybridServed) {
  listen(serving(true));
  EXPECT_FALSE(meet(offering("X25519")).stream);
  const auto met = meet(offering("X25519:X25519MLKEM768"));
  ASSERT_TRUE(met.stream) << met.why;
  EXPECT_EQ(met.group, hybrid);
}

// This listener has no other certificate, so it says so rather than serve it.
TEST_F(HttpTls, AClassicalCertificateRefusedStopsTheListener) {
  try {
    listen(serving(false, true));
    ADD_FAILURE() << "the listener started";
  } catch (const std::runtime_error& refused) {
    EXPECT_NE(std::string(refused.what()).find(certificate_relaxation), std::string::npos) << refused.what();
  }
}

TEST_F(HttpTls, IlmMeetsTheForgeOverTheHybrid) {
  listen(serving());
  const auto met = meet(client_tuning({std::make_shared<RecordingSink>(), "ilm"}));
  ASSERT_TRUE(met.stream) << met.why;
  EXPECT_EQ(met.group, hybrid);
}

// A proxy before the forge may end TLS with an OpenSSL that has no hybrid.
TEST_F(HttpTls, IlmMeetsAForgeWithoutTheHybrid) {
  auto old = offering("X25519");
  old.classical.certificate = dannan::crypto::Relaxation{"test.certificate", "an ECDSA certificate", false};
  listen(std::move(old));
  const auto met = meet(client_tuning({std::make_shared<RecordingSink>(), "ilm"}));
  ASSERT_TRUE(met.stream) << met.why;
  EXPECT_EQ(met.group, "x25519");
}

}  // namespace
}  // namespace ilmarinen::http
