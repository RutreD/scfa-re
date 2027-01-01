// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// What headless does with the file that FAF's vault hands out (src/headless/ReplayFile.h).

#include "headless/ReplayFile.h"
#include "online/FafReplay.h"
#include "update/Utf8Path.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace
{
  using scfa::headless::IsFafReplay;
  using scfa::headless::UnpackFafReplay;

  class HeadlessReplayFile : public testing::Test
  {
  protected:
    HeadlessReplayFile()
    {
      const auto* const test = testing::UnitTest::GetInstance()->current_test_info();
      folder = std::filesystem::temp_directory_path() / (std::string("scfa_replay_file_") + test->name());
      std::filesystem::create_directories(folder);
    }
    ~HeadlessReplayFile() override
    {
      std::error_code ignored;
      std::filesystem::remove_all(folder, ignored);
    }

    [[nodiscard]] std::string Save(
      const char* name,
      const std::string_view content
    ) const
    {
      const std::filesystem::path file = folder / moho::PathFromUtf8(name);
      std::ofstream(file, std::ios::binary) << content;
      return moho::PathToUtf8(file);
    }

    std::filesystem::path folder;
  };
} // namespace

TEST_F(
  HeadlessReplayFile,
  OnlyTheFileOfFafIsUnpacked
)
{
  EXPECT_TRUE(IsFafReplay("a/26902315.fafreplay"));
  EXPECT_TRUE(IsFafReplay("26902315.FAFReplay"));
  EXPECT_FALSE(IsFafReplay("26902315.scfareplay"));
  EXPECT_FALSE(IsFafReplay("26902315.fafreplay.scfareplay"));
  EXPECT_FALSE(IsFafReplay("gpgnet://127.0.0.1:15000/4242/Player.SCFAreplay"));
  EXPECT_FALSE(IsFafReplay("replay"));
  EXPECT_FALSE(IsFafReplay(""));
}

TEST_F(
  HeadlessReplayFile,
  TheStreamInItIsTheOneOfTheGame
)
{
  std::string stream = "Supreme Commander v1.50.3841";
  for (int n = 0; n < 5000; ++n) {
    stream += static_cast<char>(n * n);
  }
  const auto packed = scfa::online::EncodeFafReplay(*scfa::online::ParseJson("{\"uid\": 1}"), stream);
  ASSERT_TRUE(packed) << packed.error();
  const auto unpacked = UnpackFafReplay(Save("whole.fafreplay", *packed));
  ASSERT_TRUE(unpacked) << unpacked.error();
  EXPECT_EQ(*unpacked, stream);
}

/**
 * The engine's paths are UTF-8, also where the system reads a char string in another code page.
 */
TEST_F(
  HeadlessReplayFile,
  ItsNameMayHaveLettersOfAnyLanguage
)
{
  const auto packed = scfa::online::EncodeFafReplay(*scfa::online::ParseJson("{\"uid\": 1}"), "stream");
  ASSERT_TRUE(packed) << packed.error();
  const auto unpacked = UnpackFafReplay(Save("\xD0\x98\xD0\xB3\xD1\x80\xD0\xB0 \xE6\x88\xA6.fafreplay", *packed));
  ASSERT_TRUE(unpacked) << unpacked.error();
  EXPECT_EQ(*unpacked, "stream");
}

/**
 * The vault's older files hold a zlib stream behind its size, as base64: here "old stream".
 */
TEST_F(
  HeadlessReplayFile,
  TheOlderFormOfTheFileIsReadToo
)
{
  const auto unpacked = UnpackFafReplay(Save("old.fafreplay", "{\"uid\": 1}\nAAAACnicy89JUSguKUpNzAUAFUgD7A=="));
  ASSERT_TRUE(unpacked) << unpacked.error();
  EXPECT_EQ(*unpacked, "old stream");
}

/**
 * Whoever starts it reads one line, and it has to say which file and what is wrong.
 */
TEST_F(
  HeadlessReplayFile,
  ADamagedOneSaysWhichAndWhy
)
{
  const auto packed = scfa::online::EncodeFafReplay(*scfa::online::ParseJson("{\"uid\": 1}"), std::string(5000, 'x'));
  ASSERT_TRUE(packed) << packed.error();
  for (const std::string& content :
       {std::string(), std::string("no header\n"), packed->substr(0, packed->size() - 5), std::string("{}\n")}) {
    const auto unpacked = UnpackFafReplay(Save("damaged.fafreplay", content));
    ASSERT_FALSE(unpacked) << content.size();
    EXPECT_NE(unpacked.error().find("damaged.fafreplay: "), std::string::npos) << unpacked.error();
  }
  const auto missing = UnpackFafReplay((folder / "missing.fafreplay").string());
  ASSERT_FALSE(missing);
  EXPECT_TRUE(missing.error().starts_with("cannot open ")) << missing.error();
}
