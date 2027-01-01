// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The choices of the unit restrictions window (data/scfa/modules/lua/ui/room/restrict.lua): what a preset bans, what is
// banned and why, and the keys the lobby gets back.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaRestrictions : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        warned = {}
        function WARN(text) table.insert(warned, text) end
        function import() return { Mark = function(text) return text end } end
        function Bp(id, categories, tech)
          local hash = {}
          for word in string.gfind(categories, '%w+') do hash[word] = true end
          return { ID = id, CategoriesHash = hash, Tech = tech or 'T1' }
        end
        function Upgrade(name) return { ID = name, Type = 'UPGRADE', CategoriesHash = { UPGRADE = true, COMMAND = true } } end
        function Faction(name, letter)
          return { name = name, units = {
            LAND = {
              ['u' .. letter .. 'l0201'] = Bp('u' .. letter .. 'l0201', name .. ' LAND MOBILE TECH1'),
              ['u' .. letter .. 'l0303'] = Bp('u' .. letter .. 'l0303', name .. ' LAND MOBILE TECH3 BOT', 'T3'),
            },
            DEFENSES = { ['u' .. letter .. 'b2305'] = Bp('u' .. letter .. 'b2305', name .. ' STRUCTURE NUKE TECH3', 'T3') },
            ACU = {
              ['u' .. letter .. 'l0001'] = Bp('u' .. letter .. 'l0001', name .. ' LAND COMMAND', ''),
              [name .. '_Teleporter'] = Upgrade('Teleporter'),
            },
          } }
        end
        presets = {
          T3 = { key = 'T3', name = 'No T3', categories = '(TECH3 * LAND)' },
          NUKE = { key = 'NUKE', name = 'No nukes', categories = '(STRUCTURE * NUKE)' },
          TELE = { key = 'TELE', name = 'No teleport', enhancements = { 'Teleporter', 'TeleporterRemove' } },
          UEF = { key = 'UEF', name = 'No UEF', categories = '(UEF - COMMAND)' },
          EMPTY = { key = 'EMPTY', name = 'Nothing has it', categories = '(GATE)' },
          GROUP = { key = 'GROUP', categories = '(LAND)' }, -- FAF's groups without a name are not shown
        }
        function Load(source)
          local env = setmetatable({}, { __index = _G })
          local module = assert(loadstring(source))
          setfenv(module, env)
          module()
          return env
        end
        function Make(initial)
          return R.Model({ Faction('UEF', 'e'), Faction('CYBRAN', 'r') }, presets, initial)
        end
        function At(model, key)
          for i, unit in model.units do if unit.key == key then return i end end
        end
        function Banned(model)
          local list = {}
          for i, unit in model.units do
            if model.Banned(i) then table.insert(list, unit.key .. ':' .. model.Banned(i)) end
          end
          return table.concat(list, ' ')
        end
        function Keys(model) return table.concat(model.Result(), ' ') end
      )");
      std::ifstream in(SCFA_LAUNCHER_LUA_DIR "/../room/restrict.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      lua_pushlstring(L(), source.data(), source.size());
      lua_setglobal(L(), "source");
      Run("R = Load(source)");
    }
  };

  TEST_F(
    LuaRestrictions,
    AnExpressionIsReadFromLeftToRightAsFafsWindowReadsIt
  )
  {
    Run(R"(
      local tank, nuke = Bp('uel0201', 'UEF LAND TECH1'), Bp('ueb2305', 'UEF STRUCTURE NUKE TECH3')
      local function Is(text, bp) return R.Compile(text)(bp) end
      assert(Is('LAND', tank) and not Is('LAND', nuke))
      assert(Is('(LAND * UEF)', tank) and not Is('(LAND * CYBRAN)', tank))
      assert(Is('(UEF - LAND)', nuke) and not Is('(UEF - LAND)', tank))
      -- an id, in any case; a category only as it is written
      assert(Is('xrl0002 + UEL0201', tank) and not Is('land', tank))
      -- no order among the operators: (LAND + STRUCTURE) * NUKE
      assert(not Is('LAND + STRUCTURE * NUKE', tank) and Is('LAND + STRUCTURE * NUKE', nuke))
      assert(Is('LAND + (STRUCTURE * NUKE)', tank))
      assert(not Is('((LAND - UEF) + (TECH1 * NUKE))', tank))
      for _, broken in { '', '()', '(LAND', 'LAND)', 'LAND UEF', '* LAND', 'LAND * ' .. '* UEF' } do
        assert(R.Compile(broken) == nil, broken)
      end
    )");
  }

  TEST_F(
    LuaRestrictions,
    APresetBansItsUnitsAndUpgradesAndOneWithoutAnyIsLeftOut
  )
  {
    Run(R"(
      local model = Make({ 'T3', 'TELE' })
      assert(model.presets.EMPTY == nil and model.presets.GROUP == nil)
      local shown = Banned(model)
      assert(shown == 'uel0303:1 url0303:1 CYBRAN_Teleporter:1 UEF_Teleporter:1', shown)
      assert(Keys(model) == 'T3 TELE', Keys(model))
      assert(table.concat(model.By(At(model, 'uel0303')), ' ') == 'T3')
      model.TogglePreset('T3')
      assert(Keys(model) == 'TELE' and not model.Banned(At(model, 'uel0303')))
      -- a preset that is off but whose units are all banned by others
      model.TogglePreset('T3')
      model.TogglePreset('UEF')
      assert(not model.Covered('NUKE'))
      model.ToggleUnit(At(model, 'urb2305'))
      assert(model.Covered('NUKE') and not model.on.NUKE)
      assert(table.getn(warned) == 0)
    )");
  }

  TEST_F(
    LuaRestrictions,
    AllowingOneUnitOfAPresetKeepsTheRestOfItBanned
  )
  {
    Run(R"(
      local model = Make({ 'UEF', 'T3' })
      model.ToggleUnit(At(model, 'uel0303'))
      assert(not model.Banned(At(model, 'uel0303')))
      assert(Banned(model) == 'uel0201:2 url0303:2 ueb2305:2', Banned(model))
      assert(Keys(model) == 'uel0201 url0303 ueb2305', Keys(model))
      -- and one the presets that stay ban too is not named twice
      model = Make({ 'UEF', 'NUKE' })
      model.ToggleUnit(At(model, 'uel0201'))
      assert(Keys(model) == 'NUKE uel0303', Keys(model))
    )");
  }

  TEST_F(
    LuaRestrictions,
    OneClickBansTheSameUnitOfEveryFactionAndAWholeGroup
  )
  {
    Run(R"(
      local model = Make({})
      local tank = At(model, 'uel0201')
      model.ToggleUnit(tank, model.Matches(tank))
      assert(Keys(model) == 'uel0201 url0201', Keys(model))
      model.ToggleUnit(tank, model.Matches(tank))
      assert(Keys(model) == '')
      local land = { At(model, 'uel0201'), At(model, 'uel0303') }
      model.ToggleUnits(land)
      assert(Keys(model) == 'uel0201 uel0303')
      model.ToggleUnits(land)
      assert(Keys(model) == '')
      -- an upgrade two factions share is one key
      model.ToggleUnit(At(model, 'UEF_Teleporter'))
      assert(model.Banned(At(model, 'CYBRAN_Teleporter')) == 2 and Keys(model) == 'Teleporter')
    )");
  }

  TEST_F(
    LuaRestrictions,
    ItOpensWithWhatTheLobbyHasAndForgetsWhatNothingHasAnyMore
  )
  {
    Run(R"(
      local model = Make({ 'uel0201', 'T3', 'a unit of a mod that is off' })
      assert(Keys(model) == 'T3 uel0201', Keys(model))
      model.Allow('T3')
      assert(Keys(model) == 'uel0201')
      model.Clear()
      assert(Keys(model) == '' and Banned(model) == '')
      -- a banned faction is worth a word
      model.TogglePreset('UEF')
      local notes = model.Notes()
      assert(table.getn(notes) == 1 and notes[1][2] == 1)
    )");
  }

  TEST_F(
    LuaRestrictions,
    ABannedCommanderIsWorthAWord
  )
  {
    Run(R"(
      local model = Make({})
      model.ToggleUnit(At(model, 'url0001'))
      assert(Keys(model) == 'url0001')
      local notes = model.Notes()
      assert(table.getn(notes) == 1 and notes[1][2] == 2 and string.find(notes[1][1], 'commander'), notes[1] and notes[1][1])
    )");
  }

  TEST_F(
    LuaRestrictions,
    TheOriginalWindowStandsInWhenTheUpdatedOneFails
  )
  {
    std::ifstream in(SCFA_HOOK_LUA_DIR "/ui/lobby/UnitsManager.lua", std::ios::binary);
    ASSERT_TRUE(in.good());
    const std::string hook{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    lua_pushlstring(L(), hook.data(), hook.size());
    lua_setglobal(L(), "hook");
    Run(R"(
      local did, available = {}, true
      local window = { Abandon = function() table.insert(did, 'abandoned') end }
      function import(path)
        return path == '/scfa/modules/lua/ui/room/restrictglass.lua' and window or { Now = function() return available and 'menus' or 'original' end }
      end
      opened = function(...) table.insert(did, 'faf ' .. arg[2] .. ' ' .. tostring(arg[5])) end
      local units = Load("function CreateDialog(a, b, c, d, e) opened(a, b, c, d, e) end\n" .. hook)
      local function Did()
        units.CreateDialog('room', 'keys', nil, nil, true)
        local text = table.concat(did, ', ')
        did = {}
        return text
      end
      window.Open = function() table.insert(did, 'glass') end
      assert(Did() == 'glass')
      -- it can fail at once, or when the units are read
      window.Open = function() error('no drawing', 0) end
      assert(Did() == 'abandoned, faf keys true')
      window.Open = function(_, _, _, _, _, OnFailed) OnFailed() end
      assert(Did() == 'faf keys true')
      available = false
      assert(Did() == 'faf keys true')
    )");
  }
} // namespace
