// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The campaign's briefing on FAF's game data (data/scfa/lua/ui/campaign/operationbriefing.lua): its Launch button
// works, its title is the operation's name, and the 2007 calls of it open it too. Our own briefing opens in its place
// for an operation; the co-op lobby's stays FAF's.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  /**
   * FAF's operationbriefing.lua, cut to what the hook goes around: CreateUI reads the operation's data, makes the title
   * from its opName and the Launch button, and leaves that disabled.
   */
  constexpr const char* kPrelude = R"(
    function WARN() end
    prefs = {}
    Prefs = { SetToCurrentProfile = function(key, value) prefs[key] = value end }
    UIUtil = {
      CreateText = function(parent, text) title = text end,
      CreateButtonStd = function(parent, filename, label)
        return { label = label, Enable = function(self) self.enabled = true end }
      end,
    }
    operations = {
      ['/maps/x1ca_001/x1ca_001_operation.lua'] = { operationData = { long_name = 'Black Day' } },
      ['/maps/faf_coop/faf_coop_operation.lua'] = { operationData = { opName = 'Fort Clarke', long_name = 'Other' } },
    }
    function import(path) return operations[path] end
    function CreateUI(parent, scenarioPath)
      created = { parent = parent, scenarioPath = scenarioPath }
      local operationData = import(string.gsub(scenarioPath, '_scenario.lua', '_operation.lua')).operationData
      UIUtil.CreateText(parent, operationData.opName)
      launch = UIUtil.CreateButtonStd(parent, 'medium-uef', '<LOC opbrief_0003>Launch')
      other = UIUtil.CreateButtonStd(parent, 'medium-uef', 'Back')
    end
  )";

  class LuaCampaignBriefing : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      LuaFixture::SetUp();
      Run(kPrelude);
      const std::string path = std::string(SCFA_HOOK_LUA_DIR) + "/ui/campaign/operationbriefing.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
    }
  };

  TEST_F(
    LuaCampaignBriefing,
    TheTitleIsTheOperationsName
  )
  {
    Run("CreateUI(nil, '/maps/x1ca_001/x1ca_001_scenario.lua')");
    EXPECT_EQ(Str("return title"), "Black Day");
    // A mission of FAF's names itself as FAF's briefing reads it.
    Run("CreateUI({}, '/maps/faf_coop/faf_coop_scenario.lua')");
    EXPECT_EQ(Str("return title"), "Fort Clarke");
  }

  TEST_F(
    LuaCampaignBriefing,
    OnlyLaunchIsEnabledAgain
  )
  {
    Run(
      "local create = UIUtil.CreateButtonStd CreateUI(nil, '/maps/x1ca_001/x1ca_001_scenario.lua')"
      " restored = UIUtil.CreateButtonStd == create"
    );
    EXPECT_EQ(Str("return tostring(launch.enabled)"), "true");
    EXPECT_EQ(Str("return tostring(other.enabled)"), "nil");
    EXPECT_EQ(Str("return tostring(restored)"), "true");
  }

  TEST_F(
    LuaCampaignBriefing,
    TheCallOf2007OpensTheOperationsMap
  )
  {
    Run("CreateUI('X1CA_001', { opMap = '/maps/x1ca_001/x1ca_001_scenario.lua' }, 'cybran')");
    EXPECT_EQ(Str("return tostring(created.parent)"), "nil");
    EXPECT_EQ(Str("return created.scenarioPath"), "/maps/x1ca_001/x1ca_001_scenario.lua");
    EXPECT_EQ(Str("return prefs.last_faction .. prefs.LastFaction"), "cybran3");
    EXPECT_EQ(Str("return title"), "Black Day");
  }

  TEST_F(
    LuaCampaignBriefing,
    AnOperationOpensOurBriefingAndComesBackToTheCampaignPage
  )
  {
    Run(R"(
      operations['/scfa/modules/lua/ui/launcher/briefing.lua'] = {
        Open = function(map, onBack) opened, back = map, onBack end }
      operations['/scfa/modules/lua/ui/launcher/launcher.lua'] = { ShowCampaign = function() came = true end }
      CreateUI('X1CA_001', { opMap = '/maps/x1ca_001/x1ca_001_scenario.lua' }, 'aeon')
      back()
    )");
    EXPECT_EQ(Str("return opened"), "/maps/x1ca_001/x1ca_001_scenario.lua");
    EXPECT_EQ(Str("return prefs.last_faction"), "aeon");
    EXPECT_EQ(Str("return tostring(rawget(_G, 'created')) .. ' ' .. tostring(came)"), "nil true");
    // The co-op lobby's briefing of a mission has a parent, and stays.
    Run("opened = false CreateUI({}, '/maps/faf_coop/faf_coop_scenario.lua')");
    EXPECT_EQ(Str("return tostring(opened) .. ' ' .. title"), "false Fort Clarke");
  }
} // namespace
