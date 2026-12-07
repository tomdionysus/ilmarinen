//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// upload-pack's request over protocol v0 and v1 (gitprotocol-pack, "Packfile
// Negotiation"; git's upload-pack.c, receive_needs and get_common_commits), as
// one stateless exchange (smart HTTP) sends it. First the client's needs:
// "want <id>" lines, the first followed by a space and the capabilities it
// uses; "shallow <id>" for each commit it is shallow at; "deepen <depth>", or
// "deepen-since <seconds>" and "deepen-not <ref>"; "filter <spec>"; then a
// flush. Then its haves, "have <id>", ended by a flush (it is still
// negotiating) or by "done". A request with no want asks for nothing and ends
// at its first flush, as git's upload-pack then reads no haves.
//
// UploadRequestReader assembles that request from packets, bounded, and
// refuses what upload-pack refuses: a line it does not know, an id not of the
// format, a deepen of 0, a deepen with deepen-since or deepen-not, a filter it
// will not serve. It refuses as well a capability this server did not
// advertise (encode_v0_advertisement; response.h), an object format other
// than the repository's, and capabilities after any want but the first. The
// flush a stateless client sends after its request is passed over.
//
// Over a stateful connection (SSH, or git:// were it served) upload-pack
// answers the needs, the shallow lines first, before it reads a have, and the
// haves then come in rounds, each answered before the next is read. There the
// request is whole at the needs' flush, marked `stateful`, with no haves, and
// HavesReader reads the rounds: haves ended by a flush, the client still
// negotiating, or by "done", the last. Anything else in a round is refused, as
// get_common_commits refuses it, and the haves are bounded over every round.
// no-done, which only a stateless exchange advertises, is refused there.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/response.h"
#include "ilmarinen/protocol/v2.h"

namespace ilmarinen::protocol {

// The request as v2's fetch would carry it (each v0 line is the v2 argument of
// the same name, and thin-pack, ofs-delta, include-tag, no-progress and
// deepen-relative are capabilities here, arguments there), with what only v0
// has. The haves are in the order sent.
struct UploadRequest {
  FetchArguments arguments;
  bool multi_ack_detailed = false;
  bool no_done = false;
  bool side_band_64k = false;
  // Read over a stateful connection: the haves are HavesReader's.
  bool stateful = false;

  bool deepens() const noexcept { return arguments.deepen || arguments.deepen_since || !arguments.deepen_not.empty(); }
};

class UploadRequestReader {
 public:
  // `advertised`: what this server advertised; its format is the repository's.
  explicit UploadRequestReader(V0Capabilities advertised, FetchLimits limits = {}) : _advertised(std::move(advertised)), _limits(limits) {}

  // The request once it is whole. Throws ProtocolError for anything
  // upload-pack refuses, or a data packet after the request.
  std::optional<UploadRequest> add(const Packet& packet);

 private:
  enum class Stage : uint8_t { needs, haves, done };

  void need_line(std::string_view line);
  void capabilities(std::string_view list);
  void line(std::string_view argument);
  UploadRequest finish();

  V0Capabilities _advertised;
  FetchLimits _limits;
  UploadRequest _request;
  // The lines as v2 arguments, counted as they come against the limits.
  std::vector<std::string> _arguments;
  size_t _wants = 0;
  size_t _haves = 0;
  size_t _others = 0;
  Stage _stage = Stage::needs;
};

// One round of haves over a stateful connection, in the order sent.
struct HavesRound {
  std::vector<git::ObjectId> haves;
  bool done = false;  // ended by "done": the last round
};

class HavesReader {
 public:
  explicit HavesReader(git::ObjectFormat format, FetchLimits limits = {}) : _format(format), _limits(limits) {}

  // The round once its flush or "done" comes. Throws ProtocolError for
  // anything but a have, a flush or "done", for haves past the limit over
  // every round, and for any packet after "done" or after a refusal.
  std::optional<HavesRound> add(const Packet& packet);
  // Whether "done" has ended the rounds.
  bool ended() const noexcept { return _ended; }

 private:
  [[noreturn]] void refuse(const std::string& why);

  git::ObjectFormat _format;
  FetchLimits _limits;
  HavesRound _round;
  size_t _haves = 0;
  bool _ended = false;
  bool _spent = false;
};

}  // namespace ilmarinen::protocol
