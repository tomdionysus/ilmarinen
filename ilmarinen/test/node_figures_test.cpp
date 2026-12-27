//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// This node's figures (node/figures.h), which the upgrade's checks rest on
// (TODO/2026-12-10-dagda-upgrade.md): each is the one Dagda publishes under
// its key, per space under the space's own name there; one not published, or
// published as another type, is absent and never zero; a real Dagda node
// publishes every key asked for.

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "dannan/status/surface.h"
#include "ilmarinen/node/figures.h"
#include "ilmarinen/test/fixtures/sim_repositories.h"

namespace ilmarinen::node {
namespace {

using dannan::status::Surface;

// Each key its own value, so that one read for another shows.
Surface::Snapshot published() {
  Surface::Snapshot snapshot;
  uint64_t next = 1;
  for (const std::string key :
       {"maintenance.history_truncations", "heads.ilmarinen.repos.1.history_records", "heads.ilmarinen.repos.1.history_file_bytes",
        "heads.ilmarinen.repos.1.history_resident_payload_bytes", "heads.ilmarinen.repos.1.head_holders", "heads.ilmarinen.repos.1.head_holders_present",
        "heads.ilmarinen.repos.1.heads_set_aside", "heads.ilmarinen.repos.1.claims_owed_commits", "heads.ilmarinen.repos.1.claims_owed_bytes",
        "heads.ilmarinen.repos.1.claims_owed_dropped"})
    snapshot.values["dagda." + key] = next++;
  return snapshot;
}

TEST(NodeFigures, EachFigureIsTheOnePublishedUnderItsKey) {
  const auto figures = store_figures(published(), {{"shard 1", "ilmarinen.repos.1"}});
  EXPECT_EQ(figures.history_truncations, 1u);
  ASSERT_EQ(figures.spaces.size(), 1u);
  const auto& space = figures.spaces.front();
  EXPECT_EQ(space.name, "shard 1");
  EXPECT_EQ(space.history_records, 2u);
  EXPECT_EQ(space.history_file_bytes, 3u);
  EXPECT_EQ(space.history_resident_payload_bytes, 4u);
  EXPECT_EQ(space.head_holders, 5u);
  EXPECT_EQ(space.head_holders_present, 6u);
  EXPECT_EQ(space.heads_set_aside, 7u);
  EXPECT_EQ(space.claims_owed_commits, 8u);
  EXPECT_EQ(space.claims_owed_bytes, 9u);
  EXPECT_EQ(space.claims_owed_dropped, 10u);
  EXPECT_FALSE(figures.requests_in_flight.has_value());
  EXPECT_FALSE(figures.requests_limit.has_value());
}

TEST(NodeFigures, EachStoresFillIsWhatIsPublishedOfItAndNothingIsMadeUp) {
  Surface::Snapshot snapshot;
  snapshot.values["dagda.control.used"] = uint64_t{1};
  snapshot.values["dagda.control.limit"] = uint64_t{2};
  snapshot.values["dagda.storage.used"] = uint64_t{3};
  snapshot.values["dagda.storage.limit"] = std::string("4");
  const auto fill = stores_fill(snapshot);
  EXPECT_EQ(fill.control.used, 1u);
  EXPECT_EQ(fill.control.limit, 2u);
  EXPECT_EQ(fill.data.used, 3u);
  EXPECT_FALSE(fill.data.limit.has_value());
  EXPECT_FALSE(stores_fill({}).control.used.has_value());
}

TEST(NodeFigures, AFigureNotPublishedIsAbsentAndAZeroIsAZero) {
  auto snapshot = published();
  snapshot.values["dagda.heads.ilmarinen.repos.1.claims_owed_commits"] = uint64_t{0};
  snapshot.values.erase("dagda.heads.ilmarinen.repos.1.claims_owed_bytes");
  snapshot.values["dagda.heads.ilmarinen.repos.1.claims_owed_dropped"] = std::string("10");
  // Space 10 publishes nothing, and is not taken for space 1.
  const auto figures = store_figures(snapshot, {{"shard 10", "ilmarinen.repos.10"}, {"shard 1", "ilmarinen.repos.1"}});
  ASSERT_EQ(figures.spaces.size(), 2u);
  EXPECT_EQ(figures.spaces[0].name, "shard 10");
  EXPECT_FALSE(figures.spaces[0].history_records.has_value());
  EXPECT_FALSE(figures.spaces[0].claims_owed_dropped.has_value());
  EXPECT_EQ(figures.spaces[1].history_records, 2u);
  EXPECT_EQ(figures.spaces[1].claims_owed_commits, 0u);
  EXPECT_FALSE(figures.spaces[1].claims_owed_bytes.has_value());
  EXPECT_FALSE(figures.spaces[1].claims_owed_dropped.has_value());
}

class NodeFiguresOfAStore : public repo::testing::SimRepositories {};

TEST_F(NodeFiguresOfAStore, DagdaPublishesEveryOne) {
  auto& node = stores.node(0);
  std::vector<PublishedSpace> spaces;
  for (const auto& id : repositories.at(0)->spaces()) {
    const auto* exchange = node.spaces()->exchange(id);
    ASSERT_NE(exchange, nullptr);
    spaces.push_back({"shard " + std::to_string(spaces.size()), exchange->name()});
  }
  Figures figures;
  const auto every = [&] {
    figures = store_figures(nodes.node(0).context().status().snapshot(), spaces);
    bool all = figures.history_truncations.has_value();
    for (const auto& space : figures.spaces)
      all = all && space.history_records && space.history_file_bytes && space.history_resident_payload_bytes && space.head_holders &&
            space.head_holders_present && space.heads_set_aside && space.claims_owed_commits && space.claims_owed_bytes && space.claims_owed_dropped;
    return all && !figures.spaces.empty();
  };
  EXPECT_TRUE(dagda::test::run_paced(world, every, std::chrono::seconds(30)));
}

}  // namespace
}  // namespace ilmarinen::node
