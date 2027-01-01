// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Esc, a phone's Back, on scfa-re's lobby screen. FAF's chat line has the keyboard there and takes the key for leaving
// the lobby: what is open on top closes first (data/scfa/lua/ui/lobby/lobby.lua), scfa-re's own dialogs, then FAF's
// popups (data/scfa/lua/ui/controls/popups/popup.lua). And FAF's Exit, which leaves the lobby once.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaLobbyHookSupport.h"

namespace
{
  class LuaLobbyEsc : public scfa_lua_tests::LuaLobbyHookFixture
  {
  protected:
    void SetUp() override
    {
      LuaLobbyHookFixture::SetUp();
      Run(R"(
        pressed = ''
        Popup = { __init = function(self, GUI, content) self.name = content end }
        function Open(name)
          local popup = { shown = true }
          function popup:IsHidden() return not self.shown end
          function popup:OnEscapePressed() pressed = pressed .. self.name .. ' ' self.destroyed = true end
          Popup.__init(popup, GUI, name)
          return popup
        end
      )");
      const std::string path = std::string(SCFA_HOOK_LUA_DIR) + "/ui/controls/popups/popup.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
      Run(R"(
        lobbyImports['/lua/ui/controls/popups/popup.lua'] = { CloseNewest = CloseNewest }
        dialogs = 0
        lobbyImports['/scfa/modules/lua/ui/launcher/widgets.lua'] = {
          CloseNewest = function()
            if dialogs == 0 then return false end
            dialogs = dialogs - 1
            pressed = pressed .. 'ours '
            return true
          end,
        }
        ours = true
        room = {}
        lobbyImports['/scfa/modules/lua/ui/room/roomview.lua'] = {
          Wanted = function() return ours end, Create = function() end, Current = function() return room end,
        }
        GUI.chatEdit = { OnEscPressed = function(self, text) pressed = pressed .. 'leave? ' return true end }
        function Esc() return GUI.chatEdit:OnEscPressed('') end
      )");
    }
  };

  TEST_F(
    LuaLobbyEsc,
    ClosesWhatIsOnTopFirstAndAsksAboutLeavingLast
  )
  {
    Run("CreateUI(8) dialogs = 1 Open('presets') Open('question')");
    for (int press = 0; press < 4; ++press) {
      EXPECT_TRUE(Bool("return Esc()"));
    }
    EXPECT_EQ(Str("return pressed"), "ours question presets leave? ");
  }

  TEST_F(
    LuaLobbyEsc,
    PassesOverAPopupThatIsHiddenOrGone
  )
  {
    Run("CreateUI(8) Open('shown') Open('hidden').shown = false Open('gone').destroyed = true Esc() Esc()");
    EXPECT_EQ(Str("return pressed"), "shown leave? ");
  }

  /**
   * The main menu over the room: Esc returns to the room after the dialogs on top, never through FAF's leaving.
   */
  TEST_F(
    LuaLobbyEsc,
    TheMainMenuOverTheRoomGoesBeforeLeaving
  )
  {
    Run(R"(
      CreateUI(8)
      room.browser = { Escape = function() pressed = pressed .. 'menu ' room.browser = nil return true end }
      dialogs = 1
      Open('question')
    )");
    for (int press = 0; press < 4; ++press) {
      EXPECT_TRUE(Bool("return Esc()"));
    }
    EXPECT_EQ(Str("return pressed"), "ours question menu leave? ");
  }

  TEST_F(
    LuaLobbyEsc,
    StaysFafsOnFafsOwnScreen
  )
  {
    Run("ours = false CreateUI(8) Open('question') Esc()");
    EXPECT_EQ(Str("return pressed"), "leave? ");
  }

  class LuaLobbyExit : public scfa_lua_tests::LuaLobbyHookFixture
  {
  protected:
    /**
     * FAF's function (lobby.lua), whose last step leaves the program: the engine's way back to the launcher.
     */
    const char* BeforeHook() const override
    {
      return R"(
        closed, exits = 0, 0
        function ReturnToMenu(reconnect)
          if lobbyComm then
            lobbyComm:Destroy()
            lobbyComm = false
          end
          local exitfn = GUI.exitBehavior
          GUI:Destroy()
          GUI = false
          exitfn()
        end
        function Open()
          lobbyComm = { Destroy = function() closed = closed + 1 end }
          GUI = { Destroy = function() end, exitBehavior = function() exits = exits + 1 ReturnToMenu(false) end }
        end
      )";
    }
  };

  TEST_F(
    LuaLobbyExit,
    TheEngineClosesOnlyALobbyThatIsStillOpen
  )
  {
    Run("Open() ReturnToMenu(false)");
    EXPECT_EQ(Str("return closed .. ' ' .. exits"), "1 1");
    Run("Open() ReturnToMenu(false)"); // the next lobby
    EXPECT_EQ(Str("return closed .. ' ' .. exits"), "2 2");
  }
} // namespace
