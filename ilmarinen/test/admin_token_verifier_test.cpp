//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The administration API's verifier of personal access tokens
// (TODO/2026-12-24-plugin-api.md), over a directory on Dagda's simulated
// nodes: a token that administers resolves with the service's admin scope, any
// other good one with none; what names nobody is unresolved; a directory that
// cannot be read is a failure, never a refusal; the verdict carries the token's
// expiry, and is posted, never given inline.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dagda/context.h"
#include "dagda/test/fixtures/sim_nodes.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "ilmarinen/admin/token_verifier.h"
#include "ilmarinen/auth/token.h"

namespace ilmarinen::admin {
namespace {

using dannan::admin::Verdict;
using dannan::test::sim::NetworkFaults;
using dannan::test::sim::SimNodes;
using dannan::test::sim::World;

constexpr std::chrono::milliseconds deadline{10000};
constexpr uint64_t start_ms = 1'800'000'000'000;
constexpr int64_t start_ns = static_cast<int64_t>(start_ms) * 1'000'000;

class AdminTokenVerifierTest : public ::testing::Test {
 protected:
  AdminTokenVerifierTest() : world(11), nodes(world, 1, NetworkFaults{}, 0, 0, false), stores(nodes), wall(start_ms) {
    nodes.start_all();
    auto opened = std::make_shared<std::optional<std::shared_ptr<const directory::Directory>>>();
    directory::Directory::open(stores.api(0), deadline, world.io.get_executor(),
                               [opened](std::shared_ptr<const directory::Directory> made, std::string) { *opened = std::move(made); });
    if (!dagda::test::run_paced(world, [&] { return opened->has_value(); }) || !**opened)
      ADD_FAILURE() << "the directory did not open";
    else
      directory = **opened;
  }

  void SetUp() override { ASSERT_TRUE(directory); }

  // A user with one token, both in the directory; the token's text.
  std::string token_for(directory::User user, std::vector<std::string> scopes, std::optional<int64_t> expires_ns = std::nullopt) {
    const auto made = auth::make_token(user.id, "a token", std::move(scopes), expires_ns, start_ns);
    auto wrote = std::make_shared<std::optional<directory::Written>>();
    directory->create_user(user, made.record, deadline, world.io.get_executor(), [wrote](directory::Written written) { *wrote = std::move(written); });
    if (!dagda::test::run_paced(world, [&] { return wrote->has_value(); }) || !(*wrote)->done()) ADD_FAILURE() << "the user was not written";
    const auto text = made.text.reveal();
    return std::string(text.begin(), text.end());
  }

  static directory::User user_named(std::string name, bool admin) {
    directory::User user;
    user.id = directory::UserId::random();
    user.name = std::move(name);
    user.admin = admin;
    return user;
  }

  Verdict verify(std::string credential) {
    TokenVerifier verifier(directory, wall, deadline);
    auto got = std::make_shared<std::optional<Verdict>>();
    verifier.verify(std::move(credential), world.io.get_executor(), [got](Verdict verdict) { *got = std::move(verdict); });
    if (!dagda::test::run_paced(world, [&] { return got->has_value(); })) {
      ADD_FAILURE() << "never answered";
      return {};
    }
    return **got;
  }

