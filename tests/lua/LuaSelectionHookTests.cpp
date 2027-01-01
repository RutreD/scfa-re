// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The engine's hook of FAF's /lua/ui/game/selection.lua (data/scfa/lua/ui/game/selection.lua): a loaded game's unit
// groups go back to their number keys (issue #1381). The engine appends the hook to FAF's file, so the test runs a
// stand-in for FAF's file with the hook after it, and calls ResetSelectionSets as CWldSession::ApplyPendingSaveData
// does.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  std::string FileText(
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << path;
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }

  class LuaSelectionHook : public scfa_lua_tests::LuaFixture
  {
  protected:
    /**
     * FAF's file, its own part after `extra`, with the hook. Each group is a table with its units as keys.
     */
    void Load(
      const std::string& extra
    )
    {
      Run(
        R"(
        selectionSets = {}
        selectionSetCallbacks = {}
        function Key(name)
          local units = {}
          for unit, _ in selectionSets[name] or {} do table.insert(units, unit) end
          table.sort(units)
          return table.concat(units, ' ')
        end
        heard = {}
        table.insert(selectionSetCallbacks, function(name, units, applied)
          heard[name] = table.concat(units, ' ') .. (applied and ' pressed' or ' made')
        end)
        )" +
        extra + FileText(std::string(SCFA_HOOK_LUA_DIR) + "/ui/game/selection.lua")
      );
    }
  };

  TEST_F(
    LuaSelectionHook,
    ALoadedGamesGroupsAreOnTheirKeysAgain
  )
  {
    Load("");
    Run("selectionSets['9'] = { old = true }; ResetSelectionSets({ ['1'] = {'tank', 'scout'}, ['2'] = {'scout'} })");
    Run("assert(Key('1') == 'scout tank' and Key('2') == 'scout' and Key('9') == '')");
    Run("assert(heard['1'] == 'tank scout made' and heard['2'] == 'scout made')");
  }

  TEST_F(
    LuaSelectionHook,
    AFunctionOfFafsOwnIsKept
  )
  {
    Load("function ResetSelectionSets(sets) fafs = sets end\n");
    Run("ResetSelectionSets('sets'); assert(fafs == 'sets')");
  }
} // namespace
