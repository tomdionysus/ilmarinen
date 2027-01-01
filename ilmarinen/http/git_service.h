//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Smart HTTP (design, sections 6.1, 6.2 and 6.4; git's gitprotocol-http and
// http-backend.c), on Dannan's HTTP core:
//
//   GET  /<owner>/<repo>[.git]/info/refs?service=git-upload-pack|git-receive-pack
//   POST /<owner>/<repo>[.git]/git-upload-pack
//   POST /<owner>/<repo>[.git]/git-receive-pack
//
// and Git LFS's batch API with the basic transfer adapter (design 6.5;
// git-lfs's docs/api), at the repository's `info/lfs`:
//
//   POST /<owner>/<repo>[.git]/info/lfs/objects/batch
//   POST /<owner>/<repo>[.git]/info/lfs/objects/verify
//   GET  /<owner>/<repo>[.git]/info/lfs/objects/<oid>
//   PUT  /<owner>/<repo>[.git]/info/lfs/objects/<oid>
//
// Who asks is the Authorization field's (auth/authenticate.h), what they may
// do the access decision's (access/access.h): a fetch and an LFS download
// need read, a push, an LFS upload and a verify write. Anonymous is refused 401 with a Basic challenge wherever it may not
// go, a repository that is not there included, so a private repository's
// existence is not told; a signed-in user is told 404 where it may not read
// and 403 where it may read but not push.
//
// A fetch over protocol v2 (`Git-Protocol: version=2`) is advertised by its
// capabilities alone; ls-refs and fetch come as POSTs. Over v0 and v1 the
// refs are advertised (repo/ls_refs.h's v0 form) and the POST is one
// stateless round of negotiation (repo/v0_fetch_command.h). A push is v0
// always: its refs advertised, then one POST (repo/push.h). Every answer
// that reads the repository is from a snapshot loaded after the bounded
// caught-up question (design 4.5, repo/snapshot.h): a node serves what it
// has, and none refuses for being behind or alone.
//
// Bodies stream both ways (section 6.4): a request body is read in pieces,
// inflated when gzipped (http/body.h); a fetch's answer is written as it is
// made, its store reads held back while the client is behind (http/outbox.h).
// A request git refuses is answered as git answers it: an ERR packet for
// upload-pack, before its pack; an error on side-band 3 once the pack has
// begun; a cut connection for a raw v0 pack. A push's request refused by the
// protocol is 400; its outcome, refusals included, is report-status.
//
// An LFS batch says, per object, whether it is held (repo/lfs_store.h), read
// once this node has asked whether it is caught up; its actions' URLs are
// https.public_url's, as the cluster's settings now are, or the request's own host without it, and carry the
// batch's Authorization. An upload is checked against its oid as it is
// stored (422 when it differs), its length the request's Content-Length (411
// without one); a download streams the object a read at a time, each read
// once the client took the last, and closes the connection if a read fails
// once begun. The locks API is not served (404).
//
// A request whose own work throws ends alone, never on the event loop: it
// is answered 500, logged as an error and counted in `faults`, for what
// throws there is damaged stored state or a defect, never a refusal.
//
// A push committed is told to `maintenance`, when there is one, which
// brings the repository's indexes up to its packs after the client has its
// answer (repo/maintenance.h).
//
// Each git route has its body limit and no-progress deadline (`idle`), with
// no total, so a slow transfer still moving is not cut off. Two waits of ours
// may outlast `idle` with no byte moving, and neither is cut off by it. A
// push's finish: a client that asked for side band 64k is sent an empty side
// band packet every `push_keepalive`, as git's receive-pack sends it, the
// first after one whole interval; the status is then 200, and a push that
// fails later is told in its report-status, so git exits non-zero. An LFS
// object's storing: its route waits `lfs_store` more, and each read of the
// body has `idle` to itself (408). Until the shard
// spaces are open (serve_repositories), every git route answers 503.
//
// Thread-safe. Every handler runs on the exchange's strand and continues on
// a strand of its own made from `executor`; nothing waits on a thread of its
// own but the pack store's blocking calls, which run on `blocking`.

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "dannan/contract/thread_safety.h"
#include "dannan/contract/time_source.h"
#include "dannan/http/server.h"
#include "dannan/status/log.h"
#include "ilmarinen/directory/cluster_settings.h"
#include "ilmarinen/directory/directory.h"
#include "ilmarinen/lfs/batch.h"
#include "ilmarinen/protocol/upload_pack.h"
#include "ilmarinen/protocol/v2.h"
#include "ilmarinen/repo/fetch_command.h"
#include "ilmarinen/repo/maintenance_schedule.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/push.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/repo/snapshot.h"
#include "ilmarinen/repo/spool.h"

