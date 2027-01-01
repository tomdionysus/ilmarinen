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
//   PATCH  /api/v1/users/{id}                    change it: its names, email, rights, state (administrators)
//   DELETE /api/v1/users/{id}                    delete it, with its tokens and keys, once it owns no repository (administrators)
//   GET    /api/v1/users/{id}/tokens             its tokens, never their text (itself, administrators)
//   POST   /api/v1/users/{id}/tokens             make a token, its text shown once (administrators)
//   DELETE /api/v1/users/{id}/tokens/{token}     revoke a token (its user, administrators)
//   POST   /api/v1/repos                         make a repository (its owner, administrators)
//   GET    /api/v1/repos/{id}                    a repository (whoever may read it)
//   PATCH  /api/v1/repos/{id}                    change it: its name, visibility, description, default branch (those who administer it)
//   DELETE /api/v1/repos/{id}                    delete it (the same)
//   GET    /api/v1/repos/{owner}/{repo}/readme   its README, at its default branch or `ref` (whoever may read it)
//   GET    /api/v1/repos/{id}/copies             its stored objects' copy counts (administrators)
//   GET    /api/v1/node/peers?expect=N           whether this node holds all N peers hold (administrators)
//   GET    /api/v1/node/claims                   the CONTROL objects this node holds no claim on (administrators)
//   POST   /api/v1/node/claims                   those claims made again on every node, then the same (administrators)
//   POST   /api/v1/node/refill                   every object named here fetched to this node's own stores (administrators)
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
// The /node paths are for an operator who restores or upgrades a node. Each
// speaks for the node that answers and names it: asked through a balancer, any
// may answer. A check that finds something wrong is answered 200 with its
// evidence; 503 only until the shard spaces are open.
//
// A request whose work throws ends alone on a fault (http/route_guard.h):
// answered 500 if nothing was answered, logged as an error with its method
// and path, and counted in the `faults` the root hands in. One that finds the
// repository's stored objects damaged is answered 500 too, logged with the
// repository, and counted apart, in the root's `damage`.
//
// Thread-safe. Every handler continues on a strand of its own made from
// `executor`; it waits only on the request's body and on the directory's and
// the shard spaces' calls. Each limit of ApiOptions is over a whole stretch
// of a request, however many calls it makes, each given what is left; their
// sum bounds the request (service.cpp, `route`; docs/api.md).

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/http/server.h"
#include "dannan/status/log.h"
#include "ilmarinen/api/model.h"
#include "ilmarinen/directory/cluster_settings.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/node/figures.h"
#include "ilmarinen/node/peer_check.h"
#include "ilmarinen/repo/control_claims.h"
#include "ilmarinen/repo/copy_census.h"
#include "ilmarinen/repo/maintenance_schedule.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/refill.h"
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
  // A check of this node against its peers, whole.
  std::chrono::milliseconds peers{60000};
  // A walk of the CONTROL claims over every space, whole.
  std::chrono::milliseconds claims{240000};
  // A refill of this node's stores over every space, whole.
  std::chrono::milliseconds refill{240000};
  // Finding a README and reading it, whole, once the repository is loaded.
  std::chrono::milliseconds readme{60000};
  // The most bytes of a README answered with its content, which is held whole
  // in memory and may be asked for by anyone of a public repository. A larger
  // one is answered without it, as GitHub answers past 1 MiB.
  uint64_t readme_content = uint64_t{8} << 20;
  // Sending the answer.
  std::chrono::milliseconds answer{30000};
  // https.public_url: clone URLs; none gives none.
  std::optional<std::string> public_url;
  // The cluster's settings as they now are, read once a request.
  directory::CurrentValues settings = directory::default_values();
  // What a 503 tells the client to wait.
  std::chrono::seconds retry_after{1};
  // Kept until the service has gone, whoever held it last (node/last_holder.h).
  std::shared_ptr<void> held;
};

