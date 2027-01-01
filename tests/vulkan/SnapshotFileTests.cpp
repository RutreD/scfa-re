// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The file of a renderer's pipeline cache (src/scfa/gal/backends/common/SnapshotFile.h): a write that fails says so and
// leaves the file and the snapshots still on their way alone.
#include "scfa/gal/backends/common/SnapshotFile.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

namespace
{
  class SnapshotFileTest : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      mFolder = std::filesystem::temp_directory_path() /
        ("scfa_snapshot_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    }

    void TearDown() override
    {
      std::error_code error;
      std::filesystem::remove_all(mFolder, error);
    }

    [[nodiscard]] std::string Path() const
    {
      return (mFolder / "pipelines.bin").string();
    }

    [[nodiscard]] std::string OnDisk() const
    {
      std::ifstream file(Path(), std::ios::binary);
      return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    [[nodiscard]] static std::vector<std::uint8_t> Bytes(
      const std::string& text
    )
    {
      return {text.begin(), text.end()};
    }

    std::filesystem::path mFolder; // not made yet, so a write into it fails
    scfa::gal::backend::SnapshotFile mFile;
  };
} // namespace

TEST_F(
  SnapshotFileTest,
  AFailedWriteCountsForNothing
)
{
  const std::uint64_t older = mFile.NextSnapshot();
  const std::uint64_t newer = mFile.NextSnapshot();
  EXPECT_FALSE(mFile.Write(Path(), Bytes("newer"), newer));
  EXPECT_TRUE(mFile.TakeFailure());
  EXPECT_FALSE(mFile.TakeFailure()) << "one failure is told once";

  // The older one, still on its way, is the best there is.
  std::filesystem::create_directories(mFolder);
  EXPECT_TRUE(mFile.Write(Path(), Bytes("older"), older));
  EXPECT_FALSE(mFile.TakeFailure());
  EXPECT_EQ(OnDisk(), "older");
  EXPECT_TRUE(mFile.Write(Path(), Bytes("again"), mFile.NextSnapshot()));
  EXPECT_EQ(OnDisk(), "again");
}

TEST_F(
  SnapshotFileTest,
  AnOlderSnapshotNeverReplacesANewerOne
)
{
  std::filesystem::create_directories(mFolder);
  const std::uint64_t older = mFile.NextSnapshot();
  const std::uint64_t newer = mFile.NextSnapshot();
  EXPECT_TRUE(mFile.Write(Path(), Bytes("newer"), newer));
  EXPECT_TRUE(mFile.Write(Path(), Bytes("older"), older));
  EXPECT_FALSE(mFile.TakeFailure());
  EXPECT_EQ(OnDisk(), "newer");
}

TEST_F(
  SnapshotFileTest,
  AFailedReplaceKeepsTheFileAndLeavesNoTemporary
)
{
  // A folder of the file's name: the temporary file is written, the rename fails.
  std::filesystem::create_directories(mFolder / "pipelines.bin" / "inside");
  EXPECT_FALSE(mFile.Write(Path(), Bytes("x"), mFile.NextSnapshot()));
  EXPECT_TRUE(mFile.TakeFailure());
  EXPECT_EQ(std::distance(std::filesystem::directory_iterator(mFolder), std::filesystem::directory_iterator()), 1);
}
