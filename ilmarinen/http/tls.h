//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// What the HTTPS listener takes, and what `ilm` and the node's calls to a Lugh
// offer, in a TLS handshake. The
// post-quantum hybrid comes first and by itself: an end that can do it is asked
// for it, even when it opened with a classical share. Below it stand the
// classical groups and the ECDSA and Ed25519 signatures, because most git
// clients in use have no hybrid and no public certificate authority issues an
// ML-DSA certificate. Both are Dannan's Relaxations: the listener's are named
// here, WARN at each use and can be refused by a setting
// (tls.relaxations.https.key_exchange.refuse and
// tls.relaxations.https.certificate.refuse), and so are a Lugh's
// (tls.relaxations.lugh.key_exchange.refuse, tls.relaxations.lugh.certificate.refuse).
// RSA is in neither list.

#include "dannan/crypto/relaxation.h"
#include "dannan/listen/certificates.h"
#include "dannan/status/log.h"

namespace ilmarinen::http {

inline constexpr const char* key_exchange_relaxation = "https.key_exchange";
inline constexpr const char* key_exchange_allows = "a classical key exchange with a client that has no post-quantum one";
inline constexpr const char* certificate_relaxation = "https.certificate";
inline constexpr const char* certificate_allows = "a classical certificate on the HTTPS listener";
inline constexpr const char* lugh_key_exchange_relaxation = "lugh.key_exchange";
inline constexpr const char* lugh_key_exchange_allows = "a classical key exchange with a Lugh that has no post-quantum one";
inline constexpr const char* lugh_certificate_relaxation = "lugh.certificate";
inline constexpr const char* lugh_certificate_allows = "a Lugh's classical certificate";

// The listener's. A relaxation refused takes its part out of the lists, so that
// the listener starts and serves the clients that do without it; a listener
// whose only certificate is classical does not start with that one refused.
dannan::listen::TlsTuning server_tuning(dannan::crypto::Relaxation key_exchange, dannan::crypto::Relaxation certificate, dannan::status::ScopedLogger logger);

// A client's. A relaxation refused takes its part out of the lists, so a server
// that cannot do without it is not connected to.
dannan::listen::TlsTuning client_tuning(dannan::crypto::Relaxation key_exchange, dannan::crypto::Relaxation certificate, dannan::status::ScopedLogger logger);

// `ilm`'s, which takes the forge's own certificate, classical or not.
dannan::listen::TlsTuning client_tuning(dannan::status::ScopedLogger logger);

}  // namespace ilmarinen::http
