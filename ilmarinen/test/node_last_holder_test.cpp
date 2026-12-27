//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A node's stop ends its services before the store they depend on
// (node/last_holder.h), each interleaving forced and none by time:
// - What is still held is named, however long the wait; once the last copy of
//   its token goes, on any thread, the wait ends.
// - The store is stopped after the services have gone.
// - A service that only the store's stop lets go of is waited for again after
//   it; one held even then is named, and the store has been stopped.

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "ilmarinen/node/last_holder.h"

namespace ilmarinen::node {
namespace {

using Names = std::vector<std::string>;

constexpr std::chrono::milliseconds at_once{0};
// Never waited out: the end of what is held comes first.
constexpr std::chrono::milliseconds long_enough{30000};

TEST(NodeLastHolder, WhatIsStillHeldIsNamed) {
  LastHolder services;
  EXPECT_EQ(services.wait(at_once), Names{});
  auto git = services.hold("git");
  auto api = services.hold("api");
  EXPECT_EQ(services.wait(at_once), (Names{"api", "git"}));
  api.reset();
  EXPECT_EQ(services.wait(at_once), Names{"git"});
  auto copy = git;
  git.reset();
  EXPECT_EQ(services.wait(at_once), Names{"git"});
  copy.reset();
  EXPECT_EQ(services.wait(at_once), Names{});
}

TEST(NodeLastHolder, AWaitEndsWhenAnotherThreadLetsGo) {
  LastHolder services;
  auto git = services.hold("git");
  std::thread request([held = std::move(git)]() mutable { held.reset(); });
  EXPECT_EQ(services.wait(long_enough), Names{});
  request.join();
}

TEST(NodeLastHolder, ATokenMayOutliveWhatGaveIt) {
  std::shared_ptr<void> token;
  {
    LastHolder services;
    token = services.hold("git");
  }
  token.reset();
}

TEST(NodeLastHolder, TheStoreIsStoppedOnceTheServicesHaveGone) {
  LastHolder services;
  auto git = services.hold("git");
  const std::weak_ptr<void> held = git;
  bool gone_first = false;
  std::thread request([token = std::move(git)]() mutable { token.reset(); });
  const auto left = end_services(services, long_enough, at_once, [&] { gone_first = held.expired(); }, [](const Names&) { ADD_FAILURE() << "told late"; });
  request.join();
  EXPECT_TRUE(gone_first);
  EXPECT_EQ(left, Names{});
}

TEST(NodeLastHolder, AServiceThatOnlyTheStoresStopLetsGoIsWaitedForAgain) {
  LastHolder services;
  auto git = services.hold("git");
  Names late;
  const auto left = end_services(services, at_once, long_enough, [&] { git.reset(); }, [&](const Names& names) { late = names; });
  EXPECT_EQ(late, Names{"git"});
  EXPECT_EQ(left, Names{});
}

TEST(NodeLastHolder, AServiceHeldPastBothIsNamedAndTheStoreIsStopped) {
  LastHolder services;
  const auto git = services.hold("git");
  int stops = 0;
  EXPECT_EQ(end_services(services, at_once, at_once, [&] { ++stops; }, [](const Names&) {}), Names{"git"});
  EXPECT_EQ(stops, 1);
}

}  // namespace
}  // namespace ilmarinen::node
