//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The sweep at start (repo/spool.h, sweep_request_spools): a push or an LFS
// upload removes its spool files only when it ends, so a node that crashed or
// lost power while one was open leaves them on its disk, where nothing else
// removes them. At start, before anything serves, every such file goes; a
// repack's files (maintenance's own sweep) and anything else stay. A
// directory that cannot be listed, and a file the disk will not remove, are
// said so, never reported as swept.

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <vector>

#include "ilmarinen/repo/spool.h"
#include "ilmarinen/test/fixtures/memory_spool.h"

namespace ilmarinen::repo {
namespace {

using testing::MemorySpool;

const std::filesystem::path spool_dir = "/node/spool";

bool holds(const MemorySpool& files, const std::filesystem::path& path) {
  const auto all = files.files();
  return std::find(all.begin(), all.end(), path) != all.end();
}

TEST(SpoolSweepTest, LeftoverPushAndLfsSpoolsGoAndEverythingElseStays) {
  MemorySpool files;
  const std::vector<uint8_t> bytes{1, 2, 3};
  files.put(spool_dir / "push-00112233445566ff.pack", bytes);
  files.put(spool_dir / "push-00112233445566ff.stored", bytes);
  files.put(spool_dir / "push-00112233445566ff.entries.0", bytes);
  files.put(spool_dir / "lfs-a1b2c3d4e5f60718", bytes);
  files.put(spool_dir / "repack-0102030405060708.pack", bytes);
  files.put(spool_dir / "notes", bytes);
  files.put("/elsewhere/push-0000000000000001.pack", bytes);

  const auto swept = sweep_request_spools(files, spool_dir);

  ASSERT_TRUE(swept.finished) << swept.why;
  EXPECT_EQ(swept.removed, 4u);
  EXPECT_EQ(swept.left, 0u);
  EXPECT_FALSE(holds(files, spool_dir / "push-00112233445566ff.pack"));
  EXPECT_FALSE(holds(files, spool_dir / "push-00112233445566ff.stored"));
  EXPECT_FALSE(holds(files, spool_dir / "push-00112233445566ff.entries.0"));
  EXPECT_FALSE(holds(files, spool_dir / "lfs-a1b2c3d4e5f60718"));
  EXPECT_TRUE(holds(files, spool_dir / "repack-0102030405060708.pack"));
  EXPECT_TRUE(holds(files, spool_dir / "notes"));
  EXPECT_TRUE(holds(files, "/elsewhere/push-0000000000000001.pack"));
}

TEST(SpoolSweepTest, AnEmptyDirectorySweepsToNothing) {
  MemorySpool files;
  const auto swept = sweep_request_spools(files, spool_dir);
  ASSERT_TRUE(swept.finished) << swept.why;
  EXPECT_EQ(swept.removed, 0u);
  EXPECT_EQ(swept.left, 0u);
}

TEST(SpoolSweepTest, ADirectoryThatCannotBeListedIsSaidSoNamingIt) {
  MemorySpool files;
  files.put(spool_dir / "push-00112233445566ff.pack", {1});
  files.fail_names();

  const auto swept = sweep_request_spools(files, spool_dir);

  EXPECT_FALSE(swept.finished);
  EXPECT_NE(swept.why.find(spool_dir.string()), std::string::npos) << swept.why;
  EXPECT_TRUE(holds(files, spool_dir / "push-00112233445566ff.pack"));
}

TEST(SpoolSweepTest, AFileTheDiskWillNotRemoveIsCountedLeftNotRemoved) {
  MemorySpool files;
  files.put(spool_dir / "push-00112233445566ff.pack", {1});
  files.put(spool_dir / "lfs-a1b2c3d4e5f60718", {1});
  files.refuse_removes();

  const auto swept = sweep_request_spools(files, spool_dir);

  ASSERT_TRUE(swept.finished) << swept.why;
  EXPECT_EQ(swept.removed, 0u);
  EXPECT_EQ(swept.left, 2u);
}

}  // namespace
}  // namespace ilmarinen::repo
