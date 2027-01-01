// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: what the loading screen of the updated look shows
// (/scfa/modules/lua/ui/game/loadingglass.lua). The interface has no session while a game loads, so
// it reads the game from the launch data the engine loads it with.

#include <exception>

#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_String.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/WldSessionInfo.h"
#include "scfa/core/utils/Logging.h"

namespace moho
{
  namespace
  {
    /**
     * Pushes the game that is about to load as a table, or nil when none is.
     */
    void PushLoadingInfo(
      LuaPlus::LuaState* const state
    )
    {
      const SWldSessionInfo* const pending = WLD_GetPendingSessionInfo();
      LaunchInfoBase* const launch = pending != nullptr ? pending->mLaunchInfo.get() : nullptr;
      if (launch == nullptr) {
        lua_pushnil(state->m_state);
        return;
      }

      LuaPlus::LuaObject info;
      info.AssignNewTable(state, 0, 0);
      info.SetBoolean("replay", pending->mIsReplay);
      info.SetBoolean("multiplayer", pending->mIsMultiplayer);
      info.SetBoolean("saved", launch->GetLoad() != nullptr);

      LuaPlus::LuaObject scenario;
      (void)SCR_FromString(&scenario, launch->mScenarioInfo, state);
      if (scenario.IsTable()) {
        info.SetObject("scenario", scenario);
      }

      LuaPlus::LuaObject armies;
      armies.AssignNewTable(state, 0, 0);
      if (const LaunchInfoNew* const fresh = launch->GetNew(); fresh != nullptr) {
        int index = 0;
        for (const fa::string& text : fresh->mStrVec) {
          LuaPlus::LuaObject army;
          (void)SCR_FromString(&army, text, state);
          if (army.IsTable()) {
            armies.SetObject(++index, army);
          }
        }
      }
      info.SetObject("armies", armies);

      for (const SSTICommandSource& source : launch->mCommandSources.mSrcs) {
        if (source.mIndex == pending->mSourceId) {
          info.SetString("player", source.mName.c_str());
          break;
        }
      }
      info.PushStack(state);
    }

    int LoadingInfoBinding(
      lua_State* const luaContext
    )
    {
      LuaPlus::LuaState* const state = SCR_ResolveBindingState(luaContext);
      if (state == nullptr || state->m_state == nullptr) {
        return 0;
      }
      SCR_ExpectExactArgs(state, 0, "ScfaUi_LoadingInfo()");
      try {
        PushLoadingInfo(state);
      } catch (const std::exception& error) {
        scfa::Warnf("ScfaUi_LoadingInfo: %s", error.what());
        lua_pushnil(state->m_state);
      }
      return 1;
    }

    CScrLuaBinder sLoadingInfoBinder(
      SCR_UserLuaInitSet(),
      "ScfaUi_LoadingInfo",
      &LoadingInfoBinding,
      nullptr,
      "<global>",
      "table ScfaUi_LoadingInfo() - the game that is loading: { replay, multiplayer, saved, player = this player's "
      "name, scenario = its scenario table, armies = { each army's setup, in order } }; nil when no game loads."
    );
  } // namespace
} // namespace moho
