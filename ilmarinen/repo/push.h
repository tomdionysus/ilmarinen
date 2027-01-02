//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// One push to one repository, as receive-pack answers a stateless request
// (smart HTTP; design, sections 4.1, 4.4 and 6.2): the store driver's push.
//
// It starts from a snapshot of the repository, loaded after the bounded
// caught-up question (repo/snapshot.h), so the compare-and-swap of each
// command is checked against a view that holds every push the peers it
// hears hold; a node alone checks against its own (design 4.3, 4.5). Then
// the request body is fed to it as it
// arrives: its commands as pkt-lines (protocol/receive_pack.h), read a
// packet at a time; then the pack, scanned as it comes (repo/received_pack.h)
// and spooled to a file in the node's spool directory, never held whole
// (discipline 5).
//
// At the end of the body: the pack's outside bases and outside .gitmodules
// blobs read from the repository's packs, the pack checked, written again
// to a second file (completed when thin), cut into pieces written to Dagda
// at `persisted`, and its index put and offered (repo/pack_store.h). Then
// the push command (repo/push_command.h) checks each command, reading the
// commits its fast-forward checks need from the stored packs and the new
// one, the new one from its local file; its operations are one commit of the
// repository's shard, acknowledged once it is in this node's head (design
// 4.4: every write is accepted, even by the only node working); and the
// report is what the client reads. A pack refused, or one the
// cluster could not store, is "unpacker error" for every command, and
// nothing is committed. The spool files go when the push ends, either way.
//
// The spool file's reads and writes, the scan and the checks run on the
// pack store's blocking executor, never the caller's.
//
// Contract. Every call completes on the caller's executor exactly once,
// never inline. One call at a time: feed() again only once the last feed
// completed, and finish() last. A body the protocol refuses fails the feed
// that brought it (ProtocolError's message); the caller ends the request.
// finish() is finished with the report, refusals and failures to commit
// included, or unfinished, saying why, when the push could not be answered.

#include <boost/asio/any_io_executor.hpp>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ilmarinen/protocol/receive_pack.h"
#include "ilmarinen/repo/object_reader.h"
#include "ilmarinen/repo/pack_store.h"
#include "ilmarinen/repo/push_command.h"
#include "ilmarinen/repo/received_pack.h"
#include "ilmarinen/repo/repositories.h"
#include "ilmarinen/repo/snapshot.h"
#include "ilmarinen/repo/spool.h"

namespace ilmarinen::repo {

struct PushOptions {
  protocol::ReceivePackCapabilities capabilities;
  protocol::PushLimits request;
  ReceiveLimits receive;
  PushCommandLimits command;
  ReaderLimits reader;
  SnapshotLimits snapshot;
};

struct Pushed {
  bool finished = false;
  // What the client reads: report-status, empty when it asked for none. An
  // unfinished push has one too, naming `why` for the pack and every ref: every
  // failure comes before the commit, so it claims no more than is known.
  std::string report;
  // What came of the commit, none when there was none.
  std::optional<Committed> committed;
  // Why the pack was refused, for the node's log, when it was: the client's
  // report says only "unpacker error".
  std::string pack_refused;
  // The stage it was refused in, and how long that had run, when it was: the
  // push goes on past it, so `stage` names a later one.
  std::string refused_in;
  std::string why;
  // What a step threw, when one did: a defect, not a refusal. Set with
  // `why`, `finished` false; the caller logs it as an error and counts it.
  std::string fault;
  // The stored state found damaged, when it was: an object of the
  // repository that its packs cannot give, or that does not hash to its id.
  // Set with `why`, `finished` false; the caller logs it as an error and
  // counts it apart from faults.
  std::string damage;
  // The stage the push ended in, and how long it had run, as evidence.
  std::string stage;
};

class Push;

struct PushStarted {
  bool finished = false;
  // None for a repository that is not there.
  std::shared_ptr<Push> push;
  std::string why;
};

class Push {
 public:
  // Loads the repository and makes a push of it. `spool` is a directory of
  // this node's that the spool files go in, through `files`, which outlives
  // the push, named from `entropy`, which outlives the start. `may_force`: the principal may
  // force-push here. The format advertised is the repository's.
  static void start(std::shared_ptr<const Repositories> repositories, std::shared_ptr<PackStore> packs, boost::asio::any_io_executor blocking,
                    const RepoId& repo, std::filesystem::path spool, Spool& files, const Entropy& entropy, bool may_force, PushOptions options,
                    std::chrono::milliseconds deadline, boost::asio::any_io_executor executor, std::function<void(PushStarted)> done);

  // The body's next bytes; `done` with nothing once they are taken, or why
  // the protocol refuses them.
  void feed(std::vector<uint8_t> bytes, boost::asio::any_io_executor executor, std::function<void(std::optional<std::string>)> done);
  // Whether the body fed so far is whole: its commands' flush read and no
  // pack owed after it, or the pack's checksum read. A stream transport
  // (SSH) calls finish() then, since git's send-pack may keep its side open
  // while it waits for the report. Between calls only.
  bool whole() const;
  // Whether the client reads its report in side band 64k; known once the
  // commands are in, and asked between calls, as every call is.
  bool side_band() const;
  // The body has ended: the push is checked, stored, committed and reported.
  // There is no total: each step that reads from the store is given `step`
  // from the moment it asks, and local work is bounded by its counts.
  // Once: a second call throws std::logic_error and changes nothing.
  void finish(std::chrono::milliseconds step, boost::asio::any_io_executor executor, std::function<void(Pushed)> done);

  ~Push();
  Push(const Push&) = delete;
  Push& operator=(const Push&) = delete;

  struct State;
  explicit Push(std::shared_ptr<State> state);

 private:
  // Kept alive by each step under way, past this handle if need be.
  std::shared_ptr<State> _state;
};

}  // namespace ilmarinen::repo
