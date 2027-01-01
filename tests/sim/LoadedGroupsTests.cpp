// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The player's unit groups in a loaded game (issue #1381): the saved file's groups wait in the session from its start
// for the first beat, which has the units (CWldSession::ApplyPendingSaveData). Giving them to the interface is the Lua
// side, tests/lua/LuaSelectionHookTests.cpp.

#include <memory>

#include <gtest/gtest.h>

#include "lua/LuaObject.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/WldSessionInfo.h"

namespace
{
  /**
   * A session of this launch with no rules and no ground.
   */
  [[nodiscard]] std::unique_ptr<moho::CWldSession> StartSession(
    const std::shared_ptr<moho::LaunchInfoBase>& launch
  )
  {
    launch->mScenarioInfo = "{}";
    fa::auto_ptr<LuaPlus::LuaState> state(new LuaPlus::LuaState(LuaPlus::LuaState::LIB_BASE));
    fa::auto_ptr<moho::RRuleGameRules> rules;
    fa::auto_ptr<moho::CWldMap> map(new moho::CWldMap());
    map->mTerrainRes = moho::WLD_CreateHeadlessTerrainRes();
    moho::SWldSessionInfo info{};
    info.mLaunchInfo = launch;
    return std::make_unique<moho::CWldSession>(state, rules, map, info);
  }
} // namespace

TEST(
  LoadedGroups,
  ASessionOfASavedGameHoldsItsGroupsForTheFirstBeat
)
{
  const auto launch = std::make_shared<moho::LaunchInfoLoad>();
  launch->mLoadSessionData = std::make_shared<moho::SSessionSaveData>();
  launch->mLoadSessionData->mNodeMap.insert(std::make_pair(static_cast<moho::EntId>(7), fa::string("1")));

  const std::unique_ptr<moho::CWldSession> session = StartSession(launch);
  ASSERT_NE(session->mPendingSaveData, nullptr);
  ASSERT_EQ(session->mPendingSaveData->mNodeMap.size(), 1u);
  EXPECT_EQ(session->mPendingSaveData->mNodeMap.begin()->second, "1");
}

TEST(
  LoadedGroups,
  ANewGameHasNone
)
{
  const std::unique_ptr<moho::CWldSession> session = StartSession(std::make_shared<moho::LaunchInfoNew>());
  EXPECT_EQ(session->mPendingSaveData, nullptr);
}
