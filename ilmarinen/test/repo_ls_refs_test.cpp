//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// upload-pack's ls-refs over a stored repository (repo/ls_refs.h;
// gitprotocol-v2, "ls-refs"): every ref the repository advertises, an
// annotated tag peeled to what it names when the client asks ("peel") and
// only then read, symref targets with "symrefs", the prefixes honoured.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ilmarinen/protocol/pkt_line.h"
#include "ilmarinen/repo/ls_refs.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::repo {
namespace {

using Repository = testing::StoredRepository;
const auto sha1 = git::ObjectFormat::sha1;

NodeId author(uint8_t n) {
  NodeId id;
  id.bytes.fill(n);
  return id;
}

RefSlot at(const git::ObjectId& id) { return write<RefValue>(std::nullopt, id, {author(1), 1}, 100); }

std::vector<std::string> lines_of(const std::string& bytes) {
  std::vector<std::string> out;
  protocol::PktLineReader reader;
  reader.feed(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
  while (auto packet = reader.next()) out.emplace_back(packet->kind == protocol::PacketKind::flush ? "<flush>" : std::string(packet->text()));
  return out;
}

struct Run {
  std::vector<std::string> lines;
  size_t reads = 0;
};

Run ls_refs(Repository& r, const std::vector<std::string>& arguments) {
  Run out;
  std::string bytes;
  const auto locator = r.locator();
  const Meta meta{sha1, "refs/heads/main"};
  const std::vector<std::pair<std::string, RefSlot>> refs{{"refs/heads/main", at(r.c3)}, {"refs/tags/v3", at(r.tag)}, {"refs/tags/light", at(r.c1)}};
  LsRefsCommand command(sha1, protocol::parse_ls_refs(arguments), meta, refs, locator, r.packs(), [&](std::string_view b) { bytes.append(b); });
  for (int round = 0; round < 100 && !command.finished(); ++round) {
    const auto ranges = command.requests();
    if (ranges.empty()) break;
    for (const auto& range : ranges) {
      ++out.reads;
      command.supply(range, std::span<const uint8_t>(r.pack).subspan(range.offset, range.length));
    }
  }
  EXPECT_TRUE(command.finished());
  out.lines = lines_of(bytes);
  return out;
}

TEST(LsRefsTest, EveryRefInNameOrderAfterHead) {
  Repository r;
  const auto run = ls_refs(r, {});
  EXPECT_EQ(run.lines, (std::vector<std::string>{r.c3.hex() + " HEAD", r.c3.hex() + " refs/heads/main", r.c1.hex() + " refs/tags/light",
                                                 r.tag.hex() + " refs/tags/v3", "<flush>"}));
  EXPECT_EQ(run.reads, 0u);
}

TEST(LsRefsTest, AnAnnotatedTagIsPeeledWhenAskedWithSymrefTargets) {
  Repository r;
  const auto run = ls_refs(r, {"symrefs", "peel"});
  EXPECT_EQ(run.lines, (std::vector<std::string>{r.c3.hex() + " HEAD symref-target:refs/heads/main", r.c3.hex() + " refs/heads/main",
                                                 r.c1.hex() + " refs/tags/light", r.tag.hex() + " refs/tags/v3 peeled:" + r.c3.hex(), "<flush>"}));
  EXPECT_GT(run.reads, 0u);
}

TEST(LsRefsTest, OnlyTheRefsUnderAPrefix) {
  Repository r;
  const auto run = ls_refs(r, {"peel", "ref-prefix refs/tags/"});
  EXPECT_EQ(run.lines, (std::vector<std::string>{r.c1.hex() + " refs/tags/light", r.tag.hex() + " refs/tags/v3 peeled:" + r.c3.hex(), "<flush>"}));
}

// Protocol v0's advertisement from the same view (gitprotocol-pack,
// "Reference Discovery"): every annotated tag peeled, its "^{}" line after it.
TEST(LsRefsTest, TheV0AdvertisementPeelsEveryAnnotatedTag) {
  Repository r;
  std::string bytes;
  const auto locator = r.locator();
  const Meta meta{sha1, "refs/heads/main"};
  const std::vector<std::pair<std::string, RefSlot>> refs{{"refs/heads/main", at(r.c3)}, {"refs/tags/v3", at(r.tag)}, {"refs/tags/light", at(r.c1)}};
  protocol::V0Capabilities capabilities;
  capabilities.agent = "ilmarinen/test";
  capabilities.stateless = true;
  LsRefsCommand command(sha1, capabilities, false, meta, refs, locator, r.packs(), [&](std::string_view b) { bytes.append(b); });
  r.run(command);
  ASSERT_TRUE(command.finished());
  const std::vector<protocol::LsRefsEntry> expected{{"HEAD", r.c3, "refs/heads/main", std::nullopt},
                                                    {"refs/heads/main", r.c3, std::nullopt, std::nullopt},
                                                    {"refs/tags/light", r.c1, std::nullopt, std::nullopt},
                                                    {"refs/tags/v3", r.tag, std::nullopt, r.c3}};
  EXPECT_EQ(bytes, protocol::encode_v0_advertisement(expected, capabilities, false));
}

}  // namespace
}  // namespace ilmarinen::repo
