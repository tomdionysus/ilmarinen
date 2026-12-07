//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The access decision (design, sections 3 and 6.2): a public repository is
// read by anyone; its owner, an administrator, and an owning organisation's
// owners hold admin; the organisation's members read; a grant gives its
// level; the most of these holds, capped at the token's scopes, and a token
// of no repo scope reaches only what anyone may.

#include "ilmarinen/access/access.h"

#include <gtest/gtest.h>

namespace ilmarinen::access {
namespace {

using directory::Access;
using directory::Member;
using directory::OrgRole;
using directory::Owner;
using directory::Repo;
using directory::User;
using directory::Visibility;

constexpr auto read = AccessLevel::read;
constexpr auto write = AccessLevel::write;
constexpr auto admin = AccessLevel::admin;

User someone(bool is_admin = false) {
  User user;
  user.id = directory::UserId::random();
  user.name = "someone";
  user.admin = is_admin;
  return user;
}

Repo owned_by(Owner owner, Visibility visibility = Visibility::private_) {
  Repo repo;
  repo.id = directory::RepoId::random();
  repo.owner = owner;
  repo.name = "r";
  repo.visibility = visibility;
  return repo;
}

TEST(Access, APublicRepositoryIsReadByAnyoneAndAPrivateOneByNoStranger) {
  const auto owner = someone();
  const auto stranger = someone();
  const auto open = owned_by(Owner::of(owner.id), Visibility::public_);
  const auto closed = owned_by(Owner::of(owner.id));
  EXPECT_EQ(level({&open, nullptr, {}, {}, {}}), read);
  EXPECT_EQ(level({&open, &stranger, {}, {}, write}), read);
  EXPECT_FALSE(level({&closed, nullptr, {}, {}, {}}));
  EXPECT_FALSE(level({&closed, &stranger, {}, {}, write}));
}

TEST(Access, TheOwnerAndAnAdministratorHoldAdmin) {
  const auto owner = someone();
  const auto repo = owned_by(Owner::of(owner.id));
  EXPECT_EQ(level({&repo, &owner, {}, {}, admin}), admin);
  const auto administrator = someone(true);
  EXPECT_EQ(level({&repo, &administrator, {}, {}, admin}), admin);
}

TEST(Access, AnOrganisationsOwnersHoldAdminAndItsMembersRead) {
  const auto org = directory::OrgId::random();
  const auto repo = owned_by(Owner::of(org));
  const auto user = someone();
  EXPECT_EQ(level({&repo, &user, {}, Member{OrgRole::owner}, admin}), admin);
  EXPECT_EQ(level({&repo, &user, {}, Member{OrgRole::member}, admin}), read);
  // A member granted more holds the grant.
  EXPECT_EQ(level({&repo, &user, Access{write}, Member{OrgRole::member}, admin}), write);
}

TEST(Access, AGrantGivesItsLevelAndTheMostHolds) {
  const auto repo = owned_by(Owner::of(directory::UserId::random()), Visibility::public_);
  const auto user = someone();
  EXPECT_EQ(level({&repo, &user, Access{write}, {}, admin}), write);
  EXPECT_EQ(level({&repo, &user, Access{read}, {}, admin}), read);
}

TEST(Access, TheTokensScopesCapWhatTheUserHolds) {
  const auto owner = someone();
  const auto closed = owned_by(Owner::of(owner.id));
  const auto open = owned_by(Owner::of(owner.id), Visibility::public_);
  EXPECT_EQ(level({&closed, &owner, {}, {}, read}), read);
  EXPECT_EQ(level({&closed, &owner, {}, {}, write}), write);
  EXPECT_FALSE(level({&closed, &owner, {}, {}, std::nullopt}));
  EXPECT_EQ(level({&open, &owner, {}, {}, std::nullopt}), read);
}

}  // namespace
}  // namespace ilmarinen::access
