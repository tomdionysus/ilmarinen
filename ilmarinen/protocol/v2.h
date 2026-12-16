//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Protocol v2's requests (gitprotocol-v2, "Command Request"): a client sends
// "command=<name>", capability lines, a delimiter packet, the command's
// arguments, and a flush. A flush with nothing before it ends the session.
// RequestReader assembles requests from packets as they arrive, bounded in
// how many lines and how many bytes one request may hold.
//
// The two commands a fetch uses are parsed here, argument by argument as the
// document lists them: ls-refs (symrefs, peel, ref-prefix, unborn) and fetch
// (want, want-ref, have, done, thin-pack, no-progress, include-tag,
// ofs-delta, shallow, deepen, deepen-relative, deepen-since, deepen-not,
// filter, sideband-all, wait-for-done). An argument the command does not
// know is refused, as git's upload-pack refuses it; so is one beyond the
// bounds, which are what a server may answer.
//
// Partial clone's filter specifications (git-rev-list(1), "--filter") are
// parsed too: blob:none, blob:limit, tree:<depth>, object:type, and their
// combine:. sparse:oid is refused, since it makes the server evaluate a
// client's sparse-checkout patterns.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/object_id.h"
#include "ilmarinen/protocol/pkt_line.h"

namespace ilmarinen::protocol {

// What a client asked for that the protocol does not allow, or the server
// will not answer. The message is what the client is told, after "ERR ".
class ProtocolError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct Capability {
  std::string key;
  std::optional<std::string> value;
};

struct CommandRequest {
  std::string command;
  std::vector<Capability> capabilities;
  std::vector<std::string> arguments;

  // The value of a capability, or nothing when it was not sent or had no value.
  std::optional<std::string> capability(std::string_view key) const;
};

struct EndOfSession {};

struct RequestLimits {
  // Capability and argument lines in one request: a fetch's wants and haves
  // are its lines. An ls-refs' prefixes are not counted here.
  size_t max_lines = 65536;
  // Every line's payload added up.
  size_t max_bytes = 16u << 20;
  // An ls-refs' ref-prefix lines, git's own bound (ls-refs.c,
  // TOO_MANY_PREFIXES). With this many, or more bytes of them than
  // max_bytes, none is kept: the answer is every ref, as git's is, and the
  // client narrows it.
  size_t max_prefixes = 65536;
};

class RequestReader {
 public:
  explicit RequestReader(RequestLimits limits = {}) : _limits(limits) {}

  // The packet completes a request or ends the session, or nothing yet.
  // Throws ProtocolError for a request with no command, a command line that
  // is not first, a second delimiter, a response-end packet, or a request
  // past the limits.
  std::optional<std::variant<CommandRequest, EndOfSession>> add(const Packet& packet);

 private:
  RequestLimits _limits;
  CommandRequest _request;
  bool _started = false;
  bool _in_arguments = false;
  size_t _lines = 0;
  size_t _bytes = 0;
  // The ref-prefix lines kept, and their bytes; none is once there were too many.
  size_t _prefixes = 0;
  size_t _prefix_bytes = 0;
  bool _every_ref = false;

  void add_prefix(std::string line);
};

struct LsRefsArguments {
  bool symrefs = false;
  bool peel = false;
  bool unborn = false;
  std::vector<std::string> prefixes;
};

LsRefsArguments parse_ls_refs(const std::vector<std::string>& arguments);

// One filter of a partial clone.
struct Filter {
  enum class Kind : uint8_t { blob_none, blob_limit, tree_depth, object_type };
  Kind kind = Kind::blob_none;
  // blob_limit: bytes; tree_depth: depth.
  uint64_t value = 0;
  // object_type: the one type kept.
  git::ObjectType type = git::ObjectType::blob;
};

// A filter specification: one filter, or "combine:" of several, each
// percent-encoded as git encodes them. Throws ProtocolError for anything
// else, sparse:oid included.
std::vector<Filter> parse_filter(std::string_view spec);

// git's INFINITE_DEPTH (shallow.h): the depth `git fetch --unshallow` asks
// for, and the deepest any fetch may.
inline constexpr uint32_t infinite_depth = 0x7fffffff;

struct FetchArguments {
  std::vector<git::ObjectId> wants;
  std::vector<std::string> want_refs;
  std::vector<git::ObjectId> haves;
  bool done = false;
  bool thin_pack = false;
  bool no_progress = false;
  bool include_tag = false;
  bool ofs_delta = false;
  bool sideband_all = false;
  bool wait_for_done = false;
  std::vector<git::ObjectId> shallows;
  std::optional<uint32_t> deepen;
  bool deepen_relative = false;
  std::optional<int64_t> deepen_since;
  std::vector<std::string> deepen_not;
  std::vector<Filter> filter;
};

struct FetchLimits {
  size_t max_wants = 16384;
  size_t max_haves = 65536;
  size_t max_shallows = 65536;
  size_t max_deepen_not = 256;
  uint32_t max_deepen = infinite_depth;
};

// The arguments of a fetch in `format`. Throws ProtocolError for an argument
// fetch does not know, an id not of the format, a number that is not one, a
// deepen with deepen-since or deepen-not (git refuses the mix), or a request
// past the limits.
FetchArguments parse_fetch(git::ObjectFormat format, const std::vector<std::string>& arguments, FetchLimits limits = {});

}  // namespace ilmarinen::protocol