// What the /node paths ask, over every space this node serves. `time` and what
// the functions use must outlive the service.
struct NodeChecks {
  dannan::identity::NodeId self;
  std::vector<node::NamedSpace> spaces;
  std::shared_ptr<const node::PeerCheck> peers;
  // Reads this node's own state.
  std::function<OwedCopies()> owed;
  std::function<node::Figures()> figures;
  std::function<repo::MaintenanceStanding()> maintenance;
  std::shared_ptr<const repo::ControlClaims> claims;
  std::shared_ptr<const repo::Refill> refill;
  const dannan::contract::TimeSource& time;
};

// The OpenAPI document, as written in the repository (api/openapi.json).
std::string_view openapi_document();

class ApiService : public std::enable_shared_from_this<ApiService> {
 public:
  // `wall` stamps what is made and is what a token's expiry is compared with.
  // `faults` counts the requests whose work threw, `damage` those that found
  // damaged stored state; both outlive the service.
  static std::shared_ptr<ApiService> make(std::shared_ptr<const directory::Directory> directory, boost::asio::any_io_executor executor, ApiOptions options,
                                          dannan::status::ScopedLogger log, std::atomic<uint64_t>& faults, std::atomic<uint64_t>& damage,
                                          const dannan::contract::WallClock* wall);

  // The shard spaces, once open, the packs they name, the copy census over them, and what is told
  // of each repository deleted here (repo/purge.h); it returns at once.
  using Deleted = std::function<void(const directory::RepoId&)>;
  void serve_repositories(std::shared_ptr<const repo::Repositories> repositories, std::shared_ptr<repo::PackStore> packs,
                          std::shared_ptr<const repo::CopyCensus> census, Deleted deleted);
  // The checks of this node, once the shard spaces are open.
  void serve_node(std::shared_ptr<const NodeChecks> checks);
  // Whether the index of users' tokens and keys is whole (directory.h,
  // index_owned): until it answers true, what reads it is answered 503.
  void serve_owned(std::function<bool()> whole);
  // Adds the API's routes to `router`, each through guard().
  void route(dannan::http::Router& router);
  // `handler`, what it throws as it starts ending that request on a fault.
  dannan::http::Handler guard(dannan::http::Handler handler);

  struct Call;

  ApiService(std::shared_ptr<const directory::Directory> directory, boost::asio::any_io_executor executor, ApiOptions options, dannan::status::ScopedLogger log,
             std::atomic<uint64_t>& faults, std::atomic<uint64_t>& damage, const dannan::contract::WallClock* wall);

 private:
  friend struct Call;
  std::shared_ptr<const repo::Repositories> repositories() const;
  std::shared_ptr<repo::PackStore> packs() const;
  std::shared_ptr<const repo::CopyCensus> census() const;
  std::shared_ptr<const NodeChecks> node_checks() const;
  Deleted deleted() const;
  bool owned_whole() const;
  int64_t now_ns() const;
  void faulted(const dannan::http::Exchange& exchange, const std::string& what);

  // First, so that it goes after everything else here.
  const std::shared_ptr<void> _held;
  const std::shared_ptr<const directory::Directory> _directory;
  const boost::asio::any_io_executor _executor;
  const ApiOptions _options;
  const dannan::status::ScopedLogger _log;
  std::atomic<uint64_t>& _faults;
  std::atomic<uint64_t>& _damage;
  const dannan::contract::WallClock* const _wall;
  mutable dannan::contract::Mutex _mutex;
  std::shared_ptr<const repo::Repositories> _repositories DANNAN_GUARDED_BY(_mutex);
  std::shared_ptr<repo::PackStore> _packs DANNAN_GUARDED_BY(_mutex);
  std::shared_ptr<const repo::CopyCensus> _census DANNAN_GUARDED_BY(_mutex);
  Deleted _deleted DANNAN_GUARDED_BY(_mutex);
  std::function<bool()> _owned_whole DANNAN_GUARDED_BY(_mutex);
  std::shared_ptr<const NodeChecks> _node_checks DANNAN_GUARDED_BY(_mutex);
};

}  // namespace ilmarinen::api
