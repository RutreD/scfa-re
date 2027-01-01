// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The hotkey labels of a player who never changed a key (data/scfa/lua/keymap/hotkeylabels.lua) or has just got a
// profile (launcher.lua).

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  [[nodiscard]] std::string ReadLuaFile(
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << path;
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  using LuaHotkeyLabels = scfa_lua_tests::LuaFixture;

  TEST_F(
    LuaHotkeyLabels,
    ShowThePresetsKeysUntilThePlayerHasAKeyMapOfTheirOwn
  )
  {
    Run(R"LUA(
      profile = { options = 'the options' }
      modules = {
        ['/lua/user/prefs.lua'] = { GetFromCurrentProfile = function(key) return profile[key] end,
          GetOption = function() return 'an option' end },
        ['/lua/keymap/keymapper.lua'] = { GetDefaultKeyMap = function() return { A = 'attack' } end },
      }
      function import(path) return modules[path] end
    )LUA");
    // FAF's file, as far as the hook changes it: what it reads through its local Prefs.
    Run(
      "local Prefs = import('/lua/user/prefs.lua')\n"
      "function Read(key) return Prefs.GetFromCurrentProfile(key) end\n"
      "function Option() return Prefs.GetOption('any') end\n" +
      ReadLuaFile(std::string(SCFA_HOOK_LUA_DIR) + "/keymap/hotkeylabels.lua")
    );
    EXPECT_EQ(Str("return Read('UserKeyMap').A"), "attack");
    EXPECT_EQ(Str("return Read('options')"), "the options");
    EXPECT_TRUE(Bool("return Read('UserKeyMapName') == nil"));
    // A mod's hook of the same file finds FAF's other functions.
    EXPECT_EQ(Str("return Option()"), "an option");
    Run("profile.UserKeyMap = { X = 'attack' }");
    EXPECT_TRUE(Bool("return Read('UserKeyMap').X == 'attack' and Read('UserKeyMap').A == nil"));
  }

  TEST_F(
    LuaHotkeyLabels,
    AreOnInTheProfileOfAFirstStart
  )
  {
    LoadLauncherLang();
    Run(R"LUA(
      preferences = {}
      function GetPreference(key) return preferences[key] end
      function SetPreference(key, value) preferences[key] = value end
      function SavePreferences() end
      local function Profile() return preferences['profile.profiles'][preferences['profile.current']] end
      function Options() return Profile().options end
      modules = {
        ['/scfa/modules/lua/ui/launcher/lang.lua'] = launcherLang,
        ['/lua/user/prefs.lua'] = {
          CreateProfile = function(name)
            preferences['profile.profiles'] = { { Name = name, options = { primary_adapter = 'windowed' } } }
            preferences['profile.current'] = 1
            return true
          end,
          SetToCurrentProfile = function(key, value) Profile()[key] = value end,
        },
        -- the first start's scale is chosen for the options that have none yet
        ['/scfa/modules/lua/ui/uiscale.lua'] = { Seed = function()
          assert(Options().menu_scale == nil, 'the defaults came before the scale')
          Options().menu_scale = 2
        end },
        ['/lua/options/optionslogic.lua'] = { GetCurrent = function()
          for key, default in { show_hotkeylabels = true, menu_scale = 1 } do
            if Options()[key] == nil then Options()[key] = default end
          end
        end },
      }
      function import(path)
        return modules[path] or setmetatable({}, { __index = function() return function() end end })
      end
      function LOG() end
      function WARN() end
    )LUA");
    Run(
      ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/launcher.lua") + "\nfunction FirstStart() EnsureProfile() end"
    );
    Run("FirstStart()");
    EXPECT_TRUE(Bool("return Options().show_hotkeylabels == true"));
    EXPECT_EQ(Num("return Options().menu_scale"), 2.0);
  }
} // namespace
