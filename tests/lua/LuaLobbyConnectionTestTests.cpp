// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The lobby's connection test (data/scfa/lua/ui/lobby/connectiontest.lua, connectionscore.lua, the hook in
// lobby.lua; docs/playing/CONNECTION_TEST.md): the host starts 240 probes per link, a reply within 500 ms counts, and
// every player sees each player's worst link. Each lobby here is one copy of connectiontest.lua in an environment of
// its own, as the game imports it; the lobbies talk through a network that delivers each message 20 ms later, and time
// moves in steps of 50 ms. A player's engine announces the test (EPeerFeature::LobbyConnectionTest) as `features` in
// CLobby.GetPeers.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaLobbyHookSupport.h"

namespace
{
  constexpr const char* kNetwork = R"(
    now = 0
    names = {}      -- the lobby's connected players, id -> name
    announced = {}  -- id -> true: that player's engine announced the test
    queue = {}
    serial = 0
    nodes = {}
    function drop() return false end

    local function Copy(value)
      if type(value) ~= 'table' then return value end
      local out = {}
      for key, item in pairs(value) do out[key] = Copy(item) end
      return out
    end

    function Send(from, to, data)
      if drop(from, to, data) then return end
      local copy = Copy(data)
      copy.SenderID = from -- the engine's, not the sender's say
      serial = serial + 1
      table.insert(queue, { at = now + 0.02, serial = serial, to = to, data = copy })
    end

    function Advance(seconds)
      local steps = math.floor(seconds / 0.05 + 0.5)
      for _ = 1, steps do
        now = now + 0.05
        table.sort(queue, function(a, b) return a.at < b.at or (a.at == b.at and a.serial < b.serial) end)
        while queue[1] and queue[1].at <= now + 1e-9 do
          local item = table.remove(queue, 1)
          local node = nodes[item.to]
          if node and names[item.to] then node.comm.DataReceived(node.comm, item.data) end
        end
        for _, node in pairs(nodes) do
          if node.worker and coroutine.status(node.worker) ~= 'dead' and not node.paused then
            local ok, problem = coroutine.resume(node.worker)
            if not ok then error(problem) end
          end
        end
      end
    end

    -- The game's loadfile reads its own files, not the disk: the scripts come as text (SetUp).
    local score = assert(loadstring(scoreSource, '=connectionscore.lua'))()

    function NewNode(uid, host)
      local node = { uid = uid, buttons = {} }
      local env = setmetatable({}, { __index = _G })
      local function Control()
        local control = {}
        for _, name in { 'Width', 'Height', 'Depth', 'Top', 'Bottom' } do control[name] = { Set = function() end } end
        function control:Destroy() self.destroyed = true end
        function control:SetFont() end
        function control:SetText(text) node.text = text end
        return control
      end
      local ui = { bodyFont = 'body', titleFont = 'title', CreateText = Control }
      function ui.CreateButtonStd()
        local button = Control()
        table.insert(node.buttons, button)
        return button
      end
      local layout = setmetatable({}, { __index = function() return function() end end })
      local modules = {
        ['/scfa/lua/ui/lobby/connectionscore.lua'] = score,
        ['/lua/ui/uiutil.lua'] = ui,
        ['/lua/maui/layouthelpers.lua'] = layout,
        ['/lua/maui/group.lua'] = { Group = Control },
        ['/lua/ui/controls/popups/popup.lua'] = { Popup = Control },
        ['/lua/ui/controls/textarea.lua'] = { TextArea = Control },
      }
      env.import = function(path) return modules[path] or error('no module ' .. path) end
      env.ForkThread = function(callback) node.worker = coroutine.create(callback) end
      env.WaitSeconds = function() coroutine.yield() end
      env.GetSystemTimeSeconds = function() return now end
      env.IsDestroyed = function(control) return control == nil or control.destroyed == true end
      node.comm = {
        GetLocalPlayerID = function() return tostring(uid) end,
        GetLocalPlayerName = function() return names[uid] end,
        IsHost = function() return uid == host end,
        GetPeers = function()
          local peers = {}
          for id, name in pairs(names) do
            if id ~= uid then
              table.insert(peers, { id = tostring(id), name = name, status = 'Established',
                                    features = announced[id] and { LobbyConnectionTest = true } or nil })
            end
          end
          return peers
        end,
        SendData = function(self, id, data) Send(uid, tonumber(id), data) end,
        Hosting = function() end,
        ConnectionToHostEstablished = function(self, localId, localName, hostId)
          node.joined = { localId, localName, hostId }
        end,
        DataReceived = function(self, data) node.otherMessages = (node.otherMessages or 0) + 1 end,
        Destroy = function() end,
      }
      local chunk = assert(loadstring(testSource, '=connectiontest.lua'))
      setfenv(chunk, env)
      chunk()
      env.Attach(node.comm)
      if uid == host then node.comm.Hosting(node.comm)
      else node.comm.ConnectionToHostEstablished(node.comm, uid, names[uid], host) end
      env.Show(Control())
      node.buttons[1].OnClick() -- the results: buttons[2] is the popup's Lag Test, buttons[3] its Close
      nodes[uid] = node
      return node
    end

