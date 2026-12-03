//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The reachability index built over stored packs (repo/reach_command.h;
// design, section 4.5): read through the object reader from the packs' bytes,
// it is the index the builder makes from the same objects handed to it
// whole, and every bitmap is what its object reaches; a tip no pack holds is
// refused.

#include <gtest/gtest.h>

#include <map>
#include <optional>
#include <set>
#include <span>
#include <vector>

#include "ilmarinen/git/object.h"
#include "ilmarinen/git/pack_index.h"
#include "ilmarinen/repo/reach_command.h"
#include "ilmarinen/repo/reach_view.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::repo {
namespace {

using git::ObjectFormat;
using git::ObjectId;

using Repository = testing::StoredRepository;

const git::PackName midx_name{9, 9, 9};

git::PackIndex midx_of(const Repository& r) {
  const auto packs = r.packs();
  return git::PackIndex::parse(git::multi_pack_index_of(ObjectFormat::sha1, packs));
}

ReachIndex built_directly(const Repository& r, const git::PackIndex& midx, const std::vector<ObjectId>& tips) {
  std::map<ObjectId, Looked> objects;
  for (const auto& [type, content] : r.objects) {
    std::vector<uint8_t> bytes(content.begin(), content.end());
    objects.emplace(git::object_id(ObjectFormat::sha1, type, bytes), Looked{type, bytes.size(), bytes});
  }
  ReachBuilder builder(&midx, midx_name, tips);
  for (int round = 0; round < 10000 && !builder.finished(); ++round)
    for (const auto& id : builder.requests()) builder.supply(id, objects.at(id));
  EXPECT_TRUE(builder.finished());
  return builder.index();
}

TEST(ReachCommandTest, TheIndexReadFromStoredPacksIsTheBuildersOwn) {
  Repository r;
  const auto midx = midx_of(r);
  const std::vector<ObjectId> tips{r.c3, r.orphan, r.late, r.tag2};
  const auto locator = r.locator();
  ReachCommand command(ObjectFormat::sha1, locator, r.packs(), &midx, midx_name, tips);
  r.run(command);
  ASSERT_TRUE(command.finished());
  EXPECT_EQ(command.index(), built_directly(r, midx, tips));

  const ReachView view(command.index(), &midx, midx_name);
  const auto reached = [&](const ObjectId& id) {
    std::set<ObjectId> out;
    const auto bitmap = view.bitmap(*view.position(id));
    for (uint32_t at = 0; at < view.objects(); ++at)
      if (bitmap->test(at)) out.insert(view.object(at).id);
    return out;
  };
  EXPECT_EQ(reached(r.c3), (std::set<ObjectId>{r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3}));
  EXPECT_EQ(reached(r.late), (std::set<ObjectId>{r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.old, r.late}));
  EXPECT_EQ(reached(r.tag2), (std::set<ObjectId>{r.blob1, r.blob2, r.blob3, r.t1, r.t2, r.t3, r.c1, r.c2, r.c3, r.tag, r.tag2}));
}

TEST(ReachCommandTest, ATipNoPackHoldsIsRefused) {
  Repository r;
  const auto midx = midx_of(r);
  const auto absent = git::object_id(ObjectFormat::sha1, git::ObjectType::commit, std::vector<uint8_t>{'x'});
  const auto locator = r.locator();
  EXPECT_THROW(
      {
        ReachCommand command(ObjectFormat::sha1, locator, r.packs(), &midx, midx_name, {r.c3, absent});
        r.run(command);
      },
      ReachBuildError);
}

}  // namespace
}  // namespace ilmarinen::repo
