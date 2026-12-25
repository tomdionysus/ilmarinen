//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/admin/token_verifier.h"

#include <cstdint>
#include <utility>

#include "ilmarinen/auth/authenticate.h"

namespace ilmarinen::admin {

using dannan::admin::Verdict;

namespace {

Verdict verdict_of(const auth::Authenticated& found) {
  Verdict out;
  switch (found.result) {
    case auth::Authenticated::Result::user:
      out.kind = Verdict::Kind::resolved;
      out.principal.subject = to_string(found.user->id);
      out.principal.name = found.user->name;
      if (found.administer) out.principal.scopes.emplace_back(scope_administer);
      // A good token's expiry is still to come, so never before the epoch.
      if (found.expires_ns) out.expires_unix_ms = static_cast<uint64_t>(*found.expires_ns / 1'000'000);
      return out;
    case auth::Authenticated::Result::failed:
      out.kind = Verdict::Kind::failed;
      break;
    case auth::Authenticated::Result::anonymous:
    case auth::Authenticated::Result::refused:
      out.kind = Verdict::Kind::unresolved;
      break;
  }
  out.why = found.why;
  return out;
}

}  // namespace

TokenVerifier::TokenVerifier(std::shared_ptr<const directory::Directory> directory, const dannan::contract::WallClock& wall, std::chrono::milliseconds deadline)
    : _directory(std::move(directory)), _wall(wall), _deadline(deadline) {}

void TokenVerifier::verify(std::string credential, boost::asio::any_io_executor executor, std::function<void(Verdict)> done) {
  const auto now_ns = static_cast<int64_t>(_wall.unix_ms()) * 1'000'000;
  auth::authenticate_token(_directory, credential, now_ns, _deadline, std::move(executor),
                           [done = std::move(done)](const auth::Authenticated& found) { done(verdict_of(found)); });
}

}  // namespace ilmarinen::admin
