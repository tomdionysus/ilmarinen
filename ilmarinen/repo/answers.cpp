//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "ilmarinen/repo/answers.h"

#include <span>
#include <vector>

#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/repo/advertisement.h"

namespace ilmarinen::repo {

std::string error_packet(const std::string& why) { return protocol::encode_data("ERR " + why); }

std::shared_ptr<LsRefsCommand> advertisement_command(const std::shared_ptr<const Snapshot>& held, const protocol::V0Capabilities& capabilities,
                                                     bool version_one, ResponseSink sink, ReaderLimits limits) {
  return std::make_shared<LsRefsCommand>(held->meta.format, capabilities, version_one, held->meta, held->refs, held->locator(), held->packs, std::move(sink),
                                         limits);
}

std::shared_ptr<LsRefsCommand> ls_refs_command(const std::shared_ptr<const Snapshot>& held, const protocol::LsRefsArguments& arguments, ResponseSink sink,
                                               ReaderLimits limits) {
  return std::make_shared<LsRefsCommand>(held->meta.format, arguments, held->meta, held->refs, held->locator(), held->packs, std::move(sink), limits);
}

std::shared_ptr<FetchCommand> fetch_command(const std::shared_ptr<const Snapshot>& held, const protocol::FetchArguments& arguments, ResponseSink sink,
                                            FetchCommandLimits limits) {
  const RefResolver resolve = [held](const std::string& name) { return held->resolve(name); };
  return std::make_shared<FetchCommand>(held->meta.format, arguments, resolve, held->tags(), held->locator(), held->packs, std::move(sink), limits,
                                        held->reach);
}

std::shared_ptr<V0FetchCommand> v0_fetch_command(const std::shared_ptr<const Snapshot>& held, const protocol::UploadRequest& request, ResponseSink sink,
                                                 FetchCommandLimits limits) {
  const RefResolver resolve = [held](const std::string& name) { return held->resolve(name); };
  return std::make_shared<V0FetchCommand>(held->meta.format, request, resolve, held->advertised(), held->tags(), held->locator(), held->packs, std::move(sink),
                                          limits, held->reach);
}

std::string receive_pack_advertisement(const Snapshot& held, protocol::ReceivePackCapabilities capabilities, bool version_one) {
  std::vector<protocol::AdvertisedRef> refs;
  for (const auto& entry : advertised_refs(held.meta, held.refs))
    if (entry.name != "HEAD" && entry.id) refs.push_back({entry.name, *entry.id});
  capabilities.format = held.meta.format;
  std::string out;
  if (version_one) out += protocol::encode_data("version 1\n");
  out += protocol::encode_receive_pack_advertisement(refs, capabilities);
  return out;
}

Unfinished unfinished(bool pack_started, bool side_band, const std::string& why) {
  if (!pack_started) return {error_packet(why), false};
  if (!side_band) return {{}, true};
  const std::string message = "fatal: " + why + "\n";
  return {protocol::encode_sideband(protocol::Band::error, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(message.data()), message.size())) +
              protocol::encode_flush(),
          false};
}

}  // namespace ilmarinen::repo
