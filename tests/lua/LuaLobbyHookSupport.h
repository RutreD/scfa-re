// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// scfa-re's hook of FAF's lobby (data/scfa/lua/ui/lobby/lobby.lua) without FAF's lobby: the engine appends the hook to
// FAF's lua/ui/lobby/lobby.lua, so the hook reads FAF's file-level names (GUI, gameInfo, lobbyComm, CreateUI, ...).
// Here they are globals a test sets before or after loading the hook. ForkThread runs a thread to its first wait;
// RunThreads() resumes every waiting thread once (one "frame"). Preferences, console commands and imports are
// tables a test can fill or read: lobbyPrefs, lobbyCommands, lobbyImports.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace scfa_lua_tests
{
  inline constexpr const char* kLobbyHookPrelude = R"(
    function LOG() end
    function WARN() end
    function SPEW() end
    lobbyImports = {}
    lobbyImports['/scfa/modules/lua/ui/windowlook.lua'] = { Open = function(_, open, ...) return open(unpack(arg)) end }
    function import(path) return lobbyImports[path] or {} end
    function HasCommandLineArg() return false end
    function GetCommandLineArg() return nil end
    lobbyPrefs = {}
    function GetPreference(key, default)
      local value = lobbyPrefs[key]
      if value == nil then return default end
      return value
    end
    function SetPreference(key, value) lobbyPrefs[key] = value end
    Prefs = { GetOption = function(key) return lobbyPrefs[key] end }
    lobbyCommands = {}
    function ConExecute(command) table.insert(lobbyCommands, command) end
    function IsDestroyed(control) return control == nil or control.destroyed == true end
    function ShowLobbyOptionsDialog() end
    local waiting = {}
    function ForkThread(callback, a, b, c)
      local thread = coroutine.create(callback)
      local ok, problem = coroutine.resume(thread, a, b, c)
      if not ok then error(problem) end
      if coroutine.status(thread) ~= 'dead' then table.insert(waiting, thread) end
      return thread
    end
    function WaitSeconds() coroutine.yield() end
    function WaitFrames() coroutine.yield() end
    function RunThreads()
      local current = waiting
      waiting = {}
      for _, thread in current do
        local ok, problem = coroutine.resume(thread)
        if not ok then error(problem) end
        if coroutine.status(thread) ~= 'dead' then table.insert(waiting, thread) end
      end
    end
    function ThreadCount() return table.getn(waiting) end
    singlePlayer = false
    localPlayerID = '10'
    GUI = { uiCreated = true }
    gameInfo = { PlayerOptions = {}, Observers = {}, ClosedSlots = {}, GameOptions = {} }
    function CreateUI() end
    function UpdateGame() end
    function refreshObserverList() end
  )";

  /**
   * Loads the prelude, then the hook as the engine appends it.
   */
  class LuaLobbyHookFixture : public LuaFixture
  {
  protected:
    /**
     * Lua run after the prelude and before the hook: stand-ins for FAF's names the hook wraps as it loads.
     */
    virtual const char* BeforeHook() const
    {
      return "";
    }

    /**
     * After that Lua: modules (LoadModule) the hook asks for as it loads.
     */
    virtual void LoadModules() {}

    void SetUp() override
    {
      Run(kLobbyHookPrelude);
      Run(BeforeHook());
      LoadModules();
      const std::string path = std::string(SCFA_HOOK_LUA_DIR) + "/ui/lobby/lobby.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
    }
  };
} // namespace scfa_lua_tests
