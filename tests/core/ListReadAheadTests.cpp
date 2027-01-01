// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The menu's list files, read ahead when it starts (ui_ListReadAhead): which mounted folders count, and which files
// below them are read.

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "moho/misc/ListReadAhead.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/CVFSImpl.h"

namespace
{
  class ListReadAhead : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      mRoot = std::filesystem::path(::testing::TempDir()) / "scfa_list_read_ahead";
      std::filesystem::remove_all(mRoot);
    }

    void TearDown() override
    {
      std::error_code error;
      std::filesystem::remove_all(mRoot, error);
    }

    void Write(
      const std::string& name,
      const std::size_t bytes = 10
    ) const
    {
      std::filesystem::create_directories((mRoot / name).parent_path());
      std::ofstream(mRoot / name, std::ios::binary) << std::string(bytes, 'x');
    }

    [[nodiscard]] moho::SVFSMountPoint Mounted(
      const std::string& folder,
      const char* const point
    ) const
    {
      return moho::SVFSMountPoint(moho::DISK_PathText(mRoot / folder).c_str(), point);
    }

    std::filesystem::path mRoot;
  };

  TEST_F(
    ListReadAhead,
    TheListFilesOfEveryMapAndModAreRead
  )
  {
    Write("maps/one/one_scenario.lua", 40000); // more than one read
    Write("maps/one/one_save.lua");
    Write("maps/one/one_options.lua");
    Write("maps/one/one_strings.lua");
    Write("maps/two/Two_Scenario.LUA");
    Write("maps/empty/readme.txt");
    Write("mods/a/mod_info.lua");
    Write("mods/a/lua/mod_info.lua.bak");
    Write("mods/pack/inner/mod_info.lua");
    const std::vector<std::filesystem::path> folders{
      mRoot / "maps/one", mRoot / "maps/two", mRoot / "maps/empty", mRoot / "mods/a", mRoot / "mods/pack"
    };
    EXPECT_EQ(moho::UI_ReadListFiles(folders, 8).files, 6u);
    EXPECT_EQ(moho::UI_ReadListFiles(folders, 8).bytes, 40050u);
    EXPECT_EQ(moho::UI_ReadListFiles(folders, 1).files, 6u);
    EXPECT_EQ(moho::UI_ReadListFiles({mRoot}, 8).files, 6u); // one folder that holds them all
  }

  TEST_F(
    ListReadAhead,
    AFolderThatIsGoneIsLeftOut
  )
  {
    Write("maps/one/one_scenario.lua");
    EXPECT_EQ(moho::UI_ReadListFiles({mRoot / "maps/gone", mRoot / "maps/one"}, 8).files, 1u);
    EXPECT_EQ(moho::UI_ReadListFiles({}, 8).files, 0u);
  }

  TEST_F(
    ListReadAhead,
    OnlyTheFoldersOfMapsAndModsCount
  )
  {
    fa::vector<moho::SVFSMountPoint> mountpoints;
    mountpoints.push_back(Mounted("game", "/"));
    mountpoints.push_back(Mounted("maps/one", "/maps/one/"));
    mountpoints.push_back(Mounted("movies", "/movies/"));
    mountpoints.push_back(Mounted("all maps", "/maps/"));
    mountpoints.push_back(Mounted("mods/a", "/mods/a/"));
    mountpoints.push_back(Mounted("mapsets", "/mapsets/"));
    const std::vector<std::filesystem::path> folders = moho::UI_ListFolders(mountpoints);
    ASSERT_EQ(folders.size(), 3u);
    EXPECT_EQ(folders[0], mRoot / "maps/one");
    EXPECT_EQ(folders[1], mRoot / "all maps");
    EXPECT_EQ(folders[2], mRoot / "mods/a");
  }
} // namespace
