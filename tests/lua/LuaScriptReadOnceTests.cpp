// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A session load's scripts (res_PrecompileScripts): the helpers read each script that DiskFindFiles listed, and its
// doscript takes that text instead of opening the file again. Counted in the access trace, which has a line for every
// file that is mapped.

#include "../core/CommitLimit.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/ScriptChunkCache.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/CVFSImpl.h"
#include "platform/EnvNames.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/utils/LocalCache.h"

namespace moho
{
  extern bool res_PrecompileScripts;
}

namespace
{
  using namespace std::chrono_literals;

  constexpr int kScripts = 100;
  constexpr int kMostHelpers = 8; // Precompiler::Add's

  /**
   * A batch writes its compiled scripts to the cache folder, which is fixed on first use: not the player's here.
   */
  void UseOwnCacheFolder()
  {
    const std::string cache = (std::filesystem::path(::testing::TempDir()) / "scfa_script_read_once_cache").string();
#if SCFA_PLATFORM_WINDOWS
    ASSERT_EQ(_putenv_s(SCFA_ENV("SHADER_CACHE_DIR"), cache.c_str()), 0);
#else
    ASSERT_EQ(setenv(SCFA_ENV("SHADER_CACHE_DIR"), cache.c_str(), 1), 0);
#endif
    (void)scfa::LocalCacheDirectory();
  }

  class ScriptReadOnce : public ::testing::Test
  {
  protected:
    static void SetUpTestSuite()
    {
      UseOwnCacheFolder();
    }

    void SetUp() override
    {
      mRoot = std::filesystem::path(::testing::TempDir()) / "scfa_script_read_once";
      std::filesystem::remove_all(mRoot);
      std::filesystem::create_directories(mRoot / "scripts");
      fa::vector<moho::SVFSMountPoint> mounts;
      mounts.push_back(moho::SVFSMountPoint(moho::DISK_PathText(mRoot / "scripts").c_str(), "/scripts"));
      mPrevious = moho::DISK_ExchangeVFS(new moho::CVFSImpl(mounts, mRoot));
      mTrace = std::fopen((mRoot / "trace.txt").string().c_str(), "w");
      ASSERT_NE(mTrace, nullptr);
      moho::DISK_SetAccessTrace(mTrace);
    }

    void TearDown() override
    {
      moho::DISK_SetAccessTrace(nullptr);
      if (mTrace != nullptr) {
        std::fclose(mTrace);
      }
      delete moho::DISK_ExchangeVFS(mPrevious);
      std::error_code ignored;
      std::filesystem::remove_all(mRoot, ignored);
    }

    void Write(
      const std::string& name,
      const std::string& text
    ) const
    {
      std::ofstream(mRoot / "scripts" / name, std::ios::binary) << text;
    }

    /**
     * What DiskFindFiles does with its answer.
     */
    static void ListAndPrecompile()
    {
      fa::vector<fa::string> listed;
      moho::DISK_GetVFS()->EnumerateFiles("/scripts", "*.lua", true, &listed);
      moho::SCR_PrecompileScripts(listed);
    }

    /**
     * How often a file was mapped since the test began.
     */
    [[nodiscard]] int Maps() const
    {
      moho::DISK_SetAccessTrace(mTrace); // writes out what is buffered
      std::ifstream trace(mRoot / "trace.txt");
      int maps = 0;
      for (std::string line; std::getline(trace, line);) {
        maps += line.starts_with("map ") ? 1 : 0;
      }
      return maps;
    }

    /**
     * The text of a script, once a helper has it; empty after ten seconds without.
     */
    [[nodiscard]] static std::string WaitForText(
      const char* const mountedPath
    )
    {
      fa::string diskPath;
      moho::DISK_GetVFS()->FindFile(&diskPath, mountedPath, nullptr);
      for (const auto start = std::chrono::steady_clock::now(); std::chrono::steady_clock::now() - start < 10s;) {
        const scfa::MemBuffer<const char> text = moho::SCR_TakePrecompiledText(diskPath.view());
        if (text.mBegin != nullptr) {
          EXPECT_EQ(moho::SCR_TakePrecompiledText(diskPath.view()).mBegin, nullptr) << "taken twice";
          return {text.mBegin, text.mEnd};
        }
        std::this_thread::sleep_for(1ms);
      }
      return {};
    }

    std::filesystem::path mRoot;
    std::FILE* mTrace = nullptr;
    moho::CVirtualFileSystem* mPrevious = nullptr;
  };

