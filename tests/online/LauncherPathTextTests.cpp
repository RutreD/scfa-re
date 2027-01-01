// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #522): the launcher's paths as text (moho/app/LauncherPaths.h) keep every
// alphabet, whatever the system's own code page is.

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>

#include "moho/app/LauncherPaths.h"

namespace
{
  namespace fs = std::filesystem;

  /**
   * "Иван", "测试" and "José": no Windows code page but UTF-8 has all three.
   */
  const std::string kNames[] = {"\xD0\x98\xD0\xB2\xD0\xB0\xD0\xBD", "\xE6\xB5\x8B\xE8\xAF\x95", "Jos\xC3\xA9"};
} // namespace

TEST(
  LauncherPathText,
  EveryAlphabetComesBackAsItWas
)
{
  for (const std::string& name : kNames) {
    EXPECT_EQ(moho::PathToUtf8(moho::PathFromUtf8(name)), name);
  }
  EXPECT_EQ(moho::PathToUtf8({}), "");
  EXPECT_TRUE(moho::PathFromUtf8("").empty());
}

TEST(
  LauncherPathText,
  BytesThatAreNotUtf8DoNotThrow
)
{
  EXPECT_NO_THROW((void)moho::PathToUtf8(moho::PathFromUtf8("bad \xFF\xFE name")));
}

TEST(
  LauncherPathText,
  TheGamesFolderIsFoundUnderAnyUserName
)
{
  const fs::path root = fs::temp_directory_path() / "faf-launcher-path-text";
  std::error_code ignored;
  for (const std::string& name : kNames) {
    const fs::path folder = root / moho::PathFromUtf8(name) / "replays";
    fs::create_directories(folder);
    std::ofstream(folder / "LastGame.SCFAReplay") << "x";
    // As the engine spells it: UTF-8, with a separator at its end.
    const std::string engine = moho::PathToUtf8(root) + "/" + name + "\\replays\\";
    EXPECT_TRUE(fs::exists(moho::NativeFolder(engine) / "LastGame.SCFAReplay")) << name;
  }
  fs::remove_all(root, ignored);
}

/**
 * A player may take the folder away while the game runs: the first replay after that ended the game, as nothing above
 * its folder was there.
 */
TEST(
  LauncherPathText,
  AFolderIsMadeWithThoseAboveIt
)
{
  const fs::path root = fs::temp_directory_path() / "scfa-launcher-make-folder";
  std::error_code ignored;
  fs::remove_all(root, ignored);
  fs::create_directories(root);
  const std::string engine = moho::PathToUtf8(root) + "/My Games\\Gas Powered Games\\replays\\" + kNames[2] + "\\";
  moho::MakeFolder(engine);
  EXPECT_TRUE(fs::is_directory(root / "My Games" / "Gas Powered Games" / "replays" / moho::PathFromUtf8(kNames[2])));
  EXPECT_NO_THROW(moho::MakeFolder(engine)) << "one that is there already";
  std::ofstream(root / "file") << "x";
  EXPECT_THROW(moho::MakeFolder(moho::PathToUtf8(root) + "/file\\replays\\"), std::runtime_error);
  fs::remove_all(root, ignored);
}
