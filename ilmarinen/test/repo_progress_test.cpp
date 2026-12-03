//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// git's progress lines on side-band 2 (repo/progress.h; design, section
// 4.5): the texts `git pack-objects` prints (progress.c's "%3u%% (%u/%u)",
// "\r" while running, ", done.\n" at the end, and the "Total" line), a
// bounded number of them however many objects, and none with progress off.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ilmarinen/repo/progress.h"

namespace ilmarinen::repo {
namespace {

// Each band-2 packet's text, in order.
struct Lines {
  std::vector<std::string> texts;
  void operator()(std::string_view packet) {
    ASSERT_GE(packet.size(), 5u);
    const size_t length = std::stoul(std::string(packet.substr(0, 4)), nullptr, 16);
    ASSERT_EQ(length, packet.size());
    ASSERT_EQ(packet[4], '\2');
    texts.emplace_back(packet.substr(5));
  }
};

TEST(ProgressTest, TheLinesAreGitsOwn) {
  Lines lines;
  Progress progress([&](std::string_view p) { lines(p); }, true, 1000);
  progress.enumerating(999);
  progress.enumerating(1000);
  progress.enumerating(1500);
  progress.enumerating(2000);
  progress.enumerated(2001);
  progress.enumerated(2001);
  progress.counting(0, 2001);
  progress.counting(10, 2001);
  progress.counting(1001, 2001);
  progress.counting(2001, 2001);
  progress.counting(2001, 2001);
  progress.total(2001, 300, 1990, 300);
  EXPECT_EQ(lines.texts, (std::vector<std::string>{
                             "Enumerating objects: 1000\r",
                             "Enumerating objects: 2000\r",
                             "Enumerating objects: 2001, done.\n",
                             "Counting objects:   0% (0/2001)\r",
                             "Counting objects:  50% (1001/2001)\r",
                             "Counting objects: 100% (2001/2001), done.\n",
                             "Total 2001 (delta 300), reused 1990 (delta 300), pack-reused 0\n",
                         }));
}

TEST(ProgressTest, LinesAreBoundedHoweverManyObjects) {
  Lines lines;
  Progress progress([&](std::string_view p) { lines(p); }, true, 1000);
  for (uint64_t n = 1; n <= 1000000; ++n) progress.enumerating(n);
  progress.enumerated(1000000);
  for (uint64_t n = 0; n <= 1000000; ++n) progress.counting(n, 1000000);
  EXPECT_EQ(lines.texts.size(), 1000u + 1 + 100 + 1);
}

TEST(ProgressTest, AnEmptyPackCountsToAHundredPercent) {
  Lines lines;
  Progress progress([&](std::string_view p) { lines(p); }, true);
  progress.enumerated(0);
  progress.counting(0, 0);
  progress.total(0, 0, 0, 0);
  EXPECT_EQ(lines.texts, (std::vector<std::string>{
                             "Enumerating objects: 0, done.\n",
                             "Counting objects: 100% (0/0), done.\n",
                             "Total 0 (delta 0), reused 0 (delta 0), pack-reused 0\n",
                         }));
}

TEST(ProgressTest, OffSendsNothing) {
  Lines lines;
  Progress progress([&](std::string_view p) { lines(p); }, false);
  EXPECT_FALSE(progress.on());
  progress.enumerating(5000);
  progress.enumerated(5000);
  progress.counting(5000, 5000);
  progress.total(5000, 0, 5000, 0);
  EXPECT_TRUE(lines.texts.empty());
}

}  // namespace
}  // namespace ilmarinen::repo
