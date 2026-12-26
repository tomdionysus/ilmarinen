//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// The REST API (design, section 7), its first part (Tom, 2026-12-01): what a
// cluster's first accounts are made with, on the same listener, router,
// authentication and access decision as smart HTTP.
//
//   GET    /api/v1/openapi.json                  the API's OpenAPI 3.1 document
//   POST   /api/v1/users                         make a user (administrators)
//   GET    /api/v1/users/{id}                    a user (itself, administrators)
//   POST   /api/v1/users/{id}/tokens             make a token, its text shown once (administrators)
//   DELETE /api/v1/users/{id}/tokens/{token}     revoke a token (its user, administrators)
//   POST   /api/v1/repos                         make a repository (its owner, administrators)
//   GET    /api/v1/repos/{id}                    a repository (whoever may read it)
//   GET    /api/v1/repos/{id}/copies             its stored objects' copy counts (administrators)
//
// Who asks is a personal access token, as a Bearer token (or HTTP Basic, as
// git sends it; auth/authenticate.h). Administering takes a token scoped
// `admin` of a user who is an administrator, as the one `ilmarinend init`
// prints; making a repository for oneself, or for an organisation one owns,
// takes `repo:write`. Anonymous is told 401 with a Bearer challenge; a user
// is told 404 for what it may not see, as smart HTTP tells it, and 403 for
// what it sees but may not do.
//
// Every body is JSON (api/model.h) and every error {"error": {"code",
// "message"}}; a request body must say it is application/json. A repository
// is founded in its shard space before the directory
// names it, so a name never points at a repository that is not there; a
// directory write that then fails leaves a shard entry no name reaches. Until
// the shard spaces are open, making a repository answers 503.
//
// Thread-safe. Every handler continues on a strand of its own made from
// `executor`; it waits only on the request's body and on the directory's and
// the shard spaces' calls. Each limit of ApiOptions is over a whole stretch
// of a request, however many calls it makes, each given what is left; their
// sum bounds the request (service.cpp, `route`; docs/api.md).

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/http/server.h"
#include "dannan/status/log.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/repo/copy_census.h"
#include "ilmarinen/repo/repositories.h"

namespace ilmarinen::api {

struct ApiOptions {
  // Signing in and every read before the body, together; the reads after it.
  std::chrono::milliseconds lookup{20000};
  // The whole of a request's body, from the first wait for it (408).
  std::chrono::milliseconds body{30000};
  // A handler's writes, the directory's and a shard's, and what is read after
  // them, together.
  std::chrono::milliseconds write{60000};
  // A repository's copy census, whole.
  std::chrono::milliseconds census{60000};
  // Sending the answer.
  std::chrono::milliseconds answer{30000};
  // https.public_url: clone URLs; none gives none.
  std::optional<std::string> public_url;
  // What a 503 tells the client to wait.
  std::chrono::seconds retry_after{1};
};

// The OpenAPI document, as written in the repository (api/openapi.json).
std::string_view openapi_document();

class ApiService : public std::enable_shared_from_this<ApiService> {
 public:
  // `wall` stamps what is made and is what a token's expiry is compared with.
  static std::shared_ptr<ApiService> make(std::shared_ptr<const directory::Directory> directory, boost::asio::any_io_executor executor, ApiOptions options,
                                          dannan::status::ScopedLogger log, const dannan::contract::WallClock* wall = &dannan::contract::system_wall_clock());

  // The shard spaces, once open, and the copy census over them.
  void serve_repositories(std::shared_ptr<const repo::Repositories> repositories, std::shared_ptr<const repo::CopyCensus> census);
  // Adds the API's routes to `router`.
  void route(dannan::http::Router& router);

  struct Call;

  ApiService(std::shared_ptr<const directory::Directory> directory, boost::asio::any_io_executor executor, ApiOptions options, dannan::status::ScopedLogger log,
             const dannan::contract::WallClock* wall);

 private:
  friend struct Call;
  std::shared_ptr<const repo::Repositories> repositories() const;
  std::shared_ptr<const repo::CopyCensus> census() const;
  int64_t now_ns() const;

  const std::shared_ptr<const directory::Directory> _directory;
  const boost::asio::any_io_executor _executor;
  const ApiOptions _options;
  const dannan::status::ScopedLogger _log;
  const dannan::contract::WallClock* const _wall;
  mutable dannan::contract::Mutex _mutex;
  std::shared_ptr<const repo::Repositories> _repositories DANNAN_GUARDED_BY(_mutex);
  std::shared_ptr<const repo::CopyCensus> _census DANNAN_GUARDED_BY(_mutex);
};

}  // namespace ilmarinen::api
