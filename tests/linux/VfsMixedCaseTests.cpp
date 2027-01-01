// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Issue #530: DiskFindFiles('/mods/RNGAI/', '*.*') on Linux, as a mod checks its own files. The mod's
// folder is spelled in mixed case on a case-sensitive file system and mounted the way FAF's init file
// mounts mods (the folder name lowered: "<vault>/mods/rngai" as "/mods/rngai"). The listing has every
// file a pattern ending in '*' matches, and DiskGetFileInfo finds each one, as the shipped game does.

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/sim/CVFSImpl.h"

namespace
{
  class VfsMixedCase : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      char pattern[] = "/tmp/faf-vfs-case-XXXXXX";
      ASSERT_NE(::mkdtemp(pattern), nullptr);
      mRoot = pattern;
      mVault = mRoot / "My Vault";
      Write(mVault / "mods" / "RNGAI" / "mod_info.lua", "name = 'RNGAI'\n");
      Write(mVault / "mods" / "RNGAI" / "lua" / "AI" / "RNGDebug.lua", "-- debug\n");
      Write(mVault / "mods" / "RNGAI" / "Hook" / "lua" / "simInit.lua", "-- hook\n");
      Write(mVault / "mods" / "RNGAI" / "LICENSE", "license\n");
      moho::FILE_EnsureWaitHandleSet();
    }

    void TearDown() override
    {
      std::error_code ignored;
      std::filesystem::remove_all(mRoot, ignored);
    }

    static void Write(
      const std::filesystem::path& path,
      const std::string& text
    )
    {
      std::filesystem::create_directories(path.parent_path());
      std::ofstream(path) << text;
    }

    /**
     * init_faf.lua's MountModContent: `MountDirectory(dir .. "/" .. mod, "/mods/" .. mod)`, mod lowered.
     */
    [[nodiscard]] moho::CVFSImpl* MountLikeFaf() const
    {
      fa::vector<moho::SVFSMountPoint> mounts;
      const std::string dir = (mVault / "mods").string() + "/rngai";
      mounts.push_back(moho::SVFSMountPoint(dir.c_str(), "/mods/rngai"));
      return new moho::CVFSImpl(mounts, mRoot);
    }

    std::filesystem::path mRoot;
    std::filesystem::path mVault;
  };

  TEST_F(
    VfsMixedCase,
    ListsTheModFromTheModsFolder
  )
  {
    moho::CVFSImpl* const vfs = MountLikeFaf();
    fa::vector<fa::string> listed;
    vfs->EnumerateFiles("/mods/", "*.*", true, &listed);
    bool foundInfo = false;
    for (const fa::string& path : listed) {
      foundInfo = foundInfo || path.view() == "/mods/rngai/mod_info.lua";
    }
    EXPECT_TRUE(foundInfo) << "listed " << listed.size() << " paths";
    delete vfs;
  }

  TEST_F(
    VfsMixedCase,
    ListsEveryFileOfTheMod
  )
  {
    moho::CVFSImpl* const vfs = MountLikeFaf();
    fa::vector<fa::string> listed;
    vfs->EnumerateFiles("/mods/RNGAI/", "*.*", true, &listed);
    ASSERT_EQ(listed.size(), 3u);
    EXPECT_EQ(listed[0].view(), "/mods/rngai/hook/lua/siminit.lua");
    EXPECT_EQ(listed[1].view(), "/mods/rngai/lua/ai/rngdebug.lua");
    EXPECT_EQ(listed[2].view(), "/mods/rngai/mod_info.lua");
    // "*.*" wants a dot, and '*' takes it.
    fa::vector<fa::string> everything;
    vfs->EnumerateFiles("/mods/rngai", "*", true, &everything);
    ASSERT_EQ(everything.size(), 4u);
    EXPECT_EQ(everything[0].view(), "/mods/rngai/hook/lua/siminit.lua");
    EXPECT_EQ(everything[1].view(), "/mods/rngai/license");
    for (const fa::string& path : listed) {
      moho::SDiskFileInfo info{};
      EXPECT_TRUE(vfs->GetFileInfo(path.c_str(), &info)) << path.c_str();
      EXPECT_GT(info.mFileSize, 0u) << path.c_str();
    }
    delete vfs;
  }

  /**
   * The reporter's check through the Lua functions themselves: DiskFindFiles, then DiskGetFileInfo's
   * SizeBytes for each listed file.
   */
  TEST_F(
    VfsMixedCase,
    DiskFindFilesFromLua
  )
  {
    moho::CVFSImpl* const vfs = MountLikeFaf();
    moho::CVirtualFileSystem* const previous = moho::DISK_ExchangeVFS(vfs);
    std::uintmax_t bytes = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(mVault / "mods" / "RNGAI")) {
      const std::string name = entry.path().filename().string();
      if (entry.is_regular_file() && name.find('.') != std::string::npos) {
        bytes += entry.file_size();
      }
    }

    LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
    lua_State* const L = state.GetCState();
    lua_register(L, "DiskFindFiles", &moho::cfunc_DiskFindFiles);
    lua_register(L, "DiskGetFileInfo", &moho::cfunc_DiskGetFileInfo);
    const std::string source = "local count, bytes = 0, 0\n"
                               "for _, path in DiskFindFiles('/mods/RNGAI/', '*.*') do\n"
                               "  count = count + 1\n"
                               "  bytes = bytes + DiskGetFileInfo(path).SizeBytes\n"
                               "end\n"
                               "return count .. ' ' .. bytes";
    ASSERT_EQ(luaL_loadbuffer(L, source.data(), source.size(), "=test"), 0);
    ASSERT_EQ(LuaCallProtected(L, 0, 1), 0) << lua_tostring(L, -1);
    const char* const result = lua_tostring(L, -1);
    EXPECT_EQ(std::string(result != nullptr ? result : "(nil)"), "3 " + std::to_string(bytes));

    (void)moho::DISK_ExchangeVFS(previous);
    delete vfs;
  }
} // namespace
