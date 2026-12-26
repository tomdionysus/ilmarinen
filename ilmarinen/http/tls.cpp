//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/http/tls.h"

#include <string>
#include <utility>

namespace ilmarinen::http {

namespace {

constexpr const char* hybrid_group = "X25519MLKEM768";
// A '/' ends a tier: a client is asked for a group of the first tier it has
// any of, whatever share it opened with.
constexpr const char* classical_groups = "/X25519:P-256:P-384";
constexpr const char* post_quantum_signature = "mldsa65";
constexpr const char* classical_signatures = ":ECDSA+SHA256:ECDSA+SHA384:ECDSA+SHA512:ed25519";

// The lists with what the two relaxations let in; which end's certificate the
// second is about is the caller's to say.
dannan::listen::TlsTuning lists(const dannan::crypto::Relaxation& key_exchange, const dannan::crypto::Relaxation& certificate,
                                dannan::status::ScopedLogger logger) {
  dannan::listen::TlsTuning out;
  out.groups = hybrid_group;
  if (!key_exchange.refuse) out.groups += classical_groups;
  out.signature_algorithms = post_quantum_signature;
  if (!certificate.refuse) out.signature_algorithms += classical_signatures;
  out.classical.logger.emplace(std::move(logger));
  out.classical.groups = key_exchange;
  return out;
}

}  // namespace

dannan::listen::TlsTuning server_tuning(dannan::crypto::Relaxation key_exchange, dannan::crypto::Relaxation certificate, dannan::status::ScopedLogger logger) {
  auto out = lists(key_exchange, certificate, std::move(logger));
  out.classical.certificate = std::move(certificate);
  return out;
}

dannan::listen::TlsTuning client_tuning(dannan::crypto::Relaxation key_exchange, dannan::crypto::Relaxation certificate, dannan::status::ScopedLogger logger) {
  auto out = lists(key_exchange, certificate, std::move(logger));
  out.classical.peer = std::move(certificate);
  return out;
}

dannan::listen::TlsTuning client_tuning(dannan::status::ScopedLogger logger) {
  return client_tuning({"forge.key_exchange", "a classical key exchange with the forge", false},
                       {"forge.certificate", "the forge's classical certificate", false}, std::move(logger));
}

}  // namespace ilmarinen::http