namespace ilmarinen::http {

struct GitServiceOptions {
  // What `agent=` says.
  std::string agent;
  // Where a push's pack is spooled.
  std::filesystem::path spool;
  // A git route's no-progress deadline (https.idle_ms). Of a request's body,
  // progress is a whole `body_piece` read.
  std::chrono::milliseconds idle{120000};
  // Signing in and the access decision together; loading a snapshot; an LFS
  // batch's lookups, all of them together.
  std::chrono::milliseconds lookup{20000};
  // A fetch's serving, from its snapshot to its last byte; an LFS download's
  // lookups; a push's from the
  // end of its body to its report. Bounds, not expectations: a transfer that
  // stops moving ends at `idle` first.
  std::chrono::milliseconds fetch{std::chrono::hours(6)};
  std::chrono::milliseconds push{std::chrono::hours(1)};
  // Between the packets that keep a push's connection moving while it is
  // finished (git's receive.keepAlive, 5 s).
  std::chrono::milliseconds push_keepalive{5000};
  // An upload-pack request's bytes, as sent and as inflated: a v2 request's
  // own bound (protocol::RequestLimits::max_bytes) and its framing.
  uint64_t upload_request_bytes = uint64_t{32} << 20;
  // What a receive-pack request may carry besides its pack: its commands and
  // push options.
  uint64_t push_request_overhead = uint64_t{8} << 20;
  // Bytes of a fetch's answer waiting for the client before the store reads
  // are held back.
  size_t outbox_bytes = size_t{1} << 20;
  // A request body's pieces.
  size_t body_piece = size_t{1} << 16;
  // What a 503 tells the client to wait.
  std::chrono::seconds retry_after{1};
  protocol::RequestLimits v2_request;
  protocol::FetchLimits fetch_limits;
  repo::FetchCommandLimits fetch_command;
  repo::SnapshotLimits snapshot;
  repo::PushOptions push_options;
  // The cluster's settings as they now are, read once a request: what an LFS
  // action's URL begins with (https.public_url, or the request's own host
  // without it), the longest LFS object taken (lfs.max_object_bytes: past it,
  // 413), the bound on an ls-refs's prefixes (ls_refs.max_prefixes, in place
  // of v2_request's), and when a fetch asks for a build of the indexes (the
  // rule the maintenance builds by).
  directory::CurrentValues settings = directory::default_values();
  lfs::BatchLimits lfs_batch;
  // The bytes of an LFS object read from the store at once.
  uint64_t lfs_read_bytes = uint64_t{1} << 20;
  // One of those reads, from its start to its bytes: each window has its own,
  // so a download that keeps moving is never cut off, and one whose read
  // stalls ends within it. The client's side is the connection's idle. Two
  // minutes, as an upload's piece (repo::lfs_piece_budget): a window is at
  // most a few pieces, each one store read.
  std::chrono::milliseconds lfs_read_budget{std::chrono::minutes(2)};
  // An LFS upload's storing, from the end of its body to its answer.
  std::chrono::milliseconds lfs_store{std::chrono::minutes(30)};
  // Kept until the service has gone, whoever held it last (node/last_holder.h).
  std::shared_ptr<void> held;
};

// The protocol version a Git-Protocol field asks for: its "version=<n>",
// among keys separated by ':', or 0. A version this server does not speak (past 2) is 0.
int requested_version(std::string_view git_protocol);

// A path segment's repository name: "<name>.git" or "<name>".
std::string repo_name_of(std::string_view segment);

class GitService : public std::enable_shared_from_this<GitService> {
 public:
  // `wall` stamps the time a token's expiry is compared with; `executor`
  // runs the handlers' continuations; `blocking`, the pack store's and the
  // push's blocking work. `faults`
  // counts the requests whose work threw (a defect), `damage` those that
  // found the repository's stored objects damaged (an object its packs
  // cannot give, or one not hashing to its id), each also logged as an
  // error naming the repository and, where known, the pack and offset;
  // both outlive the service. `spool` holds its spool files and `entropy`
  // names them; both outlive the service.
  static std::shared_ptr<GitService> make(std::shared_ptr<const directory::Directory> directory, std::shared_ptr<repo::PackStore> packs,
                                          boost::asio::any_io_executor executor, boost::asio::any_io_executor blocking, GitServiceOptions options,
                                          dannan::status::ScopedLogger log, std::atomic<uint64_t>& faults, std::atomic<uint64_t>& damage, repo::Spool& spool,
                                          const repo::Entropy& entropy, const dannan::contract::WallClock* wall);

  // The shard spaces, once open: until then every git route answers 503.
  // `maintenance`, when given, is told of every push committed and of every
  // fetch that finds a build of the repository's indexes due.
  void serve_repositories(std::shared_ptr<const repo::Repositories> repositories, std::shared_ptr<repo::MaintenanceSchedule> maintenance = nullptr);
  // Adds the git routes to `router`, each through guard().
  void route(dannan::http::Router& router);
  // `handler`, what it throws as it starts ending that request on a fault
  // (http/route_guard.h): logged as an error and counted in `faults`.
  dannan::http::Handler guard(dannan::http::Handler handler);

  struct Call;

  GitService(std::shared_ptr<const directory::Directory> directory, std::shared_ptr<repo::PackStore> packs, boost::asio::any_io_executor executor,
             boost::asio::any_io_executor blocking, GitServiceOptions options, dannan::status::ScopedLogger log, std::atomic<uint64_t>& faults,
             std::atomic<uint64_t>& damage, repo::Spool& spool, const repo::Entropy& entropy, const dannan::contract::WallClock* wall);

 private:
  friend struct Call;
  std::shared_ptr<const repo::Repositories> repositories() const;
  std::shared_ptr<repo::MaintenanceSchedule> maintenance() const;
  void faulted(const dannan::http::Exchange& exchange, const std::string& what);

  // First, so that it goes after everything else here.
  const std::shared_ptr<void> _held;
  const std::shared_ptr<const directory::Directory> _directory;
  const std::shared_ptr<repo::PackStore> _packs;
  const boost::asio::any_io_executor _executor;
  const boost::asio::any_io_executor _blocking;
  const GitServiceOptions _options;
  const dannan::status::ScopedLogger _log;
  std::atomic<uint64_t>& _faults;
  std::atomic<uint64_t>& _damage;
  repo::Spool& _spool;
  const repo::Entropy& _entropy;
  const dannan::contract::WallClock* const _wall;
  mutable dannan::contract::Mutex _mutex;
  std::shared_ptr<const repo::Repositories> _repositories DANNAN_GUARDED_BY(_mutex);
  std::shared_ptr<repo::MaintenanceSchedule> _maintenance DANNAN_GUARDED_BY(_mutex);
};

}  // namespace ilmarinen::http
