//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Who a caller of the administration API is, by a personal access token: the
// verifier Dannan's admin kit asks (dannan/admin/api.h) for every bearer that
// is not a session of its own sign-on. The token is checked as every other
// request's is (auth/authenticate.h). A token that administers, its scopes
// holding `admin` and its user an administrator, resolves with
// `ilmarinen:admin`, which includes every scope of the service; any other good
// token resolves with none, so the kit answers 403 and not 401.
//
// Contract. Thread-safe. `done` is posted to the caller's executor exactly
// once, never inline, by the deadline; waits on the directory's reads. A
// credential that names nobody is `unresolved`; a read that could not happen is
// `failed` (503), never a refusal. The reason names no value.

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "dannan/admin/api.h"
#include "dannan/contract/time_source.h"
#include "ilmarinen/directory/directory.h"

namespace ilmarinen::admin {

// The kit's scope that includes every other of the service's.
inline constexpr std::string_view scope_administer = "ilmarinen:admin";

class TokenVerifier final : public dannan::admin::Verifier {
 public:
  // `wall` outlives the verifier; a verification under way holds the directory.
  TokenVerifier(std::shared_ptr<const directory::Directory> directory, const dannan::contract::WallClock& wall, std::chrono::milliseconds deadline);

  void verify(std::string credential, boost::asio::any_io_executor executor, std::function<void(dannan::admin::Verdict)> done) override;

 private:
  const std::shared_ptr<const directory::Directory> _directory;
  const dannan::contract::WallClock& _wall;
  const std::chrono::milliseconds _deadline;
};

}  // namespace ilmarinen::admin
