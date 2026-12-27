//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The warning before a store's limit (node/fill_watch.h), on a real store: a
// simulated cluster whose control stores are small is filled by pushes. The
// node says so well before the limit: it is degraded, which `GET /health`
// answers 200 for, its check named for the control store; one line is logged;
// Dagda has refused nothing, and the next push is taken.

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "ilmarinen/node/figures.h"
#include "ilmarinen/node/fill_watch.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::node {
namespace {

using dannan::status::Health;

const auto sha1 = git::ObjectFormat::sha1;
constexpr uint64_t small_limit = 256 * 1024;
// A push's index is about 9 KiB: 3 to 4 percent of the limit.
constexpr uint32_t commits_a_push = 200;
constexpr size_t most_pushes = 60;

dagda::test::SimStoreOptions small_control_stores() {
  dagda::test::SimStoreOptions out;
  out.keeps_backend = true;
  out.configure = [](size_t, dagda::NodeOptions& options) { options.control.limit = small_limit; };
  return out;
}

class NodeStoreLimit : public repo::testing::SimRepositories {
 protected:
  NodeStoreLimit() : SimRepositories(small_control_stores()) { repo.bytes.fill(1); }

  // A pack of new commits, one on the other, and a branch at the last.
  bool push() {
    std::vector<uint8_t> pack;
    git::PackWriter writer(sha1, commits_a_push, [&](std::span<const uint8_t> b) { pack.insert(pack.end(), b.begin(), b.end()); });
    auto tip = r.c3;
    for (uint32_t n = 0; n < commits_a_push; ++n) {
      const auto content = repo::testing::StoredRepository::commit(r.t3, tip, when++);
      const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(content.data()), content.size());
      writer.add_object(git::ObjectType::commit, bytes);
      tip = git::object_id(sha1, git::ObjectType::commit, bytes);
    }
    writer.finish();
    const auto added = store_pack(0, repo, pack);
    if (!added) return false;
    const auto branch = "refs/heads/b" + std::to_string(++pushes);
    const auto pushed = commit(0, {*added, repo::UpdateRef{repo, branch, git::ObjectId::null(sha1), tip}}, true);
    EXPECT_TRUE(pushed.done()) << branch << ": " << pushed.why;
    return pushed.done();
  }

  dannan::Context& context() { return nodes.node(0).context(); }
  StoreFill control() { return stores_fill(context().status().snapshot()).control; }
  // Waits for Dagda to publish more in use than `before`.
  bool published_past(uint64_t before) {
    return dagda::test::run_paced(world, [&] { return control().used.value_or(0) > before; });
  }
  std::vector<dannan::status::CheckState> named(const std::string& name) {
    auto checks = context().readiness().checks();
    std::erase_if(checks, [&](const auto& check) { return check.name != name; });
    return checks;
  }

  repo::testing::StoredRepository r;
  repo::RepoId repo;
  int64_t when = 1700000600;
  size_t pushes = 0;
};

TEST_F(NodeStoreLimit, IsToldOfWhilePushesAreStillTaken) {
  const std::string check = "ilmarinen.control_store";
  std::vector<std::string> warnings;
  std::vector<std::string> errors;
  StoreWatch watch(
      {}, [&](const std::string& name, Health health, const std::string& reason) { context().readiness().set(name, health, reason); },
      [&](FillSeverity severity, const std::string& text) { (severity == FillSeverity::warn ? warnings : errors).push_back(text); });
  const auto look = [&] { watch.look(stores_fill(context().status().snapshot())); };

  ASSERT_TRUE(commit(0, {repo::CreateRepo{repo, {sha1, "refs/heads/main"}}}).done());
  ASSERT_TRUE(published_past(0));
  ASSERT_EQ(control().limit, small_limit);
  look();
  ASSERT_EQ(named(check).size(), 1u);
  ASSERT_EQ(named(check).front().health, Health::ready) << "filled before a push: " << control().used.value_or(0);

  while (named(check).front().health == Health::ready) {
    const auto before = control().used.value_or(0);
    ASSERT_LT(pushes, most_pushes) << before << " bytes in use, and nothing said";
    ASSERT_TRUE(push());
    ASSERT_TRUE(published_past(before)) << "after push " << pushes;
    look();
  }

  const auto told = named(check).front();
  EXPECT_EQ(told.health, Health::degraded);
  EXPECT_FALSE(told.reason.empty());
  EXPECT_EQ(context().readiness().health(), Health::degraded);
  EXPECT_EQ(warnings.size(), 1u);
  EXPECT_TRUE(errors.empty());
  EXPECT_LT(control().used.value_or(0), small_limit);
  for (const auto& dagdas : named("dagda.control")) EXPECT_EQ(dagdas.health, Health::ready) << dagdas.reason;
  EXPECT_TRUE(push());
}

}  // namespace
}  // namespace ilmarinen::node
