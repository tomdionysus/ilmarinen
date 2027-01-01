//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The stored repository fixture's run (fixtures/stored_repository.h) answers
// a command's ranges until it asks for none. A test that reads what the
// command wrote without its own finished() check must not pass on a command
// that never ended: run fails the test when the command stops asking
// unfinished, or is still asking when its rounds run out (the repo-tests
// review, finding b9).

#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <span>
#include <vector>

#include "ilmarinen/repo/object_reader.h"
#include "ilmarinen/test/fixtures/stored_repository.h"

namespace ilmarinen::repo {
namespace {

// Asks for one byte a round. It finishes after `finish_after` answers, or
// never when that is 0; `stops_asking` makes it ask for nothing at once.
struct Asking {
  int finish_after = 0;
  bool stops_asking = false;
  int answered = 0;

  std::vector<Range> requests() {
    if (finished() || stops_asking) return {};
    return {Range{{}, 0, 1}};
  }
  void supply(const Range&, std::span<const uint8_t>) { ++answered; }
  bool finished() const noexcept { return finish_after > 0 && answered >= finish_after; }
};

TEST(StoredRepositoryRunTest, ACommandAnsweredUntilItFinishesRunsClean) {
  testing::StoredRepository r;
  Asking command{.finish_after = 3};
  r.run(command);
  EXPECT_TRUE(command.finished());
  EXPECT_EQ(command.answered, 3);
}

TEST(StoredRepositoryRunTest, ACommandThatStopsAskingUnfinishedFailsTheRun) {
  testing::StoredRepository r;
  Asking command{.stops_asking = true};
  EXPECT_NONFATAL_FAILURE(r.run(command), "the command never finished");
}

TEST(StoredRepositoryRunTest, ACommandStillAskingWhenTheRoundsRunOutFailsTheRun) {
  testing::StoredRepository r;
  Asking command;
  EXPECT_NONFATAL_FAILURE(r.run(command), "the command never finished");
}

}  // namespace
}  // namespace ilmarinen::repo
