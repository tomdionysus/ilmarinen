//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A push's request as a client sends it to receive-pack: pkt-lines of
// shallow lines, commands and push options. Only MalformedPacket and
// ProtocolError may escape, and a request that is read holds only valid
// refs, distinct, within its limits.

#include <set>
#include <span>
#include <stdexcept>
#include <string>

#include "dannan/fuzz/fuzz.h"
#include "ilmarinen/fuzz/seeds.h"
#include "ilmarinen/git/ref_name.h"
#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/protocol/receive_pack.h"

namespace {

using namespace ilmarinen::protocol;

void fail(const char* what) { throw std::logic_error(std::string("push request: ") + what); }

void check(std::span<const uint8_t> data) {
  PktLineReader packets;
  PushReader push({ilmarinen::git::ObjectFormat::sha1, "ilmarinen", true, true},
                  {.max_commands = 8, .max_shallows = 8, .max_options = 4, .max_option_bytes = 64});
  try {
    packets.feed(data);
    while (auto packet = packets.next()) {
      const auto request = push.add(*packet);
      if (!request) continue;
      if (request->commands.size() > 8 || request->push_options.size() > 4) fail("a request past its limits");
      std::set<std::string> refs;
      for (const auto& command : request->commands) {
        if (!ilmarinen::git::valid_ref_name(command.ref) || !refs.insert(command.ref).second) fail("a command with a ref it should have refused");
        if (command.is_create() && command.is_delete()) fail("a command with neither id");
      }
      (void)encode_report_status(std::nullopt, {{request->commands.empty() ? "refs/heads/x" : request->commands[0].ref, "x", {}, {}, {}, false}}, true);
    }
  } catch (const MalformedPacket&) {
  } catch (const ProtocolError&) {
  }
}

const dannan::fuzz::Registration registration("push_request", check, [] {
  using namespace std::string_view_literals;
  return ilmarinen::fuzz::seeds({
      // 40 + 1 + 40 + 1 + 15 + NUL + 60 of capabilities + LF = 159, and 4: 0xa3.
      "00a3ce013625030ba8dba906f756967f9e9ca394464a 4b825dc642cb6eb9a060e54bf8d69288fbee4904 refs/heads/main\0report-status-v2 side-band-64k "
      "push-options agent=git/2.47.2\n0000000cci.skip\n0000"sv,
      "0000"sv,
  });
});

}  // namespace
