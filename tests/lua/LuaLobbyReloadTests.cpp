// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Added in our engine implementation: a second lobby in one process launches with its own settings
// (data/scfa/modules/lua/ui/lobby/reload.lua), and a "last game" preset that can't be saved doesn't stop the launch
// (data/scfa/lua/ui/lobby/presets.lua). The import here records who imported a module as it loaded, as FAF's does; the
// lobby and the presets are stand-ins that hold each other as FAF's files do.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  std::string ReadScript(
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << path;
    return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  class LuaLobbyReload : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        warned = {}
        function WARN(text) table.insert(warned, text) end
        __modules, files, loads = {}, {}, {}
        function import(name)
          if __modules[name] then return __modules[name] end
          local info = { name = name, used_by = {}, track_imports = true }
          local module = setmetatable({ __moduleinfo = info }, { __index = _G })
          module.import = function(other)
            local imported = import(other)
            if info.track_imports then imported.__moduleinfo.used_by[name] = true end
            return imported
          end
          __modules[name] = module
          loads[name] = (loads[name] or 0) + 1
          files[name](module)
          info.track_imports = false
          return module
        end

        LOBBY, PRESETS = '/lua/ui/lobby/lobby.lua', '/lua/ui/lobby/presets.lua'
        files[LOBBY] = function(module)
          local presets = module.import(PRESETS)
          local gameInfo = { GameOptions = {} }
          module.GetGameSettings = function() return gameInfo end
          module.Launch = function()
            presets.SaveLastGamePreset()
            launched = gameInfo.GameOptions.ScenarioFile
          end
        end
        files[PRESETS] = function(module)
          local lobby = module.import(LOBBY)
          module.SaveLastGamePreset = function()
            local map = lobby.GetGameSettings().GameOptions.ScenarioFile
            if not map then error('string expected but got nil') end
            saved = map
          end
        end
        files['/lua/multiplayer/gpgnet.lua'] = function() end
        files['/lua/ui/uiutil.lua'] = function() end
      )");
      const std::string hooks = SCFA_HOOK_LUA_DIR;
      Run(
        "reload = setmetatable({}, { __index = _G })\nlocal function Load()\n" +
        ReadScript(hooks + "/../modules/lua/ui/lobby/reload.lua") + "\nend\nsetfenv(Load, reload)\nLoad()"
      );
      m_presetsHook = ReadScript(hooks + "/ui/lobby/presets.lua");
      m_autolobbyHook = ReadScript(hooks + "/ui/lobby/autolobby.lua");
    }

    /**
     * The matchmaker's lobby, open: FAF's file with its file-local lobby, the hook in one chunk with it, and its
     * screen.
     */
    void OpenAutolobby()
    {
      Run(R"(
        AUTO, SCREEN = '/lua/ui/lobby/autolobby.lua', '/lua/ui/lobby/autolobby/autolobbyinterface.lua'
        function IsDestroyed(object) return object.destroyed == true end
        closed = {}
        function Closable(name)
          return { Destroy = function(self) self.destroyed = true table.insert(closed, name) end }
        end
        screen = Closable('screen')
        files[SCREEN] = function(module) module.GetSingleton = function() return screen end end
      )");
      Run(
        "files[AUTO] = function(module)\nlocal function Load()\nlocal AutolobbyCommunicationsInstance = false\n"
        "function CreateLobby() AutolobbyCommunicationsInstance = Closable('lobby') "
        "return AutolobbyCommunicationsInstance end\n" +
        m_autolobbyHook + "\nend\nsetfenv(Load, module)\nLoad()\nend\nlobby = import(AUTO).CreateLobby()"
      );
    }

    std::string m_presetsHook;
    std::string m_autolobbyHook;
  };

  TEST_F(
    LuaLobbyReload,
    TheNextLobbyLaunchesWithItsOwnMapAfterOneThatNeverReachedItsHost
  )
  {
    Run(R"(
      import(LOBBY) -- left before its host answered: no map
      reload.ForgetLobby()
      local second = import(LOBBY)
      second.GetGameSettings().GameOptions.ScenarioFile = 'second'
      second.Launch()
      assert(launched == 'second' and saved == 'second')

      reload.ForgetLobby()
      local third = import(LOBBY)
      third.GetGameSettings().GameOptions.ScenarioFile = 'third'
      third.Launch()
      assert(launched == 'third' and saved == 'third')
      assert(loads[LOBBY] == 3 and loads[PRESETS] == 3)
    )");
  }

  TEST_F(
    LuaLobbyReload,
    ModulesThatDontHoldTheLobbyStayLoaded
  )
  {
    Run(R"(
      reload.ForgetLobby() -- nothing is loaded yet
      import(LOBBY)
      import('/lua/multiplayer/gpgnet.lua')
      local kept = import('/lua/ui/uiutil.lua')
      reload.ForgetLobby()
      assert(not __modules[LOBBY] and not __modules[PRESETS] and not __modules['/lua/multiplayer/gpgnet.lua'])
      assert(__modules['/lua/ui/uiutil.lua'] == kept)
    )");
  }

  TEST_F(
    LuaLobbyReload,
    LeavingTheMatchmakersLobbyClosesItAndItsScreenOnce
  )
  {
    OpenAutolobby();
    Run(R"(
      -- FAF's custom lobby may be loaded without being open: leaving a match must not touch it.
      import(LOBBY).ReturnToMenu = function() table.insert(closed, 'custom') return true end
      reload.LeaveLobby()
      assert(table.concat(closed, ' ') == 'lobby screen', table.concat(closed, ' '))
      assert(import(AUTO).ReturnToMenu(false) == false)
      assert(table.concat(closed, ' ') == 'lobby screen' and table.getn(warned) == 0)
    )");
  }

  TEST_F(
    LuaLobbyReload,
    ALobbyThatClosedItselfIsLeftAlone
  )
  {
    // FAF's controller ends the lobby and the screen itself, as the game starts or its failure window is closed.
    OpenAutolobby();
    Run(R"(
      lobby:Destroy()
      screen:Destroy()
      reload.LeaveLobby()
      assert(table.concat(closed, ' ') == 'lobby screen' and table.getn(warned) == 0)
    )");
  }

  TEST_F(
    LuaLobbyReload,
    LeavingACustomLobbyGoesItsOwnWay
  )
  {
    Run(R"(
      reload.LeaveLobby() -- none is loaded
      import(LOBBY).ReturnToMenu = function(reconnect) left = reconnect end
      reload.LeaveLobby()
      assert(left == false and table.getn(warned) == 0)
      import(LOBBY).ReturnToMenu = function() error('no screen') end
      reload.LeaveLobby()
      assert(table.getn(warned) == 1 and string.find(warned[1], 'no screen', 1, true))
    )");
  }

  TEST_F(
    LuaLobbyReload,
    APresetThatCantBeSavedIsLoggedAndTheLaunchGoesOn
  )
  {
    // The hook runs in one chunk with FAF's file, as the engine loads them.
    Run("function CreateUI() end\nfunction SaveLastGamePreset() error('no map') end\n" + m_presetsHook);
    Run(R"(
      SaveLastGamePreset()
      assert(table.getn(warned) == 1 and string.find(warned[1], 'no map', 1, true))
    )");
  }
} // namespace
