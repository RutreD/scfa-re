// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: what the interface's Lua can ask without changing anything: the ground's height,
// a console variable's value, a unit's repair rate, whether it can be captured, and a factory's queue. FAF's Lua read
// them from debug statistics, a text the sim sent along, or by switching the shown factory.

#include <cstdint>

#include "legacy/containers/String.h"
#include "lua/LuaObject.h"
#include "moho/console/CConCommand.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/WeakPtr.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/STIMap.h"
#include "moho/ui/UiRuntimeTypes.h"
#include "moho/unit/core/UserUnit.h"

namespace
{
  using moho::CScrLuaBinder;

  /**
   * The session's map, or null outside a game.
   */
  [[nodiscard]] const moho::STIMap* SessionMap()
  {
    const moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr || session->mWldMap == nullptr || session->mWldMap->mTerrainRes == nullptr) {
      return nullptr;
    }
    return session->mWldMap->mTerrainRes->mMap;
  }

  template <bool WithWater>
  int GetHeight(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    moho::SCR_ExpectExactArgs(state, 2, WithWater ? "GetSurfaceHeight(x, z)" : "GetTerrainHeight(x, z)");
    const auto x = static_cast<float>(LuaPlus::LuaStackObject(state, 1).GetNumber());
    const auto z = static_cast<float>(LuaPlus::LuaStackObject(state, 2).GetNumber());
    const moho::STIMap* const map = SessionMap();
    if (map == nullptr) {
      lua_pushnil(state->m_state);
      return 1;
    }
    float height = map->mHeightField->GetElevation(x, z);
    if (WithWater && map->GetWaterElevationAt(x, z) > height) {
      height = map->GetWaterElevationAt(x, z);
    }
    lua_pushnumber(state->m_state, height);
    return 1;
  }

  template <class T>
  [[nodiscard]] bool PushNumber(
    lua_State* const luaContext,
    moho::CConCommand* const command
  )
  {
    const auto* const variable = dynamic_cast<const moho::TConVar<T>*>(command);
    if (variable == nullptr) {
      return false;
    }
    lua_pushnumber(luaContext, static_cast<float>(*variable->mValue));
    return true;
  }

  int GetConsoleVariable(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    lua_State* const L = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, "GetConsoleVariable(name)");
    moho::CConCommand* const command = moho::CON_FindCommand(LuaPlus::LuaStackObject(state, 1).GetString());
    if (const auto* const flag = dynamic_cast<const moho::TConVar<bool>*>(command)) {
      lua_pushboolean(L, *flag->mValue ? 1 : 0);
    } else if (
      !PushNumber<int>(L, command) && !PushNumber<float>(L, command) && !PushNumber<std::uint8_t>(L, command) &&
      !PushNumber<std::uint32_t>(L, command)
    ) {
      lua_pushnil(L);
    }
    return 1;
  }

  int GetFactoryQueue(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    moho::SCR_ExpectExactArgs(state, 1, "GetFactoryQueue(unit)");
    const LuaPlus::LuaObject object(LuaPlus::LuaStackObject(state, 1));
    moho::WeakPtr<moho::UserUnit> factory(moho::GetUserUnitOptional(object, state));

    // Reading a queue names its factory as the one on show; the one the player looks at comes back afterwards.
    moho::FactoryQueueDisplaySnapshot queue;
    const moho::WeakPtr<moho::UserUnit> shown = moho::sCurrentBuildFactory;
    moho::RebuildFactoryQueueDisplaySnapshot(queue, factory);
    moho::sCurrentBuildFactory = shown;

    LuaPlus::LuaObject table;
    moho::BuildFactoryQueueLuaTable(queue, state, &table);
    table.PushStack(state);
    return 1;
  }

  CScrLuaBinder gGetTerrainHeightBinder(
    moho::SCR_UserLuaInitSet(),
    "GetTerrainHeight",
    &GetHeight<false>,
    nullptr,
    "<global>",
    "number GetTerrainHeight(x, z) - the ground's height at a place of the map, under any water; nil outside a game. "
    "Engine addition."
  );
  CScrLuaBinder gGetSurfaceHeightBinder(
    moho::SCR_UserLuaInitSet(),
    "GetSurfaceHeight",
    &GetHeight<true>,
    nullptr,
    "<global>",
    "number GetSurfaceHeight(x, z) - the height of the ground or of the water above it; nil outside a game. Engine "
    "addition."
  );
  CScrLuaBinder gGetConsoleVariableBinder(
    moho::SCR_UserLuaInitSet(),
    "GetConsoleVariable",
    &GetConsoleVariable,
    nullptr,
    "<global>",
    "value GetConsoleVariable(name) - a console variable's value, a number or a boolean; nil when there is none of "
    "that "
    "name. Engine addition."
  );
  CScrLuaBinder gGetFactoryQueueBinder(
    moho::SCR_UserLuaInitSet(),
    "GetFactoryQueue",
    &GetFactoryQueue,
    nullptr,
    "<global>",
    "queue GetFactoryQueue(unit) - what a factory has queued, as a list of { id, count }, without showing it; empty "
    "when "
    "it has nothing. Engine addition."
  );
} // namespace
