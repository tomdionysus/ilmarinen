//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// receive-pack, the server's side of a push (gitprotocol-pack, "Pushing Data
// To a Server"; gitprotocol-capabilities). A push has no protocol v2: it is
// v0/v1 over every transport. The server advertises its refs, the first
// line carrying its capabilities after a NUL, or with no refs the line
// "<zero id> capabilities^{}". The client answers with optional shallow
// lines, then its commands ("<old> <new> <ref>", the first followed by a NUL
// and the capabilities it uses), a flush, then with push-options its options
// and a flush, then the pack unless every command is a delete.
//
// PushReader assembles that request from packets, bounded, and refuses what
// receive-pack refuses: an id not of the format, a ref name git would not
// write, a command whose old and new are both the zero id, the same ref
// twice, a capability the server did not advertise, a push certificate
// (never advertised). The report-status and report-status-v2 answers are
// encoded here too.

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/v2.h"

namespace ilmarinen::protocol {

struct AdvertisedRef {
  std::string name;
  git::ObjectId id;
};

// The capabilities this server advertises for receive-pack.
struct ReceivePackCapabilities {
  git::ObjectFormat format = git::ObjectFormat::sha1;
  std::string agent;
  bool push_options = true;
  bool atomic = true;
};

// The ref advertisement: every ref's line, the first with the capabilities,
// then a flush. With no refs, the zero id and "capabilities^{}". Refs are
// written in the order given.
std::string encode_receive_pack_advertisement(const std::vector<AdvertisedRef>& refs, const ReceivePackCapabilities& capabilities);

struct RefCommand {
  git::ObjectId old_id;
  git::ObjectId new_id;
  std::string ref;

  bool is_create() const noexcept { return old_id.is_null(); }
  bool is_delete() const noexcept { return new_id.is_null(); }
};

struct PushRequest {
  std::vector<git::ObjectId> shallows;
  std::vector<RefCommand> commands;
  // Capabilities the client sent on its first command line.
  std::vector<Capability> capabilities;
  std::vector<std::string> push_options;

  bool uses(std::string_view capability) const;
  // Whether a pack follows: unless every command is a delete.
  bool expects_pack() const;
};

struct PushLimits {
  size_t max_commands = 4096;
  size_t max_shallows = 65536;
  size_t max_options = 64;
  size_t max_option_bytes = 4096;
};

class PushReader {
 public:
  PushReader(ReceivePackCapabilities advertised, PushLimits limits = {}) : _advertised(std::move(advertised)), _limits(limits) {}

  // The request once its last flush has arrived. A flush with no command at
  // all is a client that pushes nothing: an empty request, no pack.
  // Throws ProtocolError for anything receive-pack refuses.
  std::optional<PushRequest> add(const Packet& packet);

 private:
  enum class Stage : uint8_t { commands, options, done };

  void command_line(std::string_view line);

  ReceivePackCapabilities _advertised;
  PushLimits _limits;
  PushRequest _request;
  Stage _stage = Stage::commands;
};

struct RefResult {
  std::string ref;
  // Nothing: the ref was updated. A reason: it was not, and why.
  std::optional<std::string> error;
  // report-status-v2 only: the ref the update was made to, when the server
  // rewrote it, and the ids it moved between.
  std::optional<std::string> rewritten_ref;
  std::optional<git::ObjectId> old_id;
  std::optional<git::ObjectId> new_id;
  bool forced = false;
};

// The report: "unpack ok" or "unpack <error>", a line per ref, a flush, as
// pkt-lines. `v2` writes report-status-v2's option lines.
std::string encode_report_status(const std::optional<std::string>& unpack_error, const std::vector<RefResult>& results, bool v2);

}  // namespace ilmarinen::protocol
