// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The launcher's window of a room on the room server (launcher/roombox.lua, #853): what it says, which buttons it has,
// and when it opens. Without a renderer: the window itself is a stand-in.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLauncherRoom : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      LoadLauncherLang();
      Run(R"(
        LOG = function() end
        widgets = {}
        function import(path)
          if path == '/scfa/modules/lua/ui/launcher/widgets.lua' then return widgets end
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/scfa/modules/lua/ui/launcher/theme.lua' then
            return { Colors = { good = 'good', bad = 'bad', warn = 'warn', accent = 'accent', muted = 'muted' } }
          end
          return {}
        end
        function FafOnline_Room() return room end
        idle = { match = 'idle' }
        --- A room of `ready` (one letter for each member: y or n), as the engine gives it.
        function Room(ready, with)
          local made = { id = 'ab12', name = 'Evening', state = 'open', waiting = '', error = '', refusal = '',
            busy = false, yours = false, allReady = string.len(ready) > 1 and not string.find(ready, 'n'), members = {} }
          for i = 1, string.len(ready) do
            table.insert(made.members, { name = 'P' .. i, ready = string.sub(ready, i, i) == 'y' })
          end
          for key, value in with or {} do made[key] = value end
          return made
        end
        function Text(made, status) local text = Said(made, status or idle) return text end
        function Colour(made, status) local _, colour = Said(made, status or idle) return colour end
        function Can(made, status)
          local can, names = Buttons(made, status or idle), ''
          for _, name in { 'ready', 'start', 'startEnabled', 'again', 'leave' } do
            if can[name] then names = names .. name .. ' ' end
          end
          return names
        end
      )");
      std::ifstream file(SCFA_LAUNCHER_LUA_DIR "/roombox.lua", std::ios::binary);
      ASSERT_TRUE(file.good());
      Run(std::string(std::istreambuf_iterator<char>(file), {}));
    }
  };

  TEST_F(
    LuaLauncherRoom,
    ItSaysWhatTheRoomWaitsFor
  )
  {
    EXPECT_NE(Str("return Text(Room('y'))").find("second player"), std::string::npos);
    EXPECT_NE(Str("return Text(Room('yn'))").find("1 of 2"), std::string::npos);
    EXPECT_NE(Str("return Text(Room('yy', { yours = true }))").find("Start the game"), std::string::npos);
    EXPECT_NE(Str("return Text(Room('yy'))").find("owner"), std::string::npos);
    // The server's own reason comes only when the players have done their part.
    const std::string waiting = "{ waiting = 'no server in eu has game version 3841' }";
    EXPECT_EQ(Str("return Text(Room('yn', " + waiting + "))").find("3841"), std::string::npos);
    EXPECT_NE(Str("return Text(Room('yy', " + waiting + "))").find("3841"), std::string::npos);
    EXPECT_EQ(Str("return Colour(Room('yy', " + waiting + "))"), "warn");
    // A refusal goes before all of it.
    EXPECT_EQ(Str("return Colour(Room('yy', { refusal = 'P2 is not ready' }))"), "bad");
  }

  TEST_F(
    LuaLauncherRoom,
    OnlyTheOwnerStartsAndOnlyWhenAllAreReady
  )
  {
    EXPECT_EQ(Str("return Can(Room('yy'))"), "ready leave ");
    EXPECT_EQ(Str("return Can(Room('yn', { yours = true }))"), "ready start leave ");
    EXPECT_EQ(Str("return Can(Room('yy', { yours = true }))"), "ready start startEnabled leave ");
    EXPECT_EQ(Str("return Can(Room('yy', { yours = true, waiting = 'no server' }))"), "ready start leave ");
    EXPECT_EQ(Str("return Can(Room('yy', { yours = true, busy = true }))"), "ready start leave ");
    // While the game goes to its server nothing can be pressed; a join that failed can be tried again.
    EXPECT_EQ(Str("return Can(Room('yy', { state = 'launching' }))"), "");
    EXPECT_EQ(Str("return Can(Room('yy', { state = 'handed' }), { match = 'preparing' })"), "");
    EXPECT_EQ(
      Str("return Can(Room('yy', { state = 'handed' }), { match = 'failed', matchMessage = 'x' })"), "again leave "
    );
    EXPECT_EQ(Str("return Can(Room('yy', { state = 'failed', error = 'full' }))"), "leave ");
  }

  /**
   * #854: the lobby is where such a room's players get ready and its game starts.
   */
  TEST_F(
    LuaLauncherRoom,
    ARoomWithALobbyIsOnlyWaitedInAndLeft
  )
  {
    EXPECT_EQ(Str("return Can(Room('yy', { yours = true, lobby = true }))"), "leave ");
    EXPECT_NE(Str("return Text(Room('y', { lobby = true }))").find("lobby is being started"), std::string::npos);
    const std::string failed = "{ match = 'failed', matchMessage = 'the server is full' }";
    EXPECT_EQ(Str("return Can(Room('yy', { lobby = true }), " + failed + ")"), "again leave ");
    EXPECT_EQ(Str("return Can(Room('yy'), " + failed + ")"), "ready leave ") << "another game's failure";
  }

  TEST_F(
    LuaLauncherRoom,
    TheWindowOpensOnceForEachRoom
  )
  {
    Run(R"(
      opened, launcher = 0, {}
      Open = function() opened = opened + 1 end
      footer = Follow(launcher)
    )");
    EXPECT_TRUE(Bool("return footer == nil and opened == 0")) << "no room server";
    Run("room = { busy = true, refusal = '', regions = {} } footer = Follow(launcher)");
    EXPECT_TRUE(Bool("return footer.action == nil and opened == 0"));
    Run("room = Room('yn') Follow(launcher) footer = Follow(launcher)");
    EXPECT_TRUE(Bool("return opened == 1 and footer.action == 'room'")) << "hidden, it stays hidden";
    EXPECT_NE(Str("return footer.text").find("Evening"), std::string::npos);
    Run("room = { busy = false, refusal = 'wrong join code', regions = {} } footer = Follow(launcher)");
    EXPECT_EQ(Str("return footer.color"), "bad");
    Run("room = Room('n') Follow(launcher)");
    EXPECT_EQ(Num("return opened"), 2.0) << "the same room again after leaving it";
  }

  TEST_F(
    LuaLauncherRoom,
    TheWindowOfTheRoomBeforeGivesWayToTheNewOnes
  )
  {
    // An invite takes the player from one room straight into another: the title, the map and the places are the room's.
    Run(R"(
      closed, made = 0, 0
      widgets.Modal = function() made = made + 1 error('no renderer') end
      launcher = {}
      box = { room = 'ab12', Close = function() closed = closed + 1 launcher.roomBox = false end }
      launcher.roomBox = box
      room = Room('yn')
      same = Open(launcher) == box
      room = Room('yn', { id = 'cd34' })
      pcall(Open, launcher)
    )");
    EXPECT_TRUE(Bool("return same and closed == 1 and made == 1"));
  }
} // namespace
