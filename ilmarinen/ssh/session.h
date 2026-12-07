//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// A git session over SSH (design, section 6.3; gitprotocol-pack, "SSH
// Transport"; TODO/2026-12-07-ssh.md): upload-pack or receive-pack run over
// one stateful stream, a Pipe, for a target already admitted (the access
// decision is made before the stream is upgraded). It serves exactly as
// smart HTTP does (http/git_service.h): the same snapshot, the same commands
// (repo/answers.h), the same push, the same outbox; only the framing
// differs, the stream being the client's stdin and stdout.
//
// - upload-pack over v2: the capability advertisement, then each request
//   (ls-refs, fetch) answered in turn, until a lone flush or the end of
//   stdin. The snapshot is loaded once, at the first request that needs it,
//   and the whole session is answered from it, as one connection to git's
//   upload-pack reads one repository state.
// - upload-pack over v0 and v1: the refs advertised (no no-done: the stream
//   is stateful), the needs read, then the haves in rounds
//   (protocol::HavesReader), each answered before the next is read, then the
//   pack. A client wanting nothing sends a flush, and the session ends.
// - receive-pack: the refs the push checks against advertised, the body fed
//   to the push as it comes, and the push finished once the body is whole
//   (repo::Push::whole()), since git's send-pack keeps stdin open while it
//   waits for the report; or at the end of stdin. The report is written.
//
// The exit status is 0 for a session served, 128 otherwise, as git's own
// programs die. Where the client reads pkt-lines (upload-pack) a failure is
// told as the answer under way says (repo::unfinished: an ERR packet, or an
// error on side-band 3 once the pack has begun, or the stream cut); for
// receive-pack it is "fatal: <why>" on stderr.
//
// Bounds (law 1, discipline 2): every read and write has the pipe's
// no-progress deadline; a request is bounded by its reader's limits; an
// upload-pack session's serving by `fetch` from its start, measured on the
// injected time source; a push from the end of its body by `push`. Each
// session runs on a strand of its own made from `executor`; the pack store's
// blocking calls run on `blocking`. A committed push asks maintenance for the
// indexes, and a fetch that finds them behind does too (law 2: speculative,
// never waited for).
//
// Thread-safe. `done` is posted to the session's strand, once, after the
// pipe's exit() has completed.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include "dannan/contract/time_source.h"
#include "dannan/status/log.h"
#include "ilmarinen/directory/records.h"
#include "ilmarinen/protocol/upload_pack.h"
#include "ilmarinen/protocol/v2.h"
#include "ilmarinen/repo/fetch_command.h"
#include "ilmarinen/repo/maintenance.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/push.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/repo/snapshot.h"
#include "ilmarinen/ssh/command.h"
#include "ilmarinen/ssh/pipe.h"

namespace ilmarinen::ssh {

struct SessionOptions {
  // What `agent=` says.
  std::string agent;
  // Where a push's pack is spooled.
  std::filesystem::path spool;
  // Loading a snapshot, or starting a push.
  std::chrono::milliseconds lookup{20000};
  // An upload-pack session's serving, from its start; a push's from the end
  // of its body to its report. Bounds, not expectations: a stream that stops
  // moving ends at the pipe's deadline first.
  std::chrono::milliseconds fetch{std::chrono::hours(6)};
  std::chrono::milliseconds push{std::chrono::hours(1)};
  // Bytes of an answer waiting for the client before the store reads are
  // held back.
  size_t outbox_bytes = size_t{1} << 20;
  // stdin's bytes read at once.
  size_t read_bytes = size_t{1} << 16;
  protocol::RequestLimits v2_request;
  protocol::FetchLimits fetch_limits;
  protocol::LsRefsLimits ls_refs_limits;
  repo::FetchCommandLimits fetch_command;
  repo::SnapshotLimits snapshot;
  repo::PushOptions push_options;
};

// What the access decision let through.
struct Admitted {
  Service service = Service::upload_pack;
  directory::Repo target;
  // The principal may force-push here.
  bool may_force = false;
  // The protocol version GIT_PROTOCOL asked for: 0, 1 or 2 (receive-pack
  // has no v2, and answers 2 as 0).
  int version = 0;
};

struct Ended {
  // What the pipe was told.
  uint8_t status = 0;
  // Why a session that was not served ended, for the node's log.
  std::string why;
};

class Sessions {
 public:
  // `time` and `maintenance` (which may be null) outlive this and every
  // session it starts.
  Sessions(std::shared_ptr<repo::PackStore> packs, boost::asio::any_io_executor executor, boost::asio::any_io_executor blocking, SessionOptions options,
           dannan::status::ScopedLogger log, const dannan::contract::TimeSource& time, std::shared_ptr<repo::Maintenance> maintenance);

  // Runs a session over `pipe`; `done` once it has ended and the pipe has
  // been told its exit status. Waits on nothing.
  void start(std::shared_ptr<const repo::Repositories> repositories, Admitted admitted, std::shared_ptr<Pipe> pipe, std::function<void(Ended)> done) const;

  struct Shared;

 private:
  std::shared_ptr<const Shared> _shared;
};

}  // namespace ilmarinen::ssh
