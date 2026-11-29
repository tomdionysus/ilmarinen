//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A protocol v2 session as a client sends it: pkt-lines, assembled into
// requests, whose ls-refs and fetch arguments are parsed in the object format
// the first byte chooses. Only MalformedPacket and ProtocolError may escape,
// and a parsed fetch holds no more than its limits.

#include <span>
#include <stdexcept>
#include <string>
#include <variant>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/fuzz/seeds.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/v2.h"

namespace {

using namespace ilmarinen::protocol;

void fail(const char* what) { throw std::logic_error(std::string("v2 request: ") + what); }

void check(std::span<const uint8_t> data) {
  if (data.empty()) return;
  const auto format = (data[0] & 1) ? ilmarinen::git::ObjectFormat::sha256 : ilmarinen::git::ObjectFormat::sha1;
  const FetchLimits fetch_limits{.max_wants = 8, .max_haves = 8, .max_shallows = 8, .max_deepen_not = 4, .max_deepen = 100};
  PktLineReader packets;
  RequestReader requests({.max_lines = 64, .max_bytes = 4096});
  try {
    packets.feed(data.subspan(1));
    while (auto packet = packets.next()) {
      const auto result = requests.add(*packet);
      if (!result || std::holds_alternative<EndOfSession>(*result)) continue;
      const auto& request = std::get<CommandRequest>(*result);
      if (request.command == "ls-refs") {
        (void)parse_ls_refs(request.arguments, {.max_prefixes = 4});
      } else if (request.command == "fetch") {
        const auto fetch = parse_fetch(format, request.arguments, fetch_limits);
        if (fetch.wants.size() > 8 || fetch.haves.size() > 8 || fetch.shallows.size() > 8) fail("a fetch past its limits");
        if (fetch.deepen && *fetch.deepen > 100) fail("a deepen past its limit");
      }
    }
  } catch (const MalformedPacket&) {
  } catch (const ProtocolError&) {
  }
}

const dannan::fuzz::Registration registration("v2_request", check, [] {
  using namespace std::string_view_literals;
  return ilmarinen::fuzz::seeds({
      "\x00"
      "0014command=ls-refs\n0015agent=git/2.47.2\n00010009peel\n001bref-prefix refs/heads/\n0000"sv,
      "\x00"
      "0012command=fetch\n0001000ethin-pack\n0032want ce013625030ba8dba906f756967f9e9ca394464a\n0013deepen-since 5\n"
      "0015filter blob:none\n0009done\n0000"sv,
      "\x00"
      "0000"sv,
  });
});

}  // namespace
