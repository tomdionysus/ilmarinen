//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// What upload-pack and receive-pack answer from a repository's snapshot,
// whatever the transport carries it (smart HTTP, http/git_service.h; SSH,
// ssh/session.h): the commands that write each answer, built from the
// snapshot, the receive-pack advertisement, and how an answer that could not
// finish ends (gitprotocol-pack, gitprotocol-v2; design, section 4.5).
//
// The builders throw what the commands' constructors throw
// (protocol::ProtocolError for a request the snapshot cannot answer); the
// transport answers that with error_packet(). `held` outlives the command
// built from it.

#include <memory>
#include <string>

#include "ilmarinen/protocol/receive_pack.h"
#include "ilmarinen/protocol/response.h"
#include "ilmarinen/protocol/upload_pack.h"
#include "ilmarinen/protocol/v2.h"
#include "ilmarinen/repo/fetch_command.h"
#include "ilmarinen/repo/ls_refs.h"
#include "ilmarinen/repo/snapshot.h"
#include "ilmarinen/repo/v0_fetch_command.h"

namespace ilmarinen::repo {

// An ERR packet: git's client stops with `why`.
std::string error_packet(const std::string& why);

// upload-pack's v0 and v1 advertisement of `held`'s refs ("version 1" first
// when `version_one`).
std::shared_ptr<LsRefsCommand> advertisement_command(const std::shared_ptr<const Snapshot>& held, const protocol::V0Capabilities& capabilities,
                                                     bool version_one, ResponseSink sink, ReaderLimits limits);
// A v2 ls-refs.
std::shared_ptr<LsRefsCommand> ls_refs_command(const std::shared_ptr<const Snapshot>& held, const protocol::LsRefsArguments& arguments, ResponseSink sink,
                                               ReaderLimits limits);
// A v2 fetch.
std::shared_ptr<FetchCommand> fetch_command(const std::shared_ptr<const Snapshot>& held, const protocol::FetchArguments& arguments, ResponseSink sink,
                                            FetchCommandLimits limits);
// A v0 or v1 fetch, its request read whole (stateless) or its needs alone
// (stateful).
std::shared_ptr<V0FetchCommand> v0_fetch_command(const std::shared_ptr<const Snapshot>& held, const protocol::UploadRequest& request, ResponseSink sink,
                                                 FetchCommandLimits limits);

// receive-pack's advertisement of `held`'s refs, HEAD and unborn refs left
// out ("version 1" first when `version_one`); `capabilities` as the
// transport advertises them, with the repository's format.
std::string receive_pack_advertisement(const Snapshot& held, protocol::ReceivePackCapabilities capabilities, bool version_one);

// How an upload-pack answer that could not finish ends: before the pack, an
// ERR packet; once it has begun on side-band, "fatal: <why>" on band 3 and a
// flush; once it has begun raw, nothing more can be said, and the transport
// cuts the stream (`cut`) so the client sees it end before the pack does.
struct Unfinished {
  std::string bytes;
  bool cut = false;
};
Unfinished unfinished(bool pack_started, bool side_band, const std::string& why);

}  // namespace ilmarinen::repo
