//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// A node warns well before a store's limit (TODO/2026-12-27-limit-warnings.md,
// "The stores" and tests 1 to 3): degraded and one WARN at 75 percent, one
// ERROR at 90, each level left only 5 percent below where it was entered; a
// figure that is not known is no level, said once. Never not ready: a full
// store still serves every fetch.

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "ilmarinen/node/fill_watch.h"

namespace ilmarinen::node {
namespace {

using dannan::status::Health;

constexpr uint64_t gib = uint64_t{1} << 30;

FillWatch control_watch() { return FillWatch("the control store", "storage.control.limit", FillRule{}); }

StoreFill percent(uint64_t of_a_hundred_gib) { return {of_a_hundred_gib * gib, 100 * gib}; }

TEST(NodeFillWatch, AStoreIsDegradedFromThreeQuartersUntilItIsWellBelow) {
  auto watch = control_watch();
  auto look = watch.look(percent(74));
  EXPECT_EQ(look.health, Health::ready);
  EXPECT_FALSE(look.line);

  look = watch.look(percent(75));
  EXPECT_EQ(look.health, Health::degraded);
  ASSERT_TRUE(look.line);
  EXPECT_EQ(look.line->severity, FillSeverity::warn);

  look = watch.look(percent(75));
  EXPECT_EQ(look.health, Health::degraded);
  EXPECT_FALSE(look.line) << "one line for one entry";

  look = watch.look(percent(72));
  EXPECT_EQ(look.health, Health::degraded);
  EXPECT_FALSE(look.line);

  look = watch.look(percent(70));
  EXPECT_EQ(look.health, Health::degraded);

  look = watch.look(percent(69));
  EXPECT_EQ(look.health, Health::ready);
  EXPECT_TRUE(look.reason.empty()) << look.reason;
}

TEST(NodeFillWatch, AStoreNearlyFullIsAnErrorOnceAndStaysDegraded) {
  auto watch = control_watch();
  (void)watch.look(percent(80));
  auto look = watch.look(percent(90));
  EXPECT_EQ(look.health, Health::degraded) << "a full store still serves every fetch";
  ASSERT_TRUE(look.line);
  EXPECT_EQ(look.line->severity, FillSeverity::error);

  look = watch.look(percent(87));
  EXPECT_FALSE(look.line);
  look = watch.look(percent(91));
  EXPECT_FALSE(look.line) << "87 did not leave the level, so 91 does not enter it";

  look = watch.look(percent(84));
  EXPECT_EQ(look.health, Health::degraded);
  look = watch.look(percent(90));
  ASSERT_TRUE(look.line) << "84 left the level";
  EXPECT_EQ(look.line->severity, FillSeverity::error);
}

TEST(NodeFillWatch, AStoreFirstSeenNearlyFullIsOneErrorAndPastItsLimitStillDegraded) {
  auto watch = control_watch();
  auto look = watch.look(percent(95));
  EXPECT_EQ(look.health, Health::degraded);
  ASSERT_TRUE(look.line);
  EXPECT_EQ(look.line->severity, FillSeverity::error);
  EXPECT_EQ(watch.look(percent(130)).health, Health::degraded);
}

TEST(NodeFillWatch, TheLineAndTheReasonGiveTheFiguresAndTheSettingThatRaisesTheLimit) {
  auto watch = control_watch();
  const auto look = watch.look({3221225472, 4294967296});
  ASSERT_TRUE(look.line);
  for (const char* part : {"the control store", "3221225472", "4294967296", "75", "storage.control.limit"}) {
    EXPECT_NE(look.line->text.find(part), std::string::npos) << part << " in " << look.line->text;
    EXPECT_NE(look.reason.find(part), std::string::npos) << part << " in " << look.reason;
  }
}

TEST(NodeFillWatch, AFigureThatIsNotKnownIsNoLevelAndIsSaidOnce) {
  for (const StoreFill unknown : {StoreFill{std::nullopt, gib}, StoreFill{gib, std::nullopt}, StoreFill{gib, 0}}) {
    auto watch = control_watch();
    auto look = watch.look(unknown);
    EXPECT_FALSE(look.health) << "neither empty nor full";
    ASSERT_TRUE(look.line);
    EXPECT_EQ(look.line->severity, FillSeverity::warn);
    look = watch.look(unknown);
    EXPECT_FALSE(look.health);
    EXPECT_FALSE(look.line);
    EXPECT_EQ(watch.look(percent(75)).health, Health::degraded);
  }
}

TEST(NodeFillWatch, TheLargestLimitIsMeasuredWithoutOverflow) {
  constexpr uint64_t most = std::numeric_limits<uint64_t>::max();
  auto watch = control_watch();
  EXPECT_EQ(watch.look({most / 2, most}).health, Health::ready);
  EXPECT_EQ(watch.look({most / 10 * 8, most}).health, Health::degraded);
}

TEST(NodeFillWatch, ARuleOfItsOwnIsKept) {
  FillWatch watch("the data store", "storage.data.limit", FillRule{3, 4});
  EXPECT_EQ(watch.look(percent(2)).health, Health::ready);
  EXPECT_EQ(watch.look(percent(3)).health, Health::degraded);
  EXPECT_EQ(watch.look(percent(1)).health, Health::degraded) << "a level under 5 percent is left only when the store is empty";
  EXPECT_EQ(watch.look(percent(0)).health, Health::ready);
}

TEST(NodeFillWatch, EachStoreSetsItsOwnCheck) {
  std::map<std::string, std::pair<Health, std::string>> checks;
  std::vector<std::pair<FillSeverity, std::string>> lines;
  StoreWatch stores(
      FillRule{}, [&](const std::string& check, Health health, const std::string& reason) { checks[check] = {health, reason}; },
      [&](FillSeverity severity, const std::string& text) { lines.emplace_back(severity, text); });

  stores.look({percent(10), percent(92)});
  ASSERT_EQ(checks.size(), 2u);
  EXPECT_EQ(checks.at("ilmarinen.control_store").first, Health::ready);
  EXPECT_EQ(checks.at("ilmarinen.data_store").first, Health::degraded);
  EXPECT_NE(checks.at("ilmarinen.data_store").second.find("storage.data.limit"), std::string::npos);
  ASSERT_EQ(lines.size(), 1u);
  EXPECT_EQ(lines.front().first, FillSeverity::error);

  // A figure lost sets no health: the last one known stands.
  stores.look({percent(10), StoreFill{}});
  EXPECT_EQ(checks.at("ilmarinen.data_store").first, Health::degraded);
  EXPECT_EQ(lines.size(), 2u);
}

}  // namespace
}  // namespace ilmarinen::node
