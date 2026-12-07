//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// upload-pack's v0 request as a client sends it: pkt-lines of wants (the
// first with its capabilities), shallow, deepen and filter lines, a flush,
// then haves ended by a flush or "done". Only MalformedPacket and
// ProtocolError may escape, and a request that is read is within its limits,
// with no deepen of 0 and no deepen beside deepen-since or deepen-not. The
// same bytes are read over a stateful connection too: the needs as the
// request, then rounds of haves (HavesReader), bounded over every round, none
// after "done".

#include <span>
#include <stdexcept>
#include <string>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/fuzz/seeds.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/upload_pack.h"

namespace {

using namespace ilmarinen::protocol;

void fail(const char* what) { throw std::logic_error(std::string("upload request: ") + what); }

void read(std::span<const uint8_t> data, bool stateless) {
  const FetchLimits limits{.max_wants = 8, .max_haves = 8, .max_shallows = 8, .max_deepen_not = 4, .max_deepen = infinite_depth};
  PktLineReader packets;
  V0Capabilities advertised;
  advertised.agent = "ilmarinen";
  advertised.stateless = stateless;
  UploadRequestReader reader(advertised, limits);
  HavesReader rounds(advertised.format, limits);
  bool needs_read = false;
  size_t haves = 0;
  try {
    packets.feed(data);
    while (auto packet = packets.next()) {
      if (needs_read) {
        const bool ended = rounds.ended();
        const auto round = rounds.add(*packet);
        if (ended) fail("a round after done");
        if (round) haves += round->haves.size();
        if (haves > 8) fail("haves past their limit over the rounds");
        continue;
      }
      const auto request = reader.add(*packet);
      if (!request) continue;
      if (request->stateful == stateless) fail("a request marked for the other kind of connection");
      if (request->stateful && (!request->arguments.haves.empty() || request->arguments.done || request->no_done)) fail("a stateful request with haves");
      needs_read = request->stateful;
      const auto& a = request->arguments;
      if (a.wants.size() > 8 || a.haves.size() > 8 || a.shallows.size() > 8 || a.deepen_not.size() > 4) fail("a request past its limits");
      if (a.deepen && (*a.deepen == 0 || a.deepen_since || !a.deepen_not.empty())) fail("a deepen it should have refused");
    }
  } catch (const MalformedPacket&) {
  } catch (const ProtocolError&) {
  }
}

void check(std::span<const uint8_t> data) {
  read(data, true);
  read(data, false);
}

const dannan::fuzz::Registration registration("upload_request", check, [] {
  using namespace std::string_view_literals;
  return ilmarinen::fuzz::seeds({
      // 5 + 40 + 41 of capabilities + LF = 87, and 4: 0x5b. A have: 46 and 4, 0x32.
      "005bwant ce013625030ba8dba906f756967f9e9ca394464a multi_ack_detailed no-done side-band-64k\n0000"
      "0032have 4b825dc642cb6eb9a060e54bf8d69288fbee4904\n0009done\n"sv,
      "0032want ce013625030ba8dba906f756967f9e9ca394464a\n000ddeepen 1\n00000000"sv,
      "0000"sv,
  });
});

}  // namespace
