//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// upload-pack's v2 answers (gitprotocol-v2, "Capability Advertisement",
// "ls-refs"; gitprotocol-pack, side-band-64k): the advertisement's lines;
// ls-refs' "<oid> <refname>" with " symref-target:<target>" and
// " peeled:<oid>" as asked, "unborn <refname>" for an unborn ref only when
// asked, and only refs under a requested prefix; side-band packets of one
// band byte and at most 65515 bytes of data.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ilmarinen/protocol/response.h"

namespace ilmarinen::protocol {
namespace {

const std::string a = "ce013625030ba8dba906f756967f9e9ca394464a";
const std::string b = "4b825dc642cb6eb9a060e54bf8d69288fbee4904";
git::ObjectId id(const std::string& hex) { return *git::ObjectId::from_hex(git::ObjectFormat::sha1, hex); }

TEST(V2Advertisement, ListsWhatTheServerServes) {
  EXPECT_EQ(encode_v2_advertisement({git::ObjectFormat::sha256, "ilmarinen/0.1.0"}),
            encode_data("version 2\n") + encode_data("agent=ilmarinen/0.1.0\n") + encode_data("ls-refs=unborn\n") +
                encode_data("fetch=shallow wait-for-done filter\n") + encode_data("server-option\n") + encode_data("object-format=sha256\n") + encode_flush());
}

std::vector<LsRefsEntry> refs() {
  return {
      {"HEAD", id(a), "refs/heads/main", std::nullopt},
      {"refs/heads/main", id(a), std::nullopt, std::nullopt},
      {"refs/tags/v1", id(b), std::nullopt, id(a)},
  };
}

TEST(LsRefs, PlainNamesAndIds) {
  EXPECT_EQ(encode_ls_refs(refs(), {}),
            encode_data(a + " HEAD\n") + encode_data(a + " refs/heads/main\n") + encode_data(b + " refs/tags/v1\n") + encode_flush());
}

TEST(LsRefs, SymrefsAndPeelWhenAsked) {
  LsRefsArguments arguments;
  arguments.symrefs = true;
  arguments.peel = true;
  EXPECT_EQ(encode_ls_refs(refs(), arguments), encode_data(a + " HEAD symref-target:refs/heads/main\n") + encode_data(a + " refs/heads/main\n") +
                                                   encode_data(b + " refs/tags/v1 peeled:" + a + "\n") + encode_flush());
}

TEST(LsRefs, OnlyRefsUnderARequestedPrefix) {
  LsRefsArguments arguments;
  arguments.prefixes = {"refs/tags/", "HEAD"};
  EXPECT_EQ(encode_ls_refs(refs(), arguments), encode_data(a + " HEAD\n") + encode_data(b + " refs/tags/v1\n") + encode_flush());
}

// Whichever order they come in, and where one begins another or is there twice.
TEST(LsRefs, ARefIsListedWhenAnyPrefixBeginsItsName) {
  std::vector<LsRefsEntry> entries;
  for (const char* name : {"HEAD", "refs/heads/a", "refs/heads/ab", "refs/heads/ac", "refs/heads/b", "refs/heads/b/c", "refs/tags/v1"})
    entries.push_back({name, id(a), std::nullopt, std::nullopt});
  const auto listed = [&](std::vector<std::string> prefixes) {
    LsRefsArguments arguments;
    arguments.prefixes = std::move(prefixes);
    return encode_ls_refs(entries, arguments);
  };
  const auto line = [](const std::string& name) { return encode_data(a + " " + name + "\n"); };
  EXPECT_EQ(listed({"refs/heads/b", "refs/heads/a", "refs/heads/ab", "refs/heads/a"}),
            line("refs/heads/a") + line("refs/heads/ab") + line("refs/heads/ac") + line("refs/heads/b") + line("refs/heads/b/c") + encode_flush());
  EXPECT_EQ(listed({"refs/heads/ab", "refs/heads/b/", "HEADS", "refs/tags/v10"}), line("refs/heads/ab") + line("refs/heads/b/c") + encode_flush());
  EXPECT_EQ(listed({"refs/zzz", ""}), listed({}));
}

TEST(LsRefs, AnUnbornHeadOnlyWhenAsked) {
  const std::vector<LsRefsEntry> empty{{"HEAD", std::nullopt, "refs/heads/main", std::nullopt}};
  EXPECT_EQ(encode_ls_refs(empty, {}), encode_flush());
  LsRefsArguments arguments;
  arguments.unborn = true;
  arguments.symrefs = true;
  EXPECT_EQ(encode_ls_refs(empty, arguments), encode_data("unborn HEAD symref-target:refs/heads/main\n") + encode_flush());
}

// upload-pack's v0 and v1 advertisement (gitprotocol-pack, "Reference
// Discovery"; gitprotocol-capabilities): the first ref's line carries the
// capabilities after a NUL, HEAD's branch as "symref=HEAD:<branch>"; an
// annotated tag's line is followed by "<peeled> <name>^{}"; with no refs, or
// only an unborn HEAD, one "<zero id> capabilities^{}" line; "version 1"
// first when the client asked for it; "no-done" only over a stateless
// exchange.
const std::string v0_caps = "thin-pack side-band-64k ofs-delta shallow deepen-since deepen-not deepen-relative no-progress include-tag multi_ack_detailed";

TEST(V0Advertisement, TheFirstRefCarriesTheCapabilitiesAndTagsArePeeled) {
  EXPECT_EQ(encode_v0_advertisement(refs(), {git::ObjectFormat::sha1, "ilmarinen/0.1.0", false}),
            encode_data(a + " HEAD" + std::string(1, '\0') + v0_caps + " symref=HEAD:refs/heads/main object-format=sha1 filter agent=ilmarinen/0.1.0\n") +
                encode_data(a + " refs/heads/main\n") + encode_data(b + " refs/tags/v1\n") + encode_data(a + " refs/tags/v1^{}\n") + encode_flush());
}

TEST(V0Advertisement, NoDoneOnlyOverAStatelessExchangeAndVersionOneWhenAsked) {
  const std::vector<LsRefsEntry> main{{"refs/heads/main", id(a), std::nullopt, std::nullopt}};
  EXPECT_EQ(encode_v0_advertisement(main, {git::ObjectFormat::sha1, "ilmarinen/0.1.0", true}, true),
            encode_data("version 1\n") +
                encode_data(a + " refs/heads/main" + std::string(1, '\0') + v0_caps + " no-done object-format=sha1 filter agent=ilmarinen/0.1.0\n") +
                encode_flush());
}

TEST(V0Advertisement, NoRefsOrAnUnbornHeadIsTheCapabilitiesLineAlone) {
  const std::string zero(40, '0');
  const std::string line = encode_data(zero + " capabilities^{}" + std::string(1, '\0') + v0_caps + " object-format=sha1 filter agent=ilmarinen/0.1.0\n");
  EXPECT_EQ(encode_v0_advertisement({}, {git::ObjectFormat::sha1, "ilmarinen/0.1.0", false}), line + encode_flush());
  const std::vector<LsRefsEntry> unborn{{"HEAD", std::nullopt, "refs/heads/main", std::nullopt}};
  EXPECT_EQ(encode_v0_advertisement(unborn, {git::ObjectFormat::sha1, "ilmarinen/0.1.0", false}), line + encode_flush());
}

// fetch's response sections (gitprotocol-v2, "fetch", "Response"):
// "acknowledgments" with "NAK" or "ACK <id>" lines and "ready"; a flush while
// negotiating, a delimiter before the pack; "shallow-info" with "shallow"
// and "unshallow"; "wanted-refs" with "<id> <refname>"; "packfile".

TEST(FetchResponse, NegotiationIsNakOrAcksThenAFlush) {
  EXPECT_EQ(encode_fetch_negotiation({}), encode_data("acknowledgments\n") + encode_data("NAK\n") + encode_flush());
  EXPECT_EQ(encode_fetch_negotiation({{id(a), id(b)}, false}),
            encode_data("acknowledgments\n") + encode_data("ACK " + a + "\n") + encode_data("ACK " + b + "\n") + encode_flush());
  EXPECT_THROW(encode_fetch_negotiation({{}, true}), std::invalid_argument);
}

TEST(FetchResponse, APackHeadHasEachSectionItWasAskedFor) {
  EXPECT_EQ(encode_fetch_pack_head(std::nullopt, std::nullopt, {}), encode_data("packfile\n"));
  const auto head = encode_fetch_pack_head(Acknowledgments{{id(a)}, true}, ShallowInfo{{id(a)}, {id(b)}}, {{id(b), "refs/heads/main"}});
  EXPECT_EQ(head, encode_data("acknowledgments\n") + encode_data("ACK " + a + "\n") + encode_data("ready\n") + encode_delim() + encode_data("shallow-info\n") +
                      encode_data("shallow " + a + "\n") + encode_data("unshallow " + b + "\n") + encode_delim() + encode_data("wanted-refs\n") +
                      encode_data(b + " refs/heads/main\n") + encode_delim() + encode_data("packfile\n"));
  EXPECT_THROW(encode_fetch_pack_head(Acknowledgments{{id(a)}, false}, std::nullopt, {}), std::invalid_argument);
}

TEST(Sideband, OneBandBytePerPacketAndAtMost65515Bytes) {
  const std::vector<uint8_t> small{'p', 'a', 'c', 'k'};
  EXPECT_EQ(encode_sideband(Band::data, small), encode_data(std::string("\1pack")));
  EXPECT_EQ(encode_sideband(Band::progress, std::vector<uint8_t>{'5', '%', '\n'}), encode_data(std::string("\2"
                                                                                                           "5%\n")));
  const std::vector<uint8_t> large(max_sideband_payload + 10, 'x');
  const auto framed = encode_sideband(Band::data, large);
  EXPECT_EQ(framed, encode_data(std::string(1, '\1') + std::string(max_sideband_payload, 'x')) + encode_data(std::string(1, '\1') + std::string(10, 'x')));
  EXPECT_EQ(encode_sideband(Band::error, {}), "");
}

}  // namespace
}  // namespace ilmarinen::protocol
