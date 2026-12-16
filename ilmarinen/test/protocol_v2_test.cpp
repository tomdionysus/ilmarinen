//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Protocol v2's requests and the arguments of ls-refs and fetch
// (gitprotocol-v2, "Command Request", "ls-refs", "fetch"), and partial
// clone's filter specifications (git-rev-list(1), "--filter"). A request is
// "command=<name>", capability lines, a delimiter, arguments, a flush; a flush
// alone ends the session. upload-pack refuses an argument it does not know,
// and refuses deepen with deepen-since or deepen-not ("cannot be used
// together", upload-pack.c).

#include <gtest/gtest.h>

#include <string>
#include <variant>
#include <vector>

#include "ilmarinen/protocol/v2.h"

namespace ilmarinen::protocol {
namespace {

Packet data(std::string_view text) { return {PacketKind::data, {text.begin(), text.end()}}; }
Packet flush() { return {PacketKind::flush, {}}; }
Packet delim() { return {PacketKind::delim, {}}; }

const std::string want = "ce013625030ba8dba906f756967f9e9ca394464a";
const std::string have = "4b825dc642cb6eb9a060e54bf8d69288fbee4904";

TEST(ProtocolV2Request, AssemblesACommandItsCapabilitiesAndArguments) {
  RequestReader reader;
  EXPECT_FALSE(reader.add(data("command=ls-refs\n")));
  EXPECT_FALSE(reader.add(data("agent=git/2.47.2\n")));
  EXPECT_FALSE(reader.add(data("object-format=sha1\n")));
  EXPECT_FALSE(reader.add(delim()));
  EXPECT_FALSE(reader.add(data("peel\n")));
  EXPECT_FALSE(reader.add(data("ref-prefix refs/heads/\n")));
  const auto done = reader.add(flush());
  ASSERT_TRUE(done);
  const auto& request = std::get<CommandRequest>(*done);
  EXPECT_EQ(request.command, "ls-refs");
  ASSERT_EQ(request.capabilities.size(), 2u);
  EXPECT_EQ(request.capability("agent"), "git/2.47.2");
  EXPECT_EQ(request.capability("object-format"), "sha1");
  EXPECT_FALSE(request.capability("session-id"));
  EXPECT_EQ(request.arguments, (std::vector<std::string>{"peel", "ref-prefix refs/heads/"}));
}

TEST(ProtocolV2Request, ARequestWithNoArgumentsNeedsNoDelimiter) {
  RequestReader reader;
  reader.add(data("command=ls-refs"));
  const auto done = reader.add(flush());
  ASSERT_TRUE(done);
  EXPECT_TRUE(std::get<CommandRequest>(*done).arguments.empty());
}

TEST(ProtocolV2Request, AFlushAloneEndsTheSessionAndTheReaderGoesOn) {
  RequestReader reader;
  EXPECT_TRUE(std::holds_alternative<EndOfSession>(*reader.add(flush())));
  reader.add(data("command=fetch\n"));
  EXPECT_EQ(std::get<CommandRequest>(*reader.add(flush())).command, "fetch");
}

TEST(ProtocolV2Request, RefusesMalformedRequests) {
  {
    RequestReader reader;
    EXPECT_THROW(reader.add(data("agent=git\n")), ProtocolError);
  }
  {
    RequestReader reader;
    EXPECT_THROW(reader.add(delim()), ProtocolError);
  }
  {
    RequestReader reader;
    reader.add(data("command=fetch\n"));
    reader.add(delim());
    EXPECT_THROW(reader.add(delim()), ProtocolError);
  }
  {
    RequestReader reader;
    reader.add(data("command=fetch\n"));
    EXPECT_THROW(reader.add(Packet{PacketKind::response_end, {}}), ProtocolError);
  }
  {
    RequestReader reader;
    EXPECT_THROW(reader.add(data("command=\n")), ProtocolError);
  }
}

TEST(ProtocolV2Request, RefusesARequestPastItsLimits) {
  RequestReader reader({.max_lines = 3, .max_bytes = 1024});
  reader.add(data("command=fetch\n"));
  reader.add(delim());
  reader.add(data("done\n"));
  reader.add(data("done\n"));
  EXPECT_THROW(reader.add(data("done\n")), ProtocolError);
  RequestReader small({.max_lines = 100, .max_bytes = 20});
  small.add(data("command=fetch\n"));
  EXPECT_THROW(small.add(data("agent=something-long\n")), ProtocolError);
}

TEST(ProtocolV2LsRefs, ParsesEveryArgument) {
  const auto parsed = parse_ls_refs({"symrefs", "peel", "unborn", "ref-prefix refs/heads/", "ref-prefix refs/tags/"});
  EXPECT_TRUE(parsed.symrefs);
  EXPECT_TRUE(parsed.peel);
  EXPECT_TRUE(parsed.unborn);
  EXPECT_EQ(parsed.prefixes, (std::vector<std::string>{"refs/heads/", "refs/tags/"}));
}

TEST(ProtocolV2LsRefs, RefusesWhatItDoesNotKnow) { EXPECT_THROW(parse_ls_refs({"peel", "sort"}), ProtocolError); }

// The arguments of an ls-refs with `prefixes` ref-prefix lines between "peel" and "symrefs".
std::vector<std::string> ls_refs_arguments(RequestLimits limits, size_t prefixes) {
  RequestReader reader(limits);
  reader.add(data("command=ls-refs\n"));
  reader.add(delim());
  reader.add(data("peel\n"));
  for (size_t i = 0; i < prefixes; ++i) {
    const auto line = "ref-prefix refs/heads/" + std::to_string(i) + "\n";
    reader.add(data(std::string_view(line)));
  }
  reader.add(data("symrefs\n"));
  return std::get<CommandRequest>(*reader.add(flush())).arguments;
}

// git's upload-pack (ls-refs.c, TOO_MANY_PREFIXES): at its bound it forgets
// the prefixes and lists every ref, which the client narrows for itself.
TEST(ProtocolV2LsRefs, AtTheBoundOnPrefixesEveryRefIsAskedFor) {
  const std::vector<std::string> every{"peel", "symrefs"};
  EXPECT_EQ(ls_refs_arguments({.max_prefixes = 3}, 2), (std::vector<std::string>{"peel", "ref-prefix refs/heads/0", "ref-prefix refs/heads/1", "symrefs"}));
  EXPECT_EQ(ls_refs_arguments({.max_prefixes = 3}, 3), every);
  EXPECT_EQ(ls_refs_arguments({.max_prefixes = 3}, 50), every);
}

TEST(ProtocolV2LsRefs, TheNextRequestCountsItsPrefixesAfresh) {
  RequestReader reader({.max_prefixes = 2});
  for (const size_t prefixes : {size_t{2}, size_t{1}}) {
    reader.add(data("command=ls-refs\n"));
    reader.add(delim());
    for (size_t i = 0; i < prefixes; ++i) reader.add(data("ref-prefix refs/tags/\n"));
    EXPECT_EQ(std::get<CommandRequest>(*reader.add(flush())).arguments.size(), prefixes == 2 ? 0u : 1u);
  }
}

TEST(ProtocolV2LsRefs, GitsOwnBoundIsTheDefault) {
  EXPECT_EQ(ls_refs_arguments({}, 65535).size(), 65537u);
  EXPECT_EQ(ls_refs_arguments({}, 65536).size(), 2u);
}

TEST(ProtocolV2LsRefs, PrefixesNeverRefuseARequestByItsLinesOrBytes) {
  EXPECT_EQ(ls_refs_arguments({.max_lines = 3}, 10).size(), 12u);
  EXPECT_EQ(ls_refs_arguments({.max_bytes = 100}, 50).size(), 2u);
}

TEST(ProtocolV2Fetch, ParsesEveryArgument) {
  const auto parsed = parse_fetch(git::ObjectFormat::sha1,
                                  {"want " + want, "want-ref refs/heads/main", "have " + have, "done", "thin-pack", "no-progress", "include-tag", "ofs-delta",
                                   "sideband-all", "wait-for-done", "shallow " + have, "deepen 3", "deepen-relative", "filter blob:none"});
  ASSERT_EQ(parsed.wants.size(), 1u);
  EXPECT_EQ(parsed.wants[0].hex(), want);
  EXPECT_EQ(parsed.want_refs, std::vector<std::string>{"refs/heads/main"});
  ASSERT_EQ(parsed.haves.size(), 1u);
  EXPECT_TRUE(parsed.done && parsed.thin_pack && parsed.no_progress && parsed.include_tag && parsed.ofs_delta && parsed.sideband_all && parsed.wait_for_done);
  ASSERT_EQ(parsed.shallows.size(), 1u);
  EXPECT_EQ(parsed.deepen, 3u);
  EXPECT_TRUE(parsed.deepen_relative);
  ASSERT_EQ(parsed.filter.size(), 1u);
  EXPECT_EQ(parsed.filter[0].kind, Filter::Kind::blob_none);
}

TEST(ProtocolV2Fetch, DeepenSinceAndNotAreParsed) {
  const auto parsed = parse_fetch(git::ObjectFormat::sha1, {"want " + want, "deepen-since 1700000000", "deepen-not refs/tags/v1"});
  EXPECT_EQ(parsed.deepen_since, 1700000000);
  EXPECT_EQ(parsed.deepen_not, std::vector<std::string>{"refs/tags/v1"});
}

// `git fetch --unshallow` asks for git's INFINITE_DEPTH (shallow.h), 0x7fffffff.
TEST(ProtocolV2Fetch, UnshallowsInfiniteDepthIsTaken) {
  const auto parsed = parse_fetch(git::ObjectFormat::sha1, {"want " + want, "deepen 2147483647"});
  EXPECT_EQ(parsed.deepen, infinite_depth);
  EXPECT_EQ(infinite_depth, 0x7fffffffu);
  EXPECT_THROW(parse_fetch(git::ObjectFormat::sha1, {"deepen 2147483648"}), ProtocolError);
}

TEST(ProtocolV2Fetch, RefusesWhatUploadPackRefuses) {
  const auto sha1 = git::ObjectFormat::sha1;
  EXPECT_THROW(parse_fetch(sha1, {"want " + want.substr(1)}), ProtocolError);
  EXPECT_THROW(parse_fetch(git::ObjectFormat::sha256, {"want " + want}), ProtocolError);
  EXPECT_THROW(parse_fetch(sha1, {"have zz"}), ProtocolError);
  EXPECT_THROW(parse_fetch(sha1, {"deepen x"}), ProtocolError);
  EXPECT_THROW(parse_fetch(sha1, {"deepen 0"}), ProtocolError);
  EXPECT_THROW(parse_fetch(sha1, {"deepen-since soon"}), ProtocolError);
  EXPECT_THROW(parse_fetch(sha1, {"deepen 1", "deepen-since 5"}), ProtocolError);
  EXPECT_THROW(parse_fetch(sha1, {"deepen 1", "deepen-not refs/heads/a"}), ProtocolError);
  EXPECT_THROW(parse_fetch(sha1, {"packfile-uris https"}), ProtocolError);
  EXPECT_THROW(parse_fetch(sha1, {"want-ref bad..name"}), ProtocolError);
  EXPECT_THROW(parse_fetch(sha1, {"filter blob:none", "filter tree:0"}), ProtocolError);
  EXPECT_THROW(parse_fetch(sha1, {"want " + want, "want " + want}, {.max_wants = 1}), ProtocolError);
  EXPECT_THROW(parse_fetch(sha1, {"deepen 11"}, {.max_deepen = 10}), ProtocolError);
}

TEST(ProtocolV2Filter, ParsesEveryKindItServes) {
  EXPECT_EQ(parse_filter("blob:none")[0].kind, Filter::Kind::blob_none);
  const auto limit = parse_filter("blob:limit=1k");
  EXPECT_EQ(limit[0].kind, Filter::Kind::blob_limit);
  EXPECT_EQ(limit[0].value, 1024u);
  EXPECT_EQ(parse_filter("blob:limit=2m")[0].value, 2u << 20);
  EXPECT_EQ(parse_filter("blob:limit=3g")[0].value, uint64_t{3} << 30);
  EXPECT_EQ(parse_filter("blob:limit=500")[0].value, 500u);
  const auto tree = parse_filter("tree:0");
  EXPECT_EQ(tree[0].kind, Filter::Kind::tree_depth);
  EXPECT_EQ(tree[0].value, 0u);
  const auto type = parse_filter("object:type=commit");
  EXPECT_EQ(type[0].kind, Filter::Kind::object_type);
  EXPECT_EQ(type[0].type, git::ObjectType::commit);
}

TEST(ProtocolV2Filter, CombineIsPercentEncodedPartsJoinedByPlus) {
  // git encodes each part's reserved characters: "blob:limit=1k" stays, "+" would be %2B.
  const auto combined = parse_filter("combine:blob:none+tree:3");
  ASSERT_EQ(combined.size(), 2u);
  EXPECT_EQ(combined[0].kind, Filter::Kind::blob_none);
  EXPECT_EQ(combined[1].kind, Filter::Kind::tree_depth);
  EXPECT_EQ(combined[1].value, 3u);
  EXPECT_EQ(parse_filter("combine:object%3Atype%3Dtag+blob:none")[0].type, git::ObjectType::tag);
}

TEST(ProtocolV2Filter, RefusesWhatItDoesNotServe) {
  for (const auto* spec : {"sparse:oid=main:.sparse", "blob", "blob:limit=", "blob:limit=1t", "blob:limit=x", "tree:", "tree:-1", "object:type=thing",
                           "combine:", "combine:blob:none+", "combine:combine:blob:none", "nothing", "blob:limit=99999999999999999999"}) {
    SCOPED_TRACE(spec);
    EXPECT_THROW(parse_filter(spec), ProtocolError);
  }
}

}  // namespace
}  // namespace ilmarinen::protocol