  World world;
  SimNodes nodes;
  dagda::test::SimStore stores;
  dannan::test::SteppedWall wall;
  std::shared_ptr<const directory::Directory> directory;
};

TEST_F(AdminTokenVerifierTest, AnAdministeringTokenHoldsTheServicesAdminScope) {
  const auto user = user_named("ilmatar", true);
  const auto verdict = verify(token_for(user, {"repo:read", "admin"}));
  EXPECT_EQ(verdict.kind, Verdict::Kind::resolved);
  EXPECT_EQ(verdict.principal.subject, to_string(user.id));
  EXPECT_EQ(verdict.principal.name, "ilmatar");
  EXPECT_EQ(verdict.principal.scopes, std::vector<std::string>{"ilmarinen:admin"});
  EXPECT_EQ(verdict.expires_unix_ms, std::nullopt);
}

TEST_F(AdminTokenVerifierTest, AGoodTokenThatDoesNotAdministerResolvesWithNoScope) {
  // An administrator's token without the admin scope, then the scope without
  // the administrator.
  const auto unscoped = user_named("ilmatar", true);
  const auto first = verify(token_for(unscoped, {"repo:write"}));
  EXPECT_EQ(first.kind, Verdict::Kind::resolved);
  EXPECT_EQ(first.principal.subject, to_string(unscoped.id));
  EXPECT_TRUE(first.principal.scopes.empty());

  const auto ordinary = user_named("seppo", false);
  const auto second = verify(token_for(ordinary, {"admin"}));
  EXPECT_EQ(second.kind, Verdict::Kind::resolved);
  EXPECT_EQ(second.principal.subject, to_string(ordinary.id));
  EXPECT_TRUE(second.principal.scopes.empty());
}

TEST_F(AdminTokenVerifierTest, ACredentialThatIsNoTokenIsUnresolved) {
  for (const std::string credential : {"", "not a token", "dss_0123456789", "Bearer ilm_"}) {
    const auto verdict = verify(credential);
    EXPECT_EQ(verdict.kind, Verdict::Kind::unresolved) << credential;
    EXPECT_FALSE(verdict.why.empty()) << credential;
  }
}

TEST_F(AdminTokenVerifierTest, AnUnknownTokenAndAWrongSecretAreUnresolved) {
  const auto user = user_named("ilmatar", true);
  const auto good = token_for(user, {"admin"});
  const auto other = auth::make_token(user.id, "never written", {"admin"}, std::nullopt, start_ns);
  const auto text = other.text.reveal();
  const std::string unknown(text.begin(), text.end());
  EXPECT_EQ(verify(unknown).kind, Verdict::Kind::unresolved);
  // The written token's id with the other's secret.
  constexpr size_t secret_at = 4 + 32 + 1;
  const auto wrong = verify(good.substr(0, secret_at) + unknown.substr(secret_at));
  EXPECT_EQ(wrong.kind, Verdict::Kind::unresolved);
  EXPECT_TRUE(wrong.principal.subject.empty());
  EXPECT_FALSE(wrong.why.empty());
}

TEST_F(AdminTokenVerifierTest, TheVerdictCarriesTheExpiryAndAnExpiredTokenIsUnresolved) {
  const auto token = token_for(user_named("ilmatar", true), {"admin"}, start_ns + 5'000 * 1'000'000ll);
  const auto before = verify(token);
  EXPECT_EQ(before.kind, Verdict::Kind::resolved);
  EXPECT_EQ(before.expires_unix_ms, start_ms + 5'000);
  wall.advance(std::chrono::milliseconds(5'000));
  EXPECT_EQ(verify(token).kind, Verdict::Kind::unresolved);
}

TEST_F(AdminTokenVerifierTest, ASuspendedUsersTokenIsUnresolved) {
  auto user = user_named("ilmatar", true);
  user.state = directory::UserState::suspended;
  EXPECT_EQ(verify(token_for(user, {"admin"})).kind, Verdict::Kind::unresolved);
}

TEST_F(AdminTokenVerifierTest, ADirectoryThatCannotBeReadIsAFailure) {
  // A space this node has not opened: no read of it can finish. One opened and
  // never written may be founded all the same, and then read as empty.
  directory = std::make_shared<const directory::Directory>(stores.api(0), dagda::heads::SpaceId{});
  const auto made = auth::make_token(directory::UserId::random(), "a token", {"admin"}, std::nullopt, start_ns);
  const auto text = made.text.reveal();
  const auto verdict = verify(std::string(text.begin(), text.end()));
  EXPECT_EQ(verdict.kind, Verdict::Kind::failed);
  EXPECT_FALSE(verdict.why.empty());
}

TEST_F(AdminTokenVerifierTest, TheVerdictIsPostedNeverInline) {
  TokenVerifier verifier(directory, wall, deadline);
  // Known to be no token with nothing read: still posted.
  auto answers = std::make_shared<int>(0);
  verifier.verify("not a token", world.io.get_executor(), [answers](Verdict) { ++*answers; });
  EXPECT_EQ(*answers, 0);
  EXPECT_TRUE(dagda::test::run_paced(world, [&] { return *answers == 1; }));
}

}  // namespace
}  // namespace ilmarinen::admin
