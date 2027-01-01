// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Hotbuild sets (data/scfa/modules/lua/ui/game/hotbuildsets.lua): what a press of a set's key builds, how a row is
// filled for the other factions, and how a set's key is kept in the profile.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  [[nodiscard]] std::string LuaFile(
    const std::string& name
  )
  {
    std::ifstream in(name, std::ios::binary);
    EXPECT_TRUE(in.good()) << name;
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  class LuaHotbuildSets : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        profile, keymap, did = {}, {}, {}
        function LOC(text) return (string.gsub(text, '^<LOC [^>]*>', '')) end
        function SavePreferences() table.insert(did, 'saved') end
        function SessionIsActive() return playing == true end
        function SessionIsReplay() return replay == true end
        function ConExecute(text) table.insert(did, text) end
        function table.deepcopy(t)
          if type(t) ~= 'table' then return t end
          local copy = {}
          for k, v in t do copy[k] = table.deepcopy(v) end
          return copy
        end
        function table.find(t, value) for k, v in t do if v == value then return k end end end
        names = {}
        modules = {
          ['/lua/user/prefs.lua'] = { GetFromCurrentProfile = function(key) return profile[key] end,
            SetToCurrentProfile = function(key, value) profile[key] = value end },
          ['/lua/keymap/keydescriptions.lua'] = { keyDescriptions = names },
          ['/lua/keymap/keymapper.lua'] = {
            GetCurrentKeyMap = function() return keymap end,
            GetKeyMappingDetails = function()
              local all = {}
              for key, action in keymap do all[key] = { id = action, name = names[action] or action } end
              return all
            end,
            GetKeyActions = function() return { select = { action = 'UI_Select' } } end,
            SetUserKeyMapping = function(key, old, action) if old then keymap[old] = nil end keymap[key] = action end,
            GetKeyMappings = function() return 'keys' end, GenerateHotbuildModifiers = function() return 'modifiers' end,
            ClearUserKeyMapping = function(key) if key then keymap[key] = nil end end },
          ['/scfa/modules/lua/ui/game/replay_timeline.lua'] = { AddKey = function() table.insert(did, 'bar key') end },
          ['/lua/keymap/hotkeylabels.lua'] = { init = function() table.insert(did, 'labels') end },
          ['/lua/keymap/hotbuild.lua'] = { getUnitKeyGroups = function() return groups or {} end,
            ScfaPress = function(set) table.insert(did, 'press ' .. set.name) end },
          ['/lua/factions.lua'] = { Factions = { { Key = 'uef', GAZ_UI_Info = { BuildingIdPrefixes = { 'ueb' } } },
            { Key = 'cybran', GAZ_UI_Info = { BuildingIdPrefixes = { 'urb', 'xrb' } } } } },
        }
        function import(path) return modules[path] end
        function Unit(row, faction) return { row = row, GetBlueprint = function()
          return { General = { FactionName = faction } } end } end
      )");
      Give("source", LuaFile(SCFA_GAME_UI_LUA_DIR "/hotbuildsets.lua"));
      Run(R"(
        Sets = setmetatable({}, { __index = _G })
        local module = assert(loadstring(source))
        setfenv(module, Sets)
        module()
      )");
    }

    void Give(
      const char* const name,
      const std::string& text
    )
    {
      lua_pushlstring(L(), text.data(), text.size());
      lua_setglobal(L(), name);
    }
  };

  TEST_F(
    LuaHotbuildSets,
    EachPressIsARowTheEngineersCanBuild
  )
  {
    Run(R"(
      local template = { 4, 4, { 'ueb1301', 0, 0, 0 }, { 'ueb4202', 0, 4, 0 } }
      local set = { rows = { e1 = { uef = 'ueb1202', cybran = 'urb1202' }, e2 = { cybran = 'urb1301' },
        e3 = { uef = 'ueb1303' }, e4 = { uef = { name = 'T', data = template }, cybran = { name = 'T', data = template } } } }
      local presses = Sets.Presses(set, 'uef', { 'ueb1202', 'ueb1301', 'ueb4202' })
      -- the second row has nothing of the faction, the third can't be built
      assert(table.getn(presses) == 2)
      assert(presses[1].unit == 'ueb1202' and presses[1].data == nil)
      assert(presses[2].unit == 'ueb1301' and presses[2].data[4][1] == 'ueb4202')
      -- another faction builds its own buildings from the same template, which stays as it was
      presses = Sets.Presses(set, 'cybran', { 'urb1202', 'urb1301', 'urb4202' })
      assert(table.getn(presses) == 3 and presses[3].data[3][1] == 'urb1301' and presses[3].data[4][1] == 'urb4202')
      assert(template[3][1] == 'ueb1301')
      -- a template with a building nobody can build is no press
      assert(table.getn(Sets.Presses(set, 'cybran', { 'urb1301' })) == 1)
    )");
  }

  TEST_F(
    LuaHotbuildSets,
    AFactoryBuildsTheRowOfItsLayerAndTech
  )
  {
    Run(R"(
      Sets.RowOf = function(unit) return unit.row end
      local set = { rows = { Land3 = { uef = 'uel0303' }, Air2 = { uef = { name = 'Q',
        data = { { id = 'uea0303', count = 2 }, { id = 'uea0304' } } } }, Land1 = { uef = 'uel0201', cybran = 'url0107' } } }
      local all = { 'uel0303', 'uel0201', 'url0107', 'uea0303', 'uea0304' }
      local function Text(selection, count, buildable)
        local text = {}
        for _, order in Sets.Orders(set, selection, count, function() return buildable or all end) do
          for _, item in order.items do
            table.insert(text, table.getn(order.units) .. 'x ' .. item.id .. ' ' .. item.count)
          end
        end
        return table.concat(text, ', ')
      end
      local land, air = Unit('Land3', 'UEF'), Unit('Air2', 'UEF')
      assert(Text({ land, air, land }, 5) == '2x uel0303 5, 1x uea0303 10, 1x uea0304 5', Text({ land, air, land }, 5))
      assert(Text({ Unit('Land1', 'UEF'), Unit('Land1', 'Cybran') }, 1) == '1x uel0201 1, 1x url0107 1')
      assert(Text({ Unit('Naval1', 'UEF') }, 1) == '')
      -- a queue with a unit that can't be built is not built in part
      assert(Text({ air }, 1, { 'uea0303' }) == '')
      -- a unit that builds others takes the first row it can build
      assert(Text({ Unit(nil, 'UEF') }, 1, { 'uel0201' }) == '1x uel0201 1')
    )");
  }

  TEST_F(
    LuaHotbuildSets,
    TheOtherFactionsGetTheUnitWithTheSameRole
  )
  {
    Run(R"(
      __blueprints = {
        uel0201 = { Categories = { 'TECH1', 'LAND', 'TANK', 'DIRECTFIRE', 'UEF' } },
        url0106 = { Categories = { 'TECH1', 'LAND', 'BOT', 'DIRECTFIRE', 'CYBRAN' } },
        url0107 = { Categories = { 'TECH1', 'LAND', 'BOT', 'DIRECTFIRE', 'CYBRAN', 'REPAIR' } },
        url0205 = { Categories = { 'TECH2', 'LAND', 'TANK', 'DIRECTFIRE' } },
      }
      groups = { Tank = { 'uel0201', 'url0107' }, Bots = { 'url0106' } }
      assert(Sets.Role('uel0201', { 'url0106', 'url0107', 'url0205' }) == 'url0107')
      assert(Sets.Role('uel0201', { 'url0205' }) == nil)
      Sets.Choices = function(row, faction) return faction == 'cybran' and { 'url0106', 'url0107' } or {} end
      local set = { rows = { Land1 = { uef = 'uel0201' } } }
      Sets.Fill(set, 'Land1')
      assert(set.rows.Land1.cybran == 'url0107' and set.rows.Land1.aeon == nil)
      -- a filled cell stays, and an empty row fills nothing
      set.rows.Land1.cybran = 'url0106'
      Sets.Fill(set, 'Land1')
      Sets.Fill(set, 'Land2')
      assert(set.rows.Land1.cybran == 'url0106' and set.rows.Land2 == nil)
    )");
  }

  TEST_F(
    LuaHotbuildSets,
    ASetsKeyIsAnActionOfTheProfile
  )
  {
    Run(R"(
      keymap = { M = 'move', P = 'patrol' }
      local first = Sets.New({})
      assert(first.id == 1)
      first.name, first.action, first.rows.e1 = 'Mass', 'select', { uef = 'ueb1202' }
      local second = Sets.New({ first })
      assert(second.id == 2)
      assert(Sets.TakenBy('M', first) == 'move' and Sets.TakenBy('X', first) == nil)
      Sets.Save({ first, second }, { [1] = 'M' })
      assert(keymap.M == 'scfa_hotbuild_1' and keymap.P == 'patrol')
      assert(names.scfa_hotbuild_1 == 'Hotbuild set: Mass')
      assert(Sets.KeyOf(first) == 'M' and Sets.KeyOf(second) == nil and Sets.TakenBy('M', first) == nil)
      assert(string.find(profile.UserKeyActions.scfa_hotbuild_1.action, 'Press(1)', 1, true))
      -- the saved sets are the profile's own copy
      first.name = 'Changed'
      assert(Sets.Sets()[1].name == 'Mass')
      did = {}
      Sets.Press(1)
      Sets.Press(7)
      assert(table.concat(did, ', ') == 'UI_Select, press Mass', table.concat(did, ', '))
      -- another key, then no set at all
      first.name = 'Mass'
      Sets.Save({ first, second }, { [1] = 'N', [2] = 'P' })
      assert(keymap.M == nil and keymap.N == 'scfa_hotbuild_1' and keymap.P == 'scfa_hotbuild_2')
      Sets.Save({ second }, { [2] = 'P' })
      assert(keymap.N == nil and profile.UserKeyActions.scfa_hotbuild_1 == nil and names.scfa_hotbuild_1 == nil)
      assert(table.getn(Sets.Sets()) == 1 and keymap.P == 'scfa_hotbuild_2')
    )");
  }

  /**
   * FAF's build groups as getUnitKeyGroups gives them: a key's own ("Shields") beside those of one kind.
   */
  constexpr const char* kTechs = R"(
      __blueprints = {}
      for id, tech in { ueb1301 = 3, ueb1201 = 2, ueb1101 = 1, ueb1102 = 1, ueb4301 = 3, ueb4202 = 2, ueb4203 = 2,
        xeb2306 = 3, ueb2301 = 2, ueb2101 = 1, ueb5101 = 1, ueb3104 = 3, ueb3201 = 2, ueb3101 = 1, ueb3102 = 1 } do
        __blueprints[id] = { Categories = { 'STRUCTURE', 'TECH' .. tech } }
      end
      __blueprints.ueb2401 = { Categories = { 'STRUCTURE', 'EXPERIMENTAL' } }
      __blueprints.ueb0101 = { Categories = { 'SORTCONSTRUCTION', 'TECH1' } }
      __blueprints.ueb0304 = { Categories = { 'SORTSTRATEGIC', 'TECH3' } }
      __blueprints.uel0201 = { Categories = { 'MOBILE', 'TECH1' } }
      unitkeygroups = {
        Builders = { 'ueb0101', 'ueb0304' },
        Pgen = { 'ueb1301', 'ueb1201', 'ueb1101', 'ueb1102' }, Power_Generator = { 'ueb1301', 'ueb1201', 'ueb1101' },
        Hydrocarbon_Power_Plant = { 'ueb1102' }, Shields = { 'ueb4301', 'ueb4202', 'ueb4203' },
        Shield_Generator = { 'ueb4202' }, Stealth_Field_Generator = { 'ueb4203' },
        Defense = { 'xeb2306', 'ueb2301', 'ueb2101', 'ueb5101' }, Point_Defense = { 'ueb2301', 'ueb2101' },
        Sensors = { 'ueb3104', 'ueb3201', 'ueb3101', 'ueb3102' }, XP = { 'ueb2401', 'uel0201' }, Templates = { '_templates' },
      }
      all = {}
      for id in __blueprints do
        if id ~= 'uel0201' then table.insert(all, id) end
      end)";

  TEST_F(
    LuaHotbuildSets,
    ABuildingsTechsAreThoseOfFafsBuildKeys
  )
  {
    Run(kTechs);
    Run(R"(
      local function Is(id, buildable, wanted)
        local techs = table.concat(Sets.TechsOf(id, buildable, unitkeygroups), ' ')
        assert(techs == wanted, id .. ': ' .. techs)
      end
      Is('ueb1301', all, 'ueb1301 ueb1201 ueb1101')
      -- from another tech's icon on, and round
      Is('ueb1201', all, 'ueb1201 ueb1101 ueb1301')
      Is('ueb1101', all, 'ueb1101 ueb1301 ueb1201')
      -- a tech 2 engineer, and tech 2 forbidden in the lobby
      Is('ueb1201', { 'ueb1201', 'ueb1101' }, 'ueb1201 ueb1101')
      Is('ueb1301', { 'ueb1301', 'ueb1101' }, 'ueb1301 ueb1101')
      -- of two groups the one with more techs: the key's, where FAF has one kind in two
      Is('ueb2301', all, 'ueb2301 ueb2101 xeb2306')
      Is('ueb4301', all, 'ueb4301 ueb4202')
      Is('ueb3101', all, 'ueb3101 ueb3104 ueb3201')
      -- one key builds both, but they are in two sections of the construction panel
      Is('ueb0101', all, 'ueb0101')
      Is('ueb0304', all, 'ueb0304')
      -- what stands behind another of its tech is of another use
      for _, id in { 'ueb1102', 'ueb4203', 'ueb5101', 'ueb3102', 'ueb2401' } do
        Is(id, all, id)
      end
      -- a mod's building, in none of FAF's groups
      __blueprints.modb1 = { Categories = { 'TECH1' } }
      Is('modb1', { 'modb1', 'ueb1301' }, 'modb1')
    )");
  }

  /**
   * The hook of FAF's hotbuild.lua over a stand-in for the parts of FAF's cycle that it uses.
   */
  TEST_F(
    LuaHotbuildSets,
    QuickTapsOnABuildIconGoThroughItsTechs
  )
  {
    Run(kTechs);
    Give("source", LuaFile(SCFA_HOOK_LUA_DIR "/keymap/hotbuild.lua"));
    Run(R"(
      modules['/scfa/modules/lua/ui/game/hotbuildsets.lua'] = Sets
      local engineer = {}
      function GetSelectedUnits() return { engineer } end
      function GetUnitCommandData() return {}, {}, 'all' end
      function ModifyBuildables(buildable) return buildable end
      function EntityCategoryGetUnitList() return all end
      -- FAF's cycle: the same name goes on, another starts over, and its time ends it (cyclePos = 0)
      cyclePos = 0
      local last
      function cycleUnits(count, name, icons, selection)
        assert(table.getn(icons) == count and selection[1] == engineer)
        cyclePos = last == name and math.mod(cyclePos, count) + 1 or 1
        last = name
      end
      -- FAF's row, 90 high, and its construction panel
      cycleMap = { Height = function() return 90 end, Left = function() return 600 end, Right = function() return 900 end,
        Top = { Set = function(_, top) RowTop = top end } }
      panelLeft, panelRight = 300, 1500
      Construction = { controls = { constructionGroup = { Top = function() return panelTop end,
        Left = function() return panelLeft end, Right = function() return panelRight end } } }
      function GetFrame() return { Bottom = function() return 1000 end } end
      function hideCycleMap() shown = false end
      function hotbuildCyclePreview() shown = true end
      assert(loadstring(source))()
      local function Taps(...)
        local got = {}
        for _, id in ipairs(arg) do table.insert(got, ScfaTap(id)) end
        return table.concat(got, ' ')
      end
      local got = Taps('ueb1301', 'ueb1301', 'ueb1301', 'ueb1301', 'ueb1301')
      assert(got == 'ueb1301 ueb1201 ueb1101 ueb1301 ueb1201' and shown, got)
      panelTop = 800
      assert(RowTop() == 710, 'over the panel')
      panelTop = 900
      assert(RowTop() == 750, 'at its own place')
      -- FAF's left layout, and a panel on the other side
      panelTop, panelLeft, panelRight = 200, 0, 150
      assert(RowTop() == 750, 'beside a column')
      panelLeft, panelRight = 1350, 1500
      assert(RowTop() == 750, 'beside a column on the right')
      -- another icon, and back to the first
      got = Taps('ueb4301', 'ueb1301')
      assert(got == 'ueb4301 ueb1301', got)
      -- after the time the icon's own again
      cyclePos = 0
      assert(Taps('ueb1301') == 'ueb1301')
      -- a building without other techs shows no row and ends the cycle, whose time stopped with its row
      got = Taps('ueb1301', 'ueb5101', 'ueb5101')
      assert(got == 'ueb1201 ueb5101 ueb5101' and not shown, got)
      assert(Taps('ueb1301') == 'ueb1301')
    )");
  }

  TEST_F(
    LuaHotbuildSets,
    ASetKeepsItsKeyWhenAnotherPresetComes
  )
  {
    Run(R"(
      local set = Sets.New({})
      set.name = 'Mass'
      Sets.Save({ set }, { [1] = 'M' })
      -- a preset replaced every binding, as the Key Bindings page does it
      for key in keymap do keymap[key] = nil end
      keymap.P = 'patrol'
      Sets.KeysChanged(true)
      assert(keymap.M == 'scfa_hotbuild_1' and keymap.P == 'patrol')
      -- another key given on that page is the one kept from then on, also when none is left
      keymap.M, keymap.N = nil, 'scfa_hotbuild_1'
      Sets.KeysChanged()
      keymap.N = nil
      Sets.KeysChanged(true)
      assert(keymap.N == 'scfa_hotbuild_1' and keymap.M == nil)
      keymap.N = nil
      Sets.KeysChanged()
      Sets.KeysChanged(true)
      assert(keymap.N == nil and keymap.M == nil)
    )");
  }

  TEST_F(
    LuaHotbuildSets,
    TheGameGetsItsModifiersAndTheReplayBarsKeyBackAndItsButtonsTheirLabels
  )
  {
    Run(R"(
      function IN_ClearKeyMap() table.insert(did, 'clear') end
      function IN_AddKeyMapTable(keys) table.insert(did, keys) end
      Sets.ApplyKeys()
      assert(table.concat(did, ', ') == 'clear, keys, modifiers', table.concat(did, ', '))
      did, playing = {}, true
      Sets.ApplyKeys()
      assert(table.concat(did, ', ') == 'clear, keys, modifiers, labels', table.concat(did, ', '))
      did, replay = {}, true
      Sets.ApplyKeys()
      assert(table.concat(did, ', ') == 'clear, keys, modifiers, bar key, labels', table.concat(did, ', '))
    )");
  }
} // namespace
