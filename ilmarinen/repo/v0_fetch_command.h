//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// upload-pack's exchange over protocol v0 and v1 for one repository
// (gitprotocol-pack, "Packfile Negotiation"; design, section 4.5): one
// stateless request (smart HTTP; protocol/upload_pack.h) answered as git's
// `upload-pack --stateless-rpc` answers it (upload-pack.c), or over a
// stateful connection (SSH) the needs, then each round of haves as it comes.
//
// Every want must be an advertised ref's id or, since the advertisement may
// have come from another node or an older view, reachable from one (git's
// check_non_tip); otherwise the request is refused, "not our ref". A shallow
// fetch's "shallow <id>" and "unshallow <id>" lines (git sends them with no
// LF) and a flush come first, as receive_needs sends them before
// negotiating.
//
// Then each have in order, as get_common_commits answers it. One the
// repository holds is recorded (repo/ready_check.h) and, with
// multi_ack_detailed, answered "ACK <id> common"; without it, "ACK <id>"
// while git's have_obj holds one object. One it does not hold is answered
// "ACK <id> ready", with multi_ack_detailed, once the server can give up.
// After "done": "ACK <last common>" with multi_ack_detailed, or "NAK" with
// nothing in common, and the pack. After a flush: "ACK <last> ready" if every
// have was held and the server can give up; "NAK" with multi_ack_detailed or
// nothing in common; then, with no-done and a ready sent, "ACK <last>" and the
// pack. Otherwise the response ends there, and the client sends its next
// round. A request with no want is answered with nothing.
//
// Over a stateful connection the request is the needs alone (`stateful`):
// after the shallow answer the command awaits a round (awaiting_haves()), and
// each round given by round() is answered as above, have_obj, the last held
// have and a ready sent kept from round to round, whether a round held a have
// or not reset at its flush, as get_common_commits keeps them; then the next
// round is awaited, until "done" (no-done is not taken there).
//
// The pack is the walk's (repo/walk.h, its haves given after its shallow
// answer), or the reachability index's selection when it can answer
// (repo/reach_select.h), sent by a PackSender: on side-band 1 and a flush with
// side-band-64k, raw without. With side-band-64k and without no-progress,
// git's progress lines (repo/progress.h) go on band 2 from the last
// acknowledgment on: "Enumerating objects" while the walk lists, "Counting
// objects" while the pack is written, then "Total".
//
// Sans-IO as FetchCommand is: the caller answers `requests()` with
// `supply()`. A request that cannot be answered throws, from the constructor
// or from `supply()`: protocol::ProtocolError for a want not ours or a
// deepen-not that is not a ref, WalkError, StoredPackError. Once
// `pack_started()`, an error goes on side-band 3 (or, raw, ends the stream);
// before it, as an ERR packet. One thread at a time; waits on nothing.

#include <memory>
#include <span>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/protocol/upload_pack.h"
#include "ilmarinen/repo/fetch_command.h"
#include "ilmarinen/repo/locator.h"
#include "ilmarinen/repo/object_reader.h"

namespace ilmarinen::repo {

class V0FetchCommand {
 public:
  // `advertised`: every advertised ref's id, read at the same view as
  // `refs`, which resolves deepen-not. `tags`: the ids of the refs under
  // refs/tags/. `locator` and `packs` (every pack's own index) outlive this.
  // `reach`: as FetchCommand takes it.
  V0FetchCommand(git::ObjectFormat format, protocol::UploadRequest request, const RefResolver& refs, const std::vector<git::ObjectId>& advertised,
                 const std::vector<git::ObjectId>& tags, const Locator& locator, std::vector<git::IndexedPack> packs, ResponseSink sink,
                 FetchCommandLimits limits = {}, std::shared_ptr<const ReachView> reach = {});
  ~V0FetchCommand();
  V0FetchCommand(const V0FetchCommand&) = delete;
  V0FetchCommand& operator=(const V0FetchCommand&) = delete;

  std::vector<Range> requests();
  void supply(const Range& range, std::span<const uint8_t> bytes);

  // Whether the whole response has gone to the sink.
  bool finished() const noexcept;
  // Whether the last acknowledgment is sent and the pack's stream begun.
  bool pack_started() const noexcept;

  // Over a stateful connection: whether the command waits for the client's
  // next round of haves, its answer to the last written.
  bool awaiting_haves() const noexcept;
  // The next round (protocol::HavesReader), answered as requests() and
  // supply() go on. Throws std::logic_error unless awaiting_haves().
  void round(protocol::HavesRound round);

 private:
  struct State;
  std::unique_ptr<State> _state;
};

}  // namespace ilmarinen::repo
