// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A script calls an engine function that finds no memory (scfa/core/memory/MemoryRefusal.h, issue #1415): that is no
// error of the script, which could catch it and go on, but the end of the game with the number of bytes. Every other
// exception is a script error as before.

#include "LuaTestSupport.h"

#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/utils/Global.h"

#include <cstdio>
#include <cstdlib>
#include <new>
#include <stdexcept>
#include <string>

using scfa_lua_tests::Contains;
using scfa_lua_tests::LuaFixture;

namespace
{
  constexpr int kEnded = 9;

  void EndWithTheText(
    const char* const message
  )
  {
    std::fprintf(stderr, "ended: %s\n", message);
    std::fflush(stderr);
    std::_Exit(kEnded);
  }

  int Refuse(
    lua_State*
  )
  {
    scfa::MemoryRefused::Throw(4321);
  }

  int RefuseALargeOne(
    lua_State*
  )
  {
    scfa::MemoryRefused::Throw(scfa::RefusalRule::kLarge);
  }

  int RefuseFromALibrary(
    lua_State*
  )
  {
    throw std::bad_alloc();
  }

  int Fail(
    lua_State*
  )
  {
    throw std::runtime_error("the engine's own error");
  }

  class MemoryRefusalDeathTest : public LuaFixture
  {
  protected:
    void SetUp() override
    {
      GTEST_FLAG_SET(death_test_style, "threadsafe");
      lua_register(L(), "refuse", &Refuse);
      lua_register(L(), "refuseALargeOne", &RefuseALargeOne);
      lua_register(L(), "refuseFromALibrary", &RefuseFromALibrary);
      lua_register(L(), "fail", &Fail);
    }

    /**
     * Runs `source` with the game's end in place; ends with 0 when the script went on.
     */
    [[noreturn]] void RunToTheEnd(
      const std::string& source
    )
    {
      (void)scfa::SetDieHandler(&EndWithTheText);
      scfa::RefusalsEndTheProgram();
      (void)Run(source);
      std::_Exit(0);
    }
  };
} // namespace

TEST_F(
  MemoryRefusalDeathTest,
  NoScriptCatchesOne
)
{
  EXPECT_EXIT(
    RunToTheEnd("pcall(refuse) return 1"),
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory: 4321 bytes were asked for"
  );
  EXPECT_EXIT(
    RunToTheEnd("pcall(function() local t = {} t.x = refuse() end) return 1"),
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory: 4321 bytes were asked for"
  );
  EXPECT_EXIT(
    RunToTheEnd("pcall(refuseFromALibrary) return 1"),
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory .how much was asked for is not known"
  );
}

TEST_F(
  MemoryRefusalDeathTest,
  NoScriptThreadHidesOne
)
{
  EXPECT_EXIT(
    RunToTheEnd("local co = coroutine.create(function() refuse() end) coroutine.resume(co) return 1"),
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory: 4321 bytes were asked for"
  );
  EXPECT_EXIT(
    RunToTheEnd("coroutine.resume(coroutine.create(function() refuseFromALibrary() end)) return 1"),
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory .how much was asked for is not known"
  );
  EXPECT_EXIT(
    RunToTheEnd(
      "local co = coroutine.create(function() coroutine.yield() refuse() end)"
      " coroutine.resume(co) coroutine.resume(co) return 1"
    ),
    ::testing::ExitedWithCode(kEnded),
    "ended: The system gave no memory: 4321 bytes were asked for"
  );
}

/**
 * A damaged file asks for any size: where the interface's script opens it, that is an error of the file. The simulation
 * makes no difference between sizes.
 */
TEST_F(
  MemoryRefusalDeathTest,
  ALargeOneIsAnErrorOfTheInterfaceOnly
)
{
  const std::string source = "local ok, text = pcall(refuseALargeOne) return tostring(ok) .. ' ' .. tostring(text)";
  const std::string resumed = "local ok, text = coroutine.resume(coroutine.create(function() refuseALargeOne() end))"
                              " return tostring(ok) .. ' ' .. tostring(text)";
  {
    const scfa::WithRefusalRule game(scfa::RefusalRule(&scfa::EndGameForRefusedMemory, scfa::RefusalRule::kLarge));
    for (const std::string& script : {source, resumed}) {
      const std::string caught = Str(script);
      EXPECT_TRUE(Contains(caught, "false")) << caught;
      EXPECT_TRUE(Contains(caught, "1048576 bytes were asked for")) << caught;
    }
  }
  for (const std::string& script : {source, resumed}) {
    EXPECT_EXIT(
      {
        const scfa::RefusalEndsGame simulation;
        RunToTheEnd(script);
      },
      ::testing::ExitedWithCode(kEnded),
      "ended: The system gave no memory: 1048576 bytes were asked for"
    );
  }
}

/**
 * Inside something that the game can do without, the scope around it gets the error.
 */
TEST_F(
  MemoryRefusalDeathTest,
  WhatMayBeRefusedDoesNotEndTheGameInAScript
)
{
  const scfa::MayBeRefused save(scfa::RefusableRequest::SavedGame);
  for (const char* const function : {"refuse", "refuseFromALibrary"}) {
    const std::string caught = Str(std::string("return tostring((pcall(") + function + ")))");
    EXPECT_TRUE(Contains(caught, "false")) << function << ": " << caught;
  }
}

TEST_F(
  MemoryRefusalDeathTest,
  EveryOtherErrorIsTheScripts
)
{
  const std::string caught = Str("local ok, text = pcall(fail) return tostring(ok) .. ' ' .. tostring(text)");
  EXPECT_TRUE(Contains(caught, "false")) << caught;
  EXPECT_TRUE(Contains(caught, "the engine's own error")) << caught;
  const std::string resumed = Str(
    "local ok, text = coroutine.resume(coroutine.create(function() fail() end))"
    " return tostring(ok) .. ' ' .. tostring(text)"
  );
  EXPECT_TRUE(Contains(resumed, "false")) << resumed;
  EXPECT_TRUE(Contains(resumed, "the engine's own error")) << resumed;
}