    function Start(uid) nodes[uid].buttons[2].OnClick() end
    function Text(uid) return nodes[uid].text or '' end
    function Has(uid, part) return string.find(Text(uid), part, 1, true) ~= nil end
    function Players(list)
      for id, name in pairs(list) do names[id] = name announced[id] = true end
    end
  )";

  class LuaLobbyConnectionTest : public scfa_lua_tests::LuaLobbyHookFixture
  {
  protected:
    /**
     * A file of the hook folder (data/scfa/lua), whole.
     */
    static std::string HookFile(
      const std::string& relative
    )
    {
      std::ifstream in(std::string(SCFA_HOOK_LUA_DIR) + relative, std::ios::binary);
      EXPECT_TRUE(in.good()) << relative;
      return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }

    void SetUp() override
    {
      LuaLobbyHookFixture::SetUp();
      state.GetGlobals().SetString("scoreSource", HookFile("/ui/lobby/connectionscore.lua").c_str());
      state.GetGlobals().SetString("testSource", HookFile("/ui/lobby/connectiontest.lua").c_str());
      Run(kNetwork);
    }
  };

  TEST_F(
    LuaLobbyConnectionTest,
    AReplyWithinTheDeadlineCountsOnceAndALostOneStaysCounted
  )
  {
    Run(R"(
      local link = assert(loadstring(scoreSource))().New()
      link:Send(1, 10) link:Reply(1, 10.5) link:Reply(1, 10.5)
      link:Send(2, 11) link:Reply(2, 11.501)
      link:Send(3, 12)
      sent, onTime = link.sent, link.onTime
    )");
    EXPECT_EQ(Num("return sent"), 3.0);
    EXPECT_EQ(Num("return onTime"), 1.0);
  }

  TEST_F(
    LuaLobbyConnectionTest,
    ABrokenReportShowsNoScore
  )
  {
    Run("Score = assert(loadstring(scoreSource))()");
    for (const char* links :
         {"false",
          "42",
          "'bad'",
          "{ [2] = 'bad' }",
          "{ [2] = { sent = 240, onTime = 241 } }",
          "{ [2] = { sent = 240, onTime = 1.5 } }",
          "{ [2] = { sent = 239, onTime = 10 } }"}) {
      EXPECT_TRUE(Bool(
        std::string("local value, other, why = Score.Worst({ [1] = { links = ") + links +
        " }, [2] = { links = {} } }, 1, { [1] = 'Alice', [2] = 'Bob' }) return value == nil and why ~= nil"
      )) << links;
    }
  }

  TEST_F(
    LuaLobbyConnectionTest,
    AJoinKeepsThePlayersNameAndTheHost
  )
  {
    Run("Players({ [1] = 'Alice', [2] = 'Bob' }) NewNode(2, 1)");
    EXPECT_EQ(Num("return nodes[2].joined[1]"), 2.0);
    EXPECT_EQ(Str("return nodes[2].joined[2]"), "Bob");
    EXPECT_EQ(Num("return nodes[2].joined[3]"), 1.0);
  }

  TEST_F(
    LuaLobbyConnectionTest,
    ThreePlayersSeeTheSameWorstLinkAndAChangedLobbyClearsIt
  )
  {
    Run(R"(
      Players({ [1] = 'Alice', [2] = 'Bob', [3] = 'Carol' })
      NewNode(1, 1) NewNode(2, 1) NewNode(3, 1)
      -- One in ten of Alice's probes to Carol is lost.
      function drop(from, to, data) return from == 1 and to == 3 and data.action == 'probe' and math.mod(data.sequence, 10) == 0 end
      Advance(1)
      Start(1)
      Advance(70)
    )");
    for (int uid = 1; uid <= 3; ++uid) {
      const std::string who = std::to_string(uid);
      EXPECT_TRUE(Bool("return Has(" + who + ", 'Alice: 90.0% -> Carol')")) << Str("return Text(" + who + ")");
      EXPECT_TRUE(Bool("return Has(" + who + ", 'Bob: 100.0% -> Alice')")) << Str("return Text(" + who + ")");
      EXPECT_TRUE(Bool("return Has(" + who + ", 'Test complete.')")) << Str("return Text(" + who + ")");
    }
    Run("names[3] = nil Advance(1)");
    EXPECT_TRUE(Bool("return Has(1, 'Results cleared')")) << Str("return Text(1)");
    EXPECT_FALSE(Bool("return Has(1, '90.0%')"));
  }

  TEST_F(
    LuaLobbyConnectionTest,
    OnlyTheHostStartsAndOnlyWhenEveryEngineAnnouncedTheTest
  )
  {
    Run(R"(
      Players({ [1] = 'Alice', [2] = 'Bob' })
      -- Carol's lobby runs the script, but her engine announced nothing: the announcement alone counts, the lobby
      -- scripts send no greeting of their own.
      names[3] = 'Carol'
      NewNode(1, 1) NewNode(2, 1) NewNode(3, 1)
      Advance(1)
      Start(2)
    )");
    EXPECT_TRUE(Bool("return Has(2, 'Only the host')")) << Str("return Text(2)");
    EXPECT_EQ(Num("return serial"), 0.0); // nothing sent in the lobby so far
    Run("Start(1)");
    EXPECT_TRUE(Bool("return Has(1, 'Cannot test: Carol')")) << Str("return Text(1)");
    EXPECT_EQ(Num("return serial"), 0.0); // no start, no probe
    // Once her engine has announced it, the test runs.
    Run("announced[3] = true Start(1) Advance(1)");
    EXPECT_TRUE(Bool("return Has(1, 'Testing')")) << Str("return Text(1)");
  }

  TEST_F(
    LuaLobbyConnectionTest,
    AFloodOfProbesIsBoundedAndARepeatedProbeIsNotEchoed
  )
  {
    Run(R"(
      Players({ [1] = 'Alice', [2] = 'Bob' })
      NewNode(1, 1) NewNode(2, 1)
      Advance(1)
      Start(1)
      for _, item in queue do if item.data.action == 'start' then token = item.data.token end end
      Advance(0.1)
      before = serial
      local probe = { Type = 'FafConnectionTest1', version = 1, SenderID = 1, action = 'probe', token = token, sequence = 42 }
      for _ = 1, 100 do nodes[2].comm.DataReceived(nodes[2].comm, probe) end
      afterRepeat = serial - before
      probe.sequence = 43
      nodes[2].comm.DataReceived(nodes[2].comm, probe)
      afterFlood = serial - before
    )");
    EXPECT_EQ(Num("return afterRepeat"), 1.0); // one echo for 100 copies of one probe
    EXPECT_EQ(Num("return afterFlood"), 1.0);  // past 32 messages a second the sender is not answered
  }

  TEST_F(
    LuaLobbyConnectionTest,
    APauseHereMakesTheRunInconclusiveInsteadOfBlamingALink
  )
  {
    Run(R"(
      Players({ [1] = 'Alice', [2] = 'Bob' })
      NewNode(1, 1) NewNode(2, 1)
      Advance(1)
      Start(1)
      Advance(2)
      nodes[1].paused = true -- Alice's UI thread doesn't run for half a second
      Advance(0.5)
      nodes[1].paused = false
      Advance(70)
    )");
    for (int uid = 1; uid <= 2; ++uid) {
      const std::string who = std::to_string(uid);
      EXPECT_TRUE(Bool("return Has(" + who + ", 'Inconclusive')")) << Str("return Text(" + who + ")");
      EXPECT_FALSE(Bool("return Has(" + who + ", '100.0%')"));
    }
  }

  TEST_F(
    LuaLobbyConnectionTest,
    OtherLobbyMessagesStillReachFafsHandler
  )
  {
    Run(R"(
      Players({ [1] = 'Alice', [2] = 'Bob' })
      NewNode(1, 1)
      nodes[1].comm.DataReceived(nodes[1].comm, { Type = 'Chat', SenderID = 2, Text = 'hi' })
    )");
    EXPECT_EQ(Num("return nodes[1].otherMessages"), 1.0);
  }

  /**
   * The hook in lobby.lua: without connectiontest.lua (here import gives an empty table) the lobby's screen is made
   * as before; with it, the button is shown in a multiplayer lobby only.
   */
  TEST_F(
    LuaLobbyConnectionTest,
    TheHookShowsTheButtonInAMultiplayerLobbyAndNeedsNoModule
  )
  {
    Run("lobbyComm = { GetPeers = function() return {} end } CreateUI(8)");
    Run(R"(
      shown = 0
      lobbyImports['/scfa/lua/ui/lobby/connectiontest.lua'] = { Attach = function() end, Show = function() shown = shown + 1 end }
      CreateUI(8)
      singlePlayer = true
      CreateUI(8)
    )");
    EXPECT_EQ(Num("return shown"), 1.0);
    Run(R"(
      singlePlayer = false
      warnings = {}
      function WARN(text) table.insert(warnings, text) end
      lobbyImports['/scfa/lua/ui/lobby/connectiontest.lua'] = { Attach = function() end, Show = function() error('broken') end }
      CreateUI(8)
    )");
    EXPECT_TRUE(
      Bool(R"(
      for _, text in warnings do
        if string.find(text, 'Lag Test button not shown', 1, true) then return true end
      end
      return false
    )")
    ) << Str("return table.concat(warnings, ' | ')");
  }
} // namespace
