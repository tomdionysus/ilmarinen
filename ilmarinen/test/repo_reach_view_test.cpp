//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A reachability index bound to its multi-pack index (repo/reach_view.h;
// design, section 4.5): an object's position and the object at a position
// agree through the order; a position's commit and bitmap are found; and an
// index that does not fit the multi-pack index is refused: another name,
// format or count, a commit or tree of another type, a bitmap at neither a
// commit nor a tag.

#include <gtest/gtest.h>

#include <vector>

#include "ilmarinen/repo/reach_view.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectFormat;
using git::ObjectType;

git::ObjectId id(uint8_t first) {
  std::vector<uint8_t> raw(20, 0x22);
  raw[0] = first;
  return *git::ObjectId::from_raw(ObjectFormat::sha1, raw);
}

const git::PackName midx_name{9, 9};
const git::PackName pack_name{1};

// Entries in id order: 0x10 commit c0, 0x20 tree t0, 0x30 commit c1,
// 0x40 tree t1, 0x50 blob.
git::PackIndex midx() {
  const std::vector<git::IndexEntry> entries{{id(0x10), ObjectType::commit, 200, 0, 12},
                                             {id(0x20), ObjectType::tree, 30, 0, 300},
                                             {id(0x30), ObjectType::commit, 210, 0, 400},
                                             {id(0x40), ObjectType::tree, 31, 0, 700},
                                             {id(0x50), ObjectType::blob, 5, 0, 800}};
  return git::PackIndex::parse(git::encode_multi_pack_index(ObjectFormat::sha1, std::vector<git::PackName>{pack_name}, entries));
}

// Positions, by offset: c0 0 (entry 0), t0 1 (entry 1), c1 2 (entry 2),
// t1 3 (entry 3), blob 4 (entry 4); but stored in another order to prove
// the inverse: the blob first.
ReachIndex index() {
  ReachIndex out;
  out.midx = midx_name;
  out.order = {4, 0, 1, 2, 3};  // blob, c0, t0, c1, t1
  out.commits = {{1, 2, 1, 100, {}}, {3, 4, 2, 200, {0}}};
  Bitmap reach(5);
  for (uint32_t at : {1, 2, 3, 4}) reach.set(at);
  out.bitmaps = {{3, encode_bitmap(reach)}};
  return out;
}

TEST(ReachViewTest, PositionsObjectsCommitsAndBitmapsAgreeThroughTheOrder) {
  const auto pack_index = midx();
  const ReachView view(index(), &pack_index, midx_name);
  EXPECT_EQ(view.objects(), 5u);
  EXPECT_EQ(view.position(id(0x50)), 0u);
  EXPECT_EQ(view.position(id(0x30)), 3u);
  EXPECT_FALSE(view.position(id(0x60)));
  for (uint32_t at = 0; at < view.objects(); ++at) EXPECT_EQ(view.position(view.object(at).id), at);
  EXPECT_EQ(view.object(1).type, ObjectType::commit);
  EXPECT_THROW(view.object(5), std::out_of_range);
  EXPECT_EQ(view.commit_at(3), 1u);
  EXPECT_EQ(view.commit_at(1), 0u);
  EXPECT_FALSE(view.commit_at(2));
  ASSERT_TRUE(view.bitmap(3));
  EXPECT_EQ(view.bitmap(3)->positions(), (std::vector<uint32_t>{1, 2, 3, 4}));
  EXPECT_FALSE(view.bitmap(1));
}

TEST(ReachViewTest, AnIndexThatDoesNotFitItsMultiPackIndexIsRefused) {
  const auto pack_index = midx();
  const auto refused = [&](ReachIndex bad) { EXPECT_THROW(ReachView(std::move(bad), &pack_index, midx_name), MalformedReach); };
  EXPECT_THROW(ReachView(index(), &pack_index, git::PackName{8}), MalformedReach);
  auto bad = index();
  bad.format = ObjectFormat::sha256;
  refused(bad);
  bad = index();
  bad.order = {3, 0, 1, 2};
  bad.commits[1] = {3, 0, 2, 200, {0}};
  bad.bitmaps.clear();
  refused(bad);
  // c1's position is a tree.
  bad = index();
  bad.commits[1].position = 4;
  bad.commits[1].tree = 2;
  bad.bitmaps.clear();
  refused(bad);
  // c0's tree is the blob.
  bad = index();
  bad.commits[0].tree = 0;
  refused(bad);
  // A bitmap at a tree.
  bad = index();
  bad.bitmaps[0].position = 2;
  refused(bad);
  EXPECT_THROW(ReachView(index(), nullptr, midx_name), std::invalid_argument);
  const auto single = git::PackIndex::parse(git::encode_pack_index(ObjectFormat::sha1, git::PackBytes{1000, 1000, {pack_name}}, {}));
  EXPECT_THROW(ReachView(index(), &single, midx_name), std::invalid_argument);
}

}  // namespace
}  // namespace ilmarinen::repo
