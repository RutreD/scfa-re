// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The crash report's Lua section (src/lua/LuaCrashDump.cpp): every open VM is registered, named VMs and recorded
// script errors show up in it, a VM caught inside a Lua call shows its frames with chunk and line, and an address
// inside a VM's stack is placed in its slot. In the game this only runs from the crash handler, so a test is the only
// way it runs before a crash needs it. States are opened, closed and fail on several threads, so that runs here too.

#include "LuaTestSupport.h"

#include "lua/LuaCrashDump.h"

#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
  std::string gDump;

  std::string Capture(
    void (*write)(std::FILE*)
  )
  {
    std::FILE* const sink = std::tmpfile();
    if (sink == nullptr) {
      return {};
    }
    write(sink);
    std::fflush(sink);
    std::rewind(sink);
    std::string text;
    char buffer[512];
    while (std::fgets(buffer, sizeof(buffer), sink) != nullptr) {
      text += buffer;
    }
    std::fclose(sink);
    return text;
  }

  void WriteSection(
    std::FILE* const sink
  )
  {
    lua::WriteLuaCrashSection(sink, nullptr, nullptr);
  }

  int CountOf(
    const std::string& text,
    const std::string_view part
  )
  {
    int count = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) {
      ++count;
    }
    return count;
  }

  /**
   * The number after "registered VMs: ".
   */
  int RegisteredVms(
    const std::string& section
  )
  {
    constexpr std::string_view kLabel = "registered VMs: ";
    const std::size_t at = section.find(kLabel);
    return at != std::string::npos ? std::stoi(section.substr(at + kLabel.size())) : -1;
  }

  /**
   * A C function a script calls: the section is written while the VM is inside the script's frames.
   */
  int DumpFromInsideLua(
    lua_State* const
  )
  {
    gDump = Capture(&WriteSection);
    return 0;
  }
} // namespace

using scfa_lua_tests::LuaFixture;

TEST_F(
  LuaFixture,
  CrashSectionListsTheVmItsNameAndRecordedErrors
)
{
  lua::NameLuaVm(L(), "crash-dump-test");
  lua::RecordLuaError(L(), "zoo: a recorded script error");
  const std::string section = Capture(&WriteSection);
  EXPECT_NE(section.find("registered VMs: "), std::string::npos) << section;
  EXPECT_NE(section.find("crash-dump-test"), std::string::npos) << section;
  EXPECT_NE(section.find("zoo: a recorded script error"), std::string::npos) << section;
}

TEST_F(
  LuaFixture,
  CrashSectionShowsTheFramesOfARunningScript
)
{
  lua::NameLuaVm(L(), "crash-dump-frames");
  lua_pushstring(L(), "dump");
  lua_pushcclosure(L(), &DumpFromInsideLua, 0);
  lua_settable(L(), LUA_GLOBALSINDEX);
  gDump.clear();
  Run("local function inner(n)\n  local t = { a = n }\n  dump()\n  return t.a\nend\nreturn inner(5)");
  ASSERT_FALSE(gDump.empty());
  EXPECT_NE(gDump.find("crash-dump-frames"), std::string::npos) << gDump;
  EXPECT_NE(gDump.find(" frame(s)"), std::string::npos) << gDump;
  EXPECT_NE(gDump.find(":3 (lineDefined=1"), std::string::npos) << gDump; // inner, at the dump() call
  EXPECT_NE(gDump.find(" frame 0: [C] "), std::string::npos) << gDump;    // dump() itself, a C function
}

TEST(
  LuaCrashDump,
  AnAddressOutsideEveryVmIsLeftUnannotated
)
{
  int local = 0;
  std::FILE* const sink = std::tmpfile();
  ASSERT_NE(sink, nullptr);
  lua::AnnotateLuaAddress(sink, &local);
  lua::AnnotateLuaAddress(sink, nullptr);
  lua::AnnotateLuaAddress(nullptr, &local);
  EXPECT_EQ(std::ftell(sink), 0L);
  std::fclose(sink);
}

