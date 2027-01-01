// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A battle that the player only watches, behind the menu or in the benchmark, has no chat (issue #1483): the hook of
// FAF's gamemain.lua switches it off before FAF makes the game's interface (data/scfa/lua/ui/game/gamemain.lua).

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaWatchedBattleChat : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      std::ifstream in(std::string(SCFA_HOOK_LUA_DIR) + "/ui/game/gamemain.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      const std::string hook{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      lua_pushlstring(L(), hook.data(), hook.size());
      lua_setglobal(L(), "hook");
      Run(R"(
        -- the two parts of the hook that decide it: the whole file needs FAF's
        local function Part(first, past)
          local from = assert(string.find(hook, first, 1, true), first)
          return string.sub(hook, from, assert(string.find(hook, past, from, true), past) - 1)
        end
        part = Part('local function MenuBattle()', "--- The battle's HUD hidden") ..
          Part('local battleCreateUI = CreateUI', '-- =====')

        -- a module's functions find each other by name when they are called, as in FAF's
        local function Module(source)
          local env = setmetatable({}, { __index = _G })
          local made = assert(loadstring(source))
          setfenv(made, env)
          made()
          return env
        end

        function WARN(text) table.insert(warned, text) end

        -- Plays the start of a game with these options, and every way a line can come; what the player then has of it.
        function Play(options, replay)
          warned, handlers, windows, lines = {}, {}, 0, 0
          function SessionGetScenarioInfo() return { Options = options } end
          function RegisterChatFunc(func, name) handlers[name] = func end
          modules = { ['/scfa/modules/lua/ui/uiscale.lua'] = { BeginScreen = function() end } }
          if not noChatInFaf then
            modules['/lua/ui/game/chat/ChatInterface.lua'] = Module([[
              local Instance = nil
              function EnsureInstance() if not Instance then Instance = true _G.windows = windows + 1 end end
              function Open() EnsureInstance() end
            ]])
            modules['/lua/ui/game/chat/ChatController.lua'] = Module([[
              function AppendEntry(entry) _G.lines = lines + 1 end
              function OnReceive(sender, msg) AppendEntry({ Name = sender, Text = msg.text }) end
              function Init()
                RegisterChatFunc(OnReceive, 'Chat')
                import('/lua/ui/game/chat/ChatInterface.lua').EnsureInstance()
              end
            ]])
          end
          function import(path)
            if modules[path] then return modules[path] end
            if not string.find(path, '/scfa/', 1, true) then error('no file ' .. path) end
            return { Install = function() end, Apply = function() end, OnGameUI = function() end,
              OnOtherGameUI = function() end }
          end
          local controller = modules['/lua/ui/game/chat/ChatController.lua']
          local captured = controller and controller.OnReceive -- gamemain.lua takes it as the file is read
          function CreateUI() made = true if controller then controller.Init() end end
          made = false
          assert(loadstring(part))()
          CreateUI(replay)
          assert(made, 'the game has its interface')
          if controller then
            if handlers.Chat then handlers.Chat('Ann', { text = 'through the engine' }) end
            import('/lua/ui/game/chat/ChatController.lua').OnReceive('Bob', { text = 'of a computer player' })
            captured('Cat', { text = 'gamemain.lua itself' })
            import('/lua/ui/game/chat/ChatInterface.lua').Open() -- a key
          end
          return (handlers.Chat and 'heard' or 'deaf') .. ', windows ' .. windows .. ', lines ' .. lines
        end
      )");
    }
  };

  TEST_F(
    LuaWatchedBattleChat,
    ABattleBehindTheMenuHasNone
  )
  {
    EXPECT_EQ(Str("return Play({ ScfaMenuBattle = true })"), "deaf, windows 0, lines 0");
    EXPECT_EQ(Str("return Play({ ScfaMenuBattle = 'true' })"), "deaf, windows 0, lines 0");
    EXPECT_EQ(Num("return table.getn(warned)"), 0.0);
  }

  TEST_F(
    LuaWatchedBattleChat,
    TheBenchmarkHasNone
  )
  {
    EXPECT_EQ(Str("return Play({ ScfaBenchmark = true })"), "deaf, windows 0, lines 0");
  }

  TEST_F(
    LuaWatchedBattleChat,
    AGameAndAReplayKeepTheirs
  )
  {
    EXPECT_EQ(Str("return Play({})"), "heard, windows 1, lines 3");
    EXPECT_EQ(Str("return Play({}, true)"), "heard, windows 1, lines 3");
    EXPECT_EQ(Str("return Play({ ScfaMenuBattle = true }, true)"), "heard, windows 1, lines 3");
    EXPECT_EQ(Str("return Play({ ScfaBenchmark = true }, true)"), "heard, windows 1, lines 3");
  }

  TEST_F(
    LuaWatchedBattleChat,
    WithoutFafsChatTheBattleStartsAllTheSame
  )
  {
    Run("noChatInFaf = true");
    EXPECT_EQ(Str("return Play({ ScfaMenuBattle = true })"), "deaf, windows 0, lines 0");
    EXPECT_EQ(Num("return table.getn(warned)"), 1.0);
  }
} // namespace
