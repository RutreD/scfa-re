// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform/LocalTime.h"
#include "platform/OpenFile.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

namespace
{
  /**
   * A folder of this test, with letters that no single code page has.
   */
  class PlatformOpenFile : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
      mRoot = std::filesystem::temp_directory_path() / ("scfa_open_file_" + std::to_string(now));
      mFolder = mRoot / std::filesystem::path(u8"J\u00fcrgen \u0410\u043b\u0435\u043a\u0441\u0435\u0439 \u6226\u7565");
      std::filesystem::create_directories(mFolder);
    }

    void TearDown() override
    {
      std::error_code ignored;
      std::filesystem::remove_all(mRoot, ignored);
    }

    std::filesystem::path mRoot;
    std::filesystem::path mFolder;
  };

  TEST_F(
    PlatformOpenFile,
    OpensANameWithLettersOfSeveralLanguages
  )
  {
    const std::filesystem::path path = mFolder / "keyframe_300.bin";
    std::FILE* const out = platform::OpenFile(path, "wb");
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(std::fputs("saved", out) < 0, false);
    EXPECT_EQ(std::fclose(out), 0);
    EXPECT_EQ(std::filesystem::file_size(path), 5u);

    std::FILE* const in = platform::OpenFile(path, "rb");
    ASSERT_NE(in, nullptr);
    char text[16]{};
    EXPECT_EQ(std::fread(text, 1u, sizeof(text), in), 5u);
    EXPECT_STREQ(text, "saved");
    EXPECT_EQ(std::fclose(in), 0);
  }

  TEST_F(
    PlatformOpenFile,
    GivesNothingForAFileThatIsNotThere
  )
  {
    EXPECT_EQ(platform::OpenFile(mFolder / "none.bin", "rb"), nullptr);
    EXPECT_EQ(platform::OpenSharedFile(mFolder / "none.bin", "rb"), nullptr);
    EXPECT_EQ(platform::OpenScratchFile(mFolder / "no folder" / "scratch.bin"), nullptr);
  }

  TEST_F(
    PlatformOpenFile,
    ReadsAFileThatIsStillWritten
  )
  {
    const std::filesystem::path path = mFolder / "moments.txt";
    std::FILE* const writer = platform::OpenSharedFile(path, "wb");
    ASSERT_NE(writer, nullptr);
    EXPECT_EQ(std::fputs("one", writer) < 0, false);
    EXPECT_EQ(std::fflush(writer), 0);

    std::FILE* const reader = platform::OpenSharedFile(path, "rb");
    ASSERT_NE(reader, nullptr);
    char text[16]{};
    EXPECT_EQ(std::fread(text, 1u, sizeof(text), reader), 3u);
    EXPECT_EQ(std::fclose(reader), 0);
    EXPECT_EQ(std::fclose(writer), 0);
  }

  TEST_F(
    PlatformOpenFile,
    AScratchFileIsGoneWhenItIsClosed
  )
  {
    for (const bool shortLived : {false, true}) {
      std::FILE* const file = platform::OpenScratchFile(mFolder / "scratch.bin", shortLived);
      ASSERT_NE(file, nullptr);
      EXPECT_EQ(std::fputs("written", file) < 0, false);
      std::rewind(file);
      char text[16]{};
      EXPECT_EQ(std::fread(text, 1u, sizeof(text), file), 7u);
      EXPECT_STREQ(text, "written");
      EXPECT_EQ(std::fclose(file), 0);
      EXPECT_TRUE(std::filesystem::is_empty(mFolder));
    }
  }

  TEST(
    PlatformLocalTime,
    GivesTheTimeThatMktimeTakesBack
  )
  {
    for (const std::time_t when : {std::time_t{0}, std::time_t{1798500000}, std::time_t{1782900000}}) {
      std::optional<std::tm> local = platform::LocalTime(when);
      ASSERT_TRUE(local.has_value());
      EXPECT_EQ(std::mktime(&*local), when);
    }
  }
} // namespace
