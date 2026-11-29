//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// receive-pack (gitprotocol-pack, "Pushing Data To a Server", "Report
// Status"; gitprotocol-capabilities): the advertisement, its first line's
// capabilities after a NUL, or "capabilities^{}" with no refs; the client's
// shallow lines and commands, capabilities after a NUL on the first command;
// push options after a flush when push-options is used; report-status's
// "unpack" line, "ok <ref>" and "ng <ref> <reason>"; report-status-v2's
// "option refname", "option old-oid", "option new-oid", "option
// forced-update".

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ilmarinen/protocol/receive_pack.h"

namespace ilmarinen::protocol {
namespace {

const auto sha1 = git::ObjectFormat::sha1;
const std::string a = "ce013625030ba8dba906f756967f9e9ca394464a";
const std::string b = "4b825dc642cb6eb9a060e54bf8d69288fbee4904";
const std::string zero(40, '0');

git::ObjectId id(const std::string& hex) { return *git::ObjectId::from_hex(sha1, hex); }
Packet data(const std::string& text) { return {PacketKind::data, {text.begin(), text.end()}}; }
Packet flush() { return {PacketKind::flush, {}}; }

ReceivePackCapabilities advertised() { return {sha1, "ilmarinen/0.1.0", true, true}; }

TEST(ReceivePackAdvertisement, TheFirstRefCarriesTheCapabilities) {
  const auto text = encode_receive_pack_advertisement({{"refs/heads/main", id(a)}, {"refs/tags/v1", id(b)}}, advertised());
  const std::string caps =
      "report-status report-status-v2 delete-refs quiet atomic ofs-delta push-options side-band-64k object-format=sha1 agent=ilmarinen/0.1.0";
  const std::string first = a + " refs/heads/main" + std::string(1, '\0') + caps + "\n";
  const std::string second = b + " refs/tags/v1\n";
  EXPECT_EQ(text, encode_data(first) + encode_data(second) + encode_flush());
}

TEST(ReceivePackAdvertisement, WithNoRefsItAdvertisesCapabilitiesAlone) {
  auto capabilities = advertised();
  capabilities.push_options = false;
  capabilities.atomic = false;
  const auto text = encode_receive_pack_advertisement({}, capabilities);
  const std::string caps = "report-status report-status-v2 delete-refs quiet ofs-delta side-band-64k object-format=sha1 agent=ilmarinen/0.1.0";
  EXPECT_EQ(text, encode_data(zero + " capabilities^{}" + std::string(1, '\0') + caps + "\n") + encode_flush());
}

TEST(PushReader, ReadsShallowsCommandsAndCapabilities) {
  PushReader reader(advertised());
  EXPECT_FALSE(reader.add(data("shallow " + b + "\n")));
  EXPECT_FALSE(reader.add(data(a + " " + b + " refs/heads/main" + std::string(1, '\0') + "report-status-v2 side-band-64k atomic agent=git/2.47.2\n")));
  EXPECT_FALSE(reader.add(data(zero + " " + a + " refs/heads/new\n")));
  EXPECT_FALSE(reader.add(data(b + " " + zero + " refs/heads/old\n")));
  const auto request = reader.add(flush());
  ASSERT_TRUE(request);
  ASSERT_EQ(request->shallows.size(), 1u);
  ASSERT_EQ(request->commands.size(), 3u);
  EXPECT_EQ(request->commands[0].ref, "refs/heads/main");
  EXPECT_EQ(request->commands[0].old_id, id(a));
  EXPECT_TRUE(request->commands[1].is_create());
  EXPECT_TRUE(request->commands[2].is_delete());
  EXPECT_TRUE(request->uses("atomic"));
  EXPECT_TRUE(request->uses("report-status-v2"));
  EXPECT_FALSE(request->uses("quiet"));
  EXPECT_TRUE(request->expects_pack());
}

TEST(PushReader, OnlyDeletesExpectNoPack) {
  PushReader reader(advertised());
  reader.add(data(b + " " + zero + " refs/heads/old" + std::string(1, '\0') + "report-status delete-refs\n"));
  EXPECT_FALSE(reader.add(flush())->expects_pack());
}

TEST(PushReader, AFlushAloneIsAnEmptyPush) {
  PushReader reader(advertised());
  const auto request = reader.add(flush());
  ASSERT_TRUE(request);
  EXPECT_TRUE(request->commands.empty());
  EXPECT_FALSE(request->expects_pack());
}

TEST(PushReader, PushOptionsFollowTheirOwnFlush) {
  PushReader reader(advertised());
  reader.add(data(a + " " + b + " refs/heads/main" + std::string(1, '\0') + "report-status push-options\n"));
  EXPECT_FALSE(reader.add(flush()));
  EXPECT_FALSE(reader.add(data("ci.skip\n")));
  EXPECT_FALSE(reader.add(data("merge_request.create\n")));
  const auto request = reader.add(flush());
  ASSERT_TRUE(request);
  EXPECT_EQ(request->push_options, (std::vector<std::string>{"ci.skip", "merge_request.create"}));
}

TEST(PushReader, RefusesWhatReceivePackRefuses) {
  const std::vector<std::string> bad{
      a + " " + b + " main\n",                                                       // not a full ref name
      a + " " + b + " refs/heads/a..b\n",                                            // not a ref name at all
      zero + " " + zero + " refs/heads/main\n",                                      // neither old nor new
      a.substr(1) + " " + b + " refs/heads/main\n",                                  // a short id
      a + " " + b + "refs/heads/main\n",                                             // no space before the ref
      a + " " + b + " refs/heads/main" + std::string(1, '\0') + "push-cert=1234\n",  // a certificate, never advertised
      a + " " + b + " refs/heads/main" + std::string(1, '\0') + "frobnicate\n",      // a capability not advertised
      "push-cert" + std::string(1, '\0') + "report-status\n",                        // a push certificate
  };
  for (const auto& line : bad) {
    SCOPED_TRACE(line);
    PushReader reader(advertised());
    EXPECT_THROW(
        {
          reader.add(data(line));
          reader.add(flush());
        },
        ProtocolError);
  }
}

TEST(PushReader, RefusesAPushOptionNotAdvertisedAndTheSameRefTwice) {
  auto capabilities = advertised();
  capabilities.push_options = false;
  PushReader options(capabilities);
  EXPECT_THROW(options.add(data(a + " " + b + " refs/heads/main" + std::string(1, '\0') + "push-options\n")), ProtocolError);
  PushReader twice(advertised());
  twice.add(data(a + " " + b + " refs/heads/main\n"));
  EXPECT_THROW(twice.add(data(b + " " + a + " refs/heads/main\n")), ProtocolError);
}

TEST(PushReader, RefusesAPushPastItsLimits) {
  PushReader reader(advertised(), {.max_commands = 1, .max_shallows = 1, .max_options = 1, .max_option_bytes = 8});
  reader.add(data(a + " " + b + " refs/heads/main" + std::string(1, '\0') + "push-options\n"));
  EXPECT_THROW(reader.add(data(zero + " " + b + " refs/heads/two\n")), ProtocolError);
  PushReader options(advertised(), {.max_commands = 4, .max_shallows = 1, .max_options = 1, .max_option_bytes = 8});
  options.add(data(a + " " + b + " refs/heads/main" + std::string(1, '\0') + "push-options\n"));
  options.add(flush());
  EXPECT_THROW(options.add(data("much-too-long\n")), ProtocolError);
  PushReader count(advertised(), {.max_commands = 4, .max_shallows = 1, .max_options = 1, .max_option_bytes = 8});
  count.add(data(a + " " + b + " refs/heads/main" + std::string(1, '\0') + "push-options\n"));
  count.add(flush());
  count.add(data("one\n"));
  EXPECT_THROW(count.add(data("two\n")), ProtocolError);
}

TEST(ReportStatus, OkAndNgAsTheDocumentationShows) {
  const auto text = encode_report_status(
      std::nullopt, {{"refs/heads/main", std::nullopt, {}, {}, {}, false}, {"refs/heads/b", "non-fast-forward", {}, {}, {}, false}}, false);
  EXPECT_EQ(text, encode_data("unpack ok\n") + encode_data("ok refs/heads/main\n") + encode_data("ng refs/heads/b non-fast-forward\n") + encode_flush());
  EXPECT_EQ(encode_report_status("index-pack failed", {}, false), encode_data("unpack index-pack failed\n") + encode_flush());
}

TEST(ReportStatus, V2AddsItsOptionLines) {
  RefResult result{"refs/for/main", std::nullopt, "refs/heads/main", id(a), id(b), true};
  const auto text = encode_report_status(std::nullopt, {result}, true);
  EXPECT_EQ(text, encode_data("unpack ok\n") + encode_data("ok refs/for/main\n") + encode_data("option refname refs/heads/main\n") +
                      encode_data("option old-oid " + a + "\n") + encode_data("option new-oid " + b + "\n") + encode_data("option forced-update\n") +
                      encode_flush());
}

}  // namespace
}  // namespace ilmarinen::protocol
