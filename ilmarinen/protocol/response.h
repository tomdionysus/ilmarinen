//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// What upload-pack writes back over protocol v2 (gitprotocol-v2,
// "Capability Advertisement", "ls-refs"; gitprotocol-pack, "Packfile
// Data" and side-band-64k): the capability advertisement a session begins
// with; ls-refs' answer, a line per ref with its symref target and peeled id
// when asked for; and side-band framing, by which a pack, progress and an
// error share one stream, each packet one band byte and at most 65515 bytes.

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "ilmarinen/git/object_id.h"
#include "ilmarinen/protocol/v2.h"

namespace ilmarinen::protocol {

struct V2Capabilities {
  git::ObjectFormat format = git::ObjectFormat::sha1;
  std::string agent;
};

// "version 2", agent, ls-refs=unborn, fetch=shallow wait-for-done filter,
// server-option, object-format, then a flush.
std::string encode_v2_advertisement(const V2Capabilities& capabilities);

struct LsRefsEntry {
  std::string name;
  // Nothing: an unborn ref (HEAD pointing at a branch with no commits yet).
  std::optional<git::ObjectId> id;
  std::optional<std::string> symref_target;
  // An annotated tag's object after peeling.
  std::optional<git::ObjectId> peeled;
};

// ls-refs' answer to `arguments`: the entries whose names begin with one of
// its prefixes (all of them with none), symref targets only with symrefs,
// peeled ids only with peel, unborn refs only with unborn; then a flush.
std::string encode_ls_refs(const std::vector<LsRefsEntry>& entries, const LsRefsArguments& arguments);

// upload-pack's advertisement for protocol v0 and v1 (gitprotocol-pack,
// "Reference Discovery"), for the clients that do not ask for v2. Its
// capabilities are what the v0 negotiation serves: multi_ack_detailed,
// thin-pack, side-band-64k, ofs-delta, shallow and the three deepens,
// no-progress, include-tag, filter, and no-done over a stateless exchange
// (smart HTTP). No allow-*-sha1-in-want: a v0 client wants what was
// advertised.
struct V0Capabilities {
  git::ObjectFormat format = git::ObjectFormat::sha1;
  std::string agent;
  bool stateless = false;
};

// `entries` as advertised_refs lists them, peeled: an unborn ref is left
// out; the first line carries the capabilities, with "symref=HEAD:<branch>"
// when HEAD is born; each peeled id follows its ref as "<id> <name>^{}".
// With nothing to list, "<zero id> capabilities^{}". `version_1` puts
// "version 1" first. Then a flush.
std::string encode_v0_advertisement(const std::vector<LsRefsEntry>& entries, const V0Capabilities& capabilities, bool version_1 = false);

// fetch's answer (gitprotocol-v2, "fetch", "Response"). While the client is
// still negotiating, only acknowledgments and a flush: "NAK" when nothing it
// has is common, "ACK <id>" for each that is, and "ready" once the server
// will send a pack. With a pack, each section the request called for, each
// followed by a delimiter, then "packfile", whose side-band packets and
// final flush the caller writes.
struct Acknowledgments {
  std::vector<git::ObjectId> common;
  bool ready = false;
};

struct ShallowInfo {
  std::vector<git::ObjectId> shallow;
  std::vector<git::ObjectId> unshallow;
};

struct WantedRef {
  git::ObjectId id;
  std::string name;
};

// Acknowledgments without "ready", then a flush: the client goes on
// negotiating. Throws std::invalid_argument with `ready` set.
std::string encode_fetch_negotiation(const Acknowledgments& acknowledgments);

// Through the "packfile" line. `acknowledgments`, when given (the client did
// not send "done"), must be ready; throws std::invalid_argument otherwise.
std::string encode_fetch_pack_head(const std::optional<Acknowledgments>& acknowledgments, const std::optional<ShallowInfo>& shallow,
                                   const std::vector<WantedRef>& wanted_refs);

enum class Band : uint8_t { data = 1, progress = 2, error = 3 };

// The most a side-band-64k packet carries after its band byte.
inline constexpr size_t max_sideband_payload = max_payload - 1;

// `bytes` on `band`, as many packets as it takes.
std::string encode_sideband(Band band, std::span<const uint8_t> bytes);

}  // namespace ilmarinen::protocol