/**
 * Every thread opens, names, fails and closes states of its own, as the script precompile helpers do, and leaves one
 * open. The registry then holds those and nothing else, and every error is recorded whole, under its own VM's name.
 */
TEST(
  LuaCrashDump,
  StatesOpenedAndClosedOnSeveralThreadsLeaveTheRegistryExact
)
{
  constexpr int kThreads = 6;
  constexpr int kRounds = 200;
  const int before = RegisteredVms(Capture(&WriteSection));
  ASSERT_GE(before, 0);

  std::vector<std::unique_ptr<LuaPlus::LuaState>> kept(kThreads);
  std::atomic<int> ready = 0;
  std::vector<std::thread> threads;
  for (int index = 0; index < kThreads; ++index) {
    threads.emplace_back([&kept, &ready, index] {
      const std::string name = "race-" + std::to_string(index);
      const std::string error = "error of " + name;
      ++ready;
      while (ready < kThreads) {
        std::this_thread::yield();
      }
      for (int round = 0; round <= kRounds; ++round) {
        auto state = std::make_unique<LuaPlus::LuaState>(LuaPlus::LuaState::LIB_NONE);
        lua::NameLuaVm(state->m_state, name.c_str());
        lua::RecordLuaError(state->m_state, error.c_str());
        if (round == kRounds) {
          kept[index] = std::move(state);
        }
      }
    });
  }
  for (std::thread& thread : threads) {
    thread.join();
  }

  const std::string open = Capture(&WriteSection);
  EXPECT_EQ(RegisteredVms(open), before + kThreads) << open;
  EXPECT_EQ(CountOf(open, ": opened on tid "), before + kThreads) << open;
  int recorded = 0;
  for (int index = 0; index < kThreads; ++index) {
    const std::string name = "race-" + std::to_string(index);
    EXPECT_EQ(CountOf(open, "  " + name + ": opened on tid "), 1) << open;
    recorded += CountOf(open, "  [" + name + "] error of " + name + "\n");
  }
  EXPECT_EQ(recorded, 32) << open; // the ring's size, far fewer than were recorded

  kept.clear();
  const std::string closed = Capture(&WriteSection);
  EXPECT_EQ(RegisteredVms(closed), before) << closed;
  EXPECT_EQ(CountOf(closed, ": opened on tid "), before) << closed;
}

/**
 * The report of a failed assertion is written while the game goes on: a state another thread closes meanwhile is
 * either in the report whole or not at all. A closing state leaves the list before anything of it is freed.
 */
TEST(
  LuaCrashDump,
  AReportWhileStatesOpenAndCloseReadsNoClosedState
)
{
  constexpr int kThreads = 6;
  constexpr int kRounds = 100;
  const int before = RegisteredVms(Capture(&WriteSection));
  ASSERT_GE(before, 0);

  std::atomic<int> running = kThreads;
  std::vector<std::thread> threads;
  for (int index = 0; index < kThreads; ++index) {
    threads.emplace_back([&running, index] {
      const std::string name = "closing-" + std::to_string(index);
      const std::string error = "error of " + name;
      for (int round = 0; round < kRounds; ++round) {
        lua_State* const state = lua_open();
        lua::NameLuaVm(state, name.c_str());
        lua::RecordLuaError(state, error.c_str());
        lua::UnregisterLuaVm(state);
        lua_close(state);
      }
      --running;
    });
  }
  int reports = 0;
  int torn = 0;
  do {
    const std::string section = Capture(&WriteSection);
    ++reports;
    torn += RegisteredVms(section) != CountOf(section, ": opened on tid ") ? 1 : 0;
  } while (running > 0);
  for (std::thread& thread : threads) {
    thread.join();
  }
  EXPECT_EQ(torn, 0) << "of " << reports << " reports";
  EXPECT_EQ(RegisteredVms(Capture(&WriteSection)), before);
}