  TEST_F(
    ScriptReadOnce,
    ADoscriptOpensNoFileThatAHelperHasRead
  )
  {
    for (int index = 0; index < kScripts; ++index) {
      Write("s" + std::to_string(index) + ".lua", "Sum = (Sum or 0) + " + std::to_string(index));
    }
    LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
    const moho::ScriptChunkCacheBatch batch;
    ListAndPrecompile();
    for (const auto start = std::chrono::steady_clock::now();
         Maps() < kScripts && std::chrono::steady_clock::now() - start < 10s;) {
      std::this_thread::sleep_for(1ms);
    }
    ASSERT_EQ(Maps(), kScripts);

    for (int index = 0; index < kScripts; ++index) {
      ASSERT_TRUE(moho::SCR_LuaDoScript(&state, ("/scripts/s" + std::to_string(index) + ".lua").c_str(), nullptr));
    }
    EXPECT_EQ(state.GetGlobal("Sum").GetInteger(), kScripts * (kScripts - 1) / 2);
    // A file counts as mapped a moment before its text is there, so each helper's last one may be opened again.
    EXPECT_LE(Maps(), kScripts + kMostHelpers);
  }

  TEST_F(
    ScriptReadOnce,
    TheTextIsTheFileEndedWithANewline
  )
  {
    Write("without.lua", "A = 1");
    Write("with.lua", "A = 1\n");
    const moho::ScriptChunkCacheBatch batch;
    ListAndPrecompile();
    EXPECT_EQ(WaitForText("/scripts/without.lua"), "A = 1\n");
    EXPECT_EQ(WaitForText("/scripts/with.lua"), "A = 1\n");
  }

  TEST_F(
    ScriptReadOnce,
    NoTextOutlivesItsBatch
  )
  {
    Write("first.lua", "A = 1\n");
    Write("second.lua", "A = 2\n");
    fa::string first;
    moho::DISK_GetVFS()->FindFile(&first, "/scripts/first.lua", nullptr);
    {
      const moho::ScriptChunkCacheBatch batch;
      ListAndPrecompile();
      EXPECT_EQ(WaitForText("/scripts/second.lua"), "A = 2\n");
    }
    EXPECT_EQ(moho::SCR_TakePrecompiledText(first.view()).mBegin, nullptr) << "outside a batch";
    const moho::ScriptChunkCacheBatch next;
    EXPECT_EQ(moho::SCR_TakePrecompiledText(first.view()).mBegin, nullptr) << "in the next batch";
  }

  /**
   * The file of compiled scripts is megabytes and only spares time (issue #1415): refused memory for it once ended the
   * load of the session.
   */
  TEST(
    ScriptFileDeathTest,
    WithoutMemoryForTheirFileTheScriptsAreCompiled
  )
  {
    UseOwnCacheFolder();
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || SCFA_PLATFORM_MACOS
    GTEST_SKIP() << "cannot work here: a sanitizer needs memory of its own for each block, and macOS keeps to no limit";
#else
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    const std::string file = scfa::LocalCacheDirectory() + "script-chunks.bin";
    constexpr std::size_t kFileBytes = std::size_t{64} << 20;
    std::ofstream(file, std::ios::binary) << 'x';
    std::filesystem::resize_file(file, kFileBytes);
    EXPECT_EXIT(
      {
        LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
        const CommitLimit limit(kFileBytes / 4); // room for the scripts and for the other threads, not for the file
        try {
          for (int batch = 0; batch < 2; ++batch) {
            const moho::ScriptChunkCacheBatch open;
            (void)moho::SCR_LoadScriptChunk(state.GetCState(), "One = 1", "@one.lua"); // something to write
          }
        } catch (const std::bad_alloc&) {
          std::_Exit(2);
        }
        const bool asked = scfa::RefusedCount(scfa::RefusableRequest::CacheFile) == 2u; // by each of them
        // Not 3: on Windows a program ends with that when another thread's exception meets no handler.
        std::_Exit(!limit.Holds() ? 4 : asked ? 0 : 5);
      },
      ::testing::ExitedWithCode(0),
      ""
    );
    std::error_code error;
    EXPECT_EQ(std::filesystem::file_size(file, error), kFileBytes) << "the file is left as it is";
    std::filesystem::remove(file, error);
#endif
  }

  TEST_F(
    ScriptReadOnce,
    WithoutHelpersEachScriptIsReadByItsDoscript
  )
  {
    Write("alone.lua", "Alone = 7");
    moho::res_PrecompileScripts = false;
    LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
    {
      const moho::ScriptChunkCacheBatch batch;
      ListAndPrecompile();
      EXPECT_TRUE(moho::SCR_LuaDoScript(&state, "/scripts/alone.lua", nullptr));
    }
    moho::res_PrecompileScripts = true;
    EXPECT_EQ(state.GetGlobal("Alone").GetInteger(), 7);
    EXPECT_EQ(Maps(), 1);
  }
} // namespace
