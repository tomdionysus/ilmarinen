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

TEST(LsRefs, AnUnbornHeadOnlyWhenAsked) {
  const std::vector<LsRefsEntry> empty{{"HEAD", std::nullopt, "refs/heads/main", std::nullopt}};
  EXPECT_EQ(encode_ls_refs(empty, {}), encode_flush());
  LsRefsArguments arguments;
  arguments.unborn = true;
  arguments.symrefs = true;
  EXPECT_EQ(encode_ls_refs(empty, arguments), encode_data("unborn HEAD symref-target:refs/heads/main\n") + encode_flush());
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
