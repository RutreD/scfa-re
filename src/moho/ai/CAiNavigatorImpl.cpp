// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiNavigatorImpl.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "scfa/core/utils/Logging.h"
#include <cmath>

#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/reflection/SerializationError.h"
#include "lua/LuaObject.h"
#include "moho/ai/CAiBrain.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaClassBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/SCR_FromLua.h"
#include "moho/lua/SCR_ToLua.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SFootprint.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/UnitTickStamps.h"
#include "scfa/core/reflection/Reflection.h"

using namespace moho;

namespace moho
{
  int cfunc_CAiNavigatorImplSetGoalL(LuaPlus::LuaState* state);
  int cfunc_CAiNavigatorImplSetGoal(lua_State* luaContext);
  CScrLuaInitForm* func_CAiNavigatorImplSetGoal_LuaFuncDef();
  int cfunc_CAiNavigatorImplSetDestUnitL(LuaPlus::LuaState* state);
  int cfunc_CAiNavigatorImplSetDestUnit(lua_State* luaContext);
  CScrLuaInitForm* func_CAiNavigatorImplSetDestUnit_LuaFuncDef();
  int cfunc_CAiNavigatorImplAbortMoveL(LuaPlus::LuaState* state);
  int cfunc_CAiNavigatorImplAbortMove(lua_State* luaContext);
  CScrLuaInitForm* func_CAiNavigatorImplAbortMove_LuaFuncDef();
  int cfunc_CAiNavigatorImplBroadcastResumeTaskEventL(LuaPlus::LuaState* state);
  int cfunc_CAiNavigatorImplBroadcastResumeTaskEvent(lua_State* luaContext);
  CScrLuaInitForm* func_CAiNavigatorImplBroadcastResumeTaskEvent_LuaFuncDef();
  int cfunc_CAiNavigatorImplSetSpeedThroughGoalL(LuaPlus::LuaState* state);
  int cfunc_CAiNavigatorImplSetSpeedThroughGoal(lua_State* luaContext);
  CScrLuaInitForm* func_CAiNavigatorImplSetSpeedThroughGoal_LuaFuncDef();
  int cfunc_CAiNavigatorImplGetCurrentTargetPosL(LuaPlus::LuaState* state);
  int cfunc_CAiNavigatorImplGetCurrentTargetPos(lua_State* luaContext);
  CScrLuaInitForm* func_CAiNavigatorImplGetCurrentTargetPos_LuaFuncDef();
  int cfunc_CAiNavigatorImplGetGoalPosL(LuaPlus::LuaState* state);
  int cfunc_CAiNavigatorImplGetGoalPos(lua_State* luaContext);
  CScrLuaInitForm* func_CAiNavigatorImplGetGoalPos_LuaFuncDef();
  int cfunc_CAiNavigatorImplGetStatusL(LuaPlus::LuaState* state);
  int cfunc_CAiNavigatorImplGetStatus(lua_State* luaContext);
  CScrLuaInitForm* func_CAiNavigatorImplGetStatus_LuaFuncDef();
  int cfunc_CAiNavigatorImplHasGoodPathL(LuaPlus::LuaState* state);
  int cfunc_CAiNavigatorImplHasGoodPath(lua_State* luaContext);
  CScrLuaInitForm* func_CAiNavigatorImplHasGoodPath_LuaFuncDef();
  int cfunc_CAiNavigatorImplFollowingLeaderL(LuaPlus::LuaState* state);
  int cfunc_CAiNavigatorImplFollowingLeader(lua_State* luaContext);
  CScrLuaInitForm* func_CAiNavigatorImplFollowingLeader_LuaFuncDef();
  int cfunc_CAiNavigatorImplIgnoreFormationL(LuaPlus::LuaState* state);
  int cfunc_CAiNavigatorImplIgnoreFormation(lua_State* luaContext);
  CScrLuaInitForm* func_CAiNavigatorImplIgnoreFormation_LuaFuncDef();
  int cfunc_CAiNavigatorImplIsIgnorningFormationL(LuaPlus::LuaState* state);
  int cfunc_CAiNavigatorImplIsIgnorningFormation(lua_State* luaContext);
  CScrLuaInitForm* func_CAiNavigatorImplIsIgnorningFormation_LuaFuncDef();
  int cfunc_CAiNavigatorImplAtgoalL(LuaPlus::LuaState* state);
  int cfunc_CAiNavigatorImplAtgoal(lua_State* luaContext);
  CScrLuaInitForm* func_CAiNavigatorImplAtgoal_LuaFuncDef();
  int cfunc_CAiNavigatorImplCanPathToGoalL(LuaPlus::LuaState* state);
  int cfunc_CAiNavigatorImplCanPathToGoal(lua_State* luaContext);
  CScrLuaInitForm* func_CAiNavigatorImplCanPathToGoal_LuaFuncDef();
} // namespace moho

namespace
{
  constexpr const char* kLuaExpectedArgsWarning = "%s\n  requires %d args, but got %d";
  constexpr const char* kNavigatorLuaModulePath = "/lua/sim/Navigator.lua";
  constexpr const char* kNavigatorLuaClassName = "Navigator";
  constexpr const char* kNavigatorImplLuaClassName = "CAiNavigatorImpl";
  constexpr const char* kNavigatorSetGoalMethodName = "SetGoal";
  constexpr const char* kNavigatorSetGoalHelpText = "Set the navigator's destination as a particular position";
  constexpr const char* kNavigatorSetDestUnitMethodName = "SetDestUnit";
  constexpr const char* kNavigatorSetDestUnitHelpText =
    "Set the navigator's destination as another unit (chase/follow)";
  constexpr const char* kNavigatorAbortMoveMethodName = "AbortMove";
  constexpr const char* kNavigatorAbortMoveHelpText =
    "Abort the current move and put the navigator back to an idle state";
  constexpr const char* kNavigatorBroadcastResumeTaskEventMethodName = "BroadcastResumeTaskEvent";
  constexpr const char* kNavigatorBroadcastResumeTaskEventHelpText =
    "Broadcast event to resume any listening task that is currently suspended";
  constexpr const char* kNavigatorSetSpeedThroughGoalMethodName = "SetSpeedThroughGoal";
  constexpr const char* kNavigatorSetSpeedThroughGoalHelpText =
    " Set flag in navigator so the unit will know whether to stop at final goal  or speed through it. This would be "
    "set "
    "to True during a patrol or a series  of waypoints in a complex path.";
  constexpr const char* kNavigatorGetCurrentTargetPosMethodName = "GetCurrentTargetPos";
  constexpr const char* kNavigatorGetCurrentTargetPosHelpText =
    "This returns the current navigator target position for the unit";
  constexpr const char* kNavigatorGetGoalPosMethodName = "GetGoalPos";
  constexpr const char* kNavigatorGetGoalPosHelpText = "This returns the current goal position of our navigator";
  constexpr const char* kNavigatorGetStatusMethodName = "GetStatus";
  constexpr const char* kNavigatorHasGoodPathMethodName = "HasGoodPath";
  constexpr const char* kNavigatorFollowingLeaderMethodName = "FollowingLeader";
  constexpr const char* kNavigatorIgnoreFormationMethodName = "IgnoreFormation";
  constexpr const char* kNavigatorIsIgnorningFormationMethodName = "IsIgnorningFormation";
  constexpr const char* kNavigatorAtGoalMethodName = "AtGoal";
  constexpr const char* kNavigatorCanPathToGoalMethodName = "CanPathToGoal";
  constexpr const char* kNavigatorEmptyHelpText = "";

  template <typename TObject>
  [[nodiscard]] TObject* ReadPointerWithType(
    scfa::ReadArchive* const archive,
    const scfa::RRef& ownerRef,
    scfa::RType* const expectedType
  )
  {
    const scfa::TrackedPointerInfo tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    const scfa::RRef source{tracked.object, tracked.type};
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, expectedType);
    return static_cast<TObject*>(upcast.mObj);
  }

  template <typename TObject>
  void WritePointerWithType(
    scfa::WriteArchive* const archive,
    TObject* const object,
    scfa::RType* const staticType,
    const scfa::TrackedPointerState state,
    const scfa::RRef& ownerRef
  )
  {
    const scfa::RRef objectRef = scfa::MakeDerivedRef(object, staticType);
    scfa::WriteRawPointer(archive, objectRef, state, ownerRef);
  }

  /**
   * Returns `CScrLuaMetatableFactory<CAiNavigatorImpl>::sInstance.Get(state)`.
   */
  [[nodiscard]] LuaPlus::LuaObject GetNavigatorImplFactoryMetatable(
    LuaPlus::LuaState* const state
  )
  {
    return CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance().Get(state);
  }

  [[nodiscard]] CScrLuaInitFormSet& SimLuaInitSet()
  {
    if (CScrLuaInitFormSet* const set = moho::SCR_FindLuaInitFormSet("Sim"); set != nullptr) {
      return *set;
    }

    static CScrLuaInitFormSet fallbackSet("Sim");
    return fallbackSet;
  }

  [[nodiscard]] SAiNavigatorGoal BuildSingleCellGoalFromWorldPos(
    const moho::math::Vector3f& worldPos,
    const SFootprint& footprint
  ) noexcept
  {
    const std::int32_t minXCell =
      static_cast<std::int32_t>(std::lrintf(worldPos.x - (static_cast<float>(footprint.mSizeX) * 0.5f)));
    const std::int32_t minZCell =
      static_cast<std::int32_t>(std::lrintf(worldPos.z - (static_cast<float>(footprint.mSizeZ) * 0.5f)));

    const std::int16_t packedMinX = static_cast<std::int16_t>(minXCell);
    const std::int16_t packedMinZ = static_cast<std::int16_t>(minZCell);

    SAiNavigatorGoal goal{};
    goal.minX = static_cast<std::int32_t>(packedMinX);
    goal.minZ = static_cast<std::int32_t>(packedMinZ);
    goal.maxX = static_cast<std::int32_t>(packedMinX) + 1;
    goal.maxZ = static_cast<std::int32_t>(packedMinZ) + 1;
    goal.aux0 = 0;
    goal.aux1 = 0;
    goal.aux2 = 0;
    goal.aux3 = 0;
    goal.aux4 = 0;
    return goal;
  }

  template <CScrLuaInitForm* (*Target)()>
  [[nodiscard]] CScrLuaInitForm* ForwardNavigatorLuaThunk() noexcept
  {
    return Target();
  }

} // namespace

scfa::RType* CAiNavigatorImpl::sType = nullptr;
CScrLuaMetatableFactory<CAiNavigatorImpl> CScrLuaMetatableFactory<CAiNavigatorImpl>::sInstance{};

/**
 * Resolves one navigator and one world-space target position, then builds a
 * one-cell goal rectangle and forwards it to `IAiNavigator::SetGoal`.
 */
int moho::cfunc_CAiNavigatorImplSetGoalL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kNavigatorSetGoalHelpText);

  const LuaPlus::LuaObject navigatorObject(LuaPlus::LuaStackObject(state, 1));
  CAiNavigatorImpl* const navigator = SCR_FromLua_CAiNavigatorImpl(navigatorObject, state);

  const LuaPlus::LuaObject targetPosObject(LuaPlus::LuaStackObject(state, 2));
  const moho::math::Vector3f targetPos = SCR_FromLuaCopy<moho::math::Vector3<float>>(targetPosObject);

  const SAiNavigatorGoal goal = BuildSingleCellGoalFromWorldPos(targetPos, navigator->GetUnit()->GetFootprint());
  navigator->SetGoal(goal);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiNavigatorImplSetGoalL`.
 */
int moho::cfunc_CAiNavigatorImplSetGoal(
  lua_State* const luaContext
)
{
  return cfunc_CAiNavigatorImplSetGoalL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiNavigatorImpl:SetGoal(position)` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiNavigatorImplSetGoal_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    kNavigatorSetGoalMethodName,
    &moho::cfunc_CAiNavigatorImplSetGoal,
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    kNavigatorImplLuaClassName,
    kNavigatorSetGoalHelpText
  );
  return &binder;
}

/**
 * Resolves one navigator and one destination entity object, then forwards the
 * destination lane to `IAiNavigator::SetDestUnit`.
 */
int moho::cfunc_CAiNavigatorImplSetDestUnitL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kNavigatorSetDestUnitHelpText);

  const LuaPlus::LuaObject navigatorObject(LuaPlus::LuaStackObject(state, 1));
  CAiNavigatorImpl* const navigator = SCR_FromLua_CAiNavigatorImpl(navigatorObject, state);

  const LuaPlus::LuaObject destinationEntityObject(LuaPlus::LuaStackObject(state, 2));
  Entity* const destinationEntity = SCR_FromLua_Entity(destinationEntityObject, state);
  navigator->SetDestUnit(destinationEntity);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiNavigatorImplSetDestUnitL`.
 */
int moho::cfunc_CAiNavigatorImplSetDestUnit(
  lua_State* const luaContext
)
{
  return cfunc_CAiNavigatorImplSetDestUnitL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiNavigatorImpl:SetDestUnit(entity)` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiNavigatorImplSetDestUnit_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    kNavigatorSetDestUnitMethodName,
    &moho::cfunc_CAiNavigatorImplSetDestUnit,
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    kNavigatorImplLuaClassName,
    kNavigatorSetDestUnitHelpText
  );
  return &binder;
}

/**
 * Resolves one navigator and dispatches its abort-move path.
 */
int moho::cfunc_CAiNavigatorImplAbortMoveL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kNavigatorAbortMoveHelpText);

  const LuaPlus::LuaObject navigatorObject(LuaPlus::LuaStackObject(state, 1));
  CAiNavigatorImpl* const navigator = SCR_FromLua_CAiNavigatorImpl(navigatorObject, state);
  navigator->AbortMove();
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiNavigatorImplAbortMoveL`.
 */
int moho::cfunc_CAiNavigatorImplAbortMove(
  lua_State* const luaContext
)
{
  return cfunc_CAiNavigatorImplAbortMoveL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiNavigatorImpl:AbortMove()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiNavigatorImplAbortMove_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    kNavigatorAbortMoveMethodName,
    &moho::cfunc_CAiNavigatorImplAbortMove,
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    kNavigatorImplLuaClassName,
    kNavigatorAbortMoveHelpText
  );
  return &binder;
}

/**
 * Resolves one navigator and broadcasts the resume-task event to listeners.
 */
int moho::cfunc_CAiNavigatorImplBroadcastResumeTaskEventL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kNavigatorBroadcastResumeTaskEventHelpText);

  const LuaPlus::LuaObject navigatorObject(LuaPlus::LuaStackObject(state, 1));
  CAiNavigatorImpl* const navigator = SCR_FromLua_CAiNavigatorImpl(navigatorObject, state);
  navigator->BroadcastResumeTaskEvent();
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiNavigatorImplBroadcastResumeTaskEventL`.
 */
int moho::cfunc_CAiNavigatorImplBroadcastResumeTaskEvent(
  lua_State* const luaContext
)
{
  return cfunc_CAiNavigatorImplBroadcastResumeTaskEventL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiNavigatorImpl:BroadcastResumeTaskEvent()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiNavigatorImplBroadcastResumeTaskEvent_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    kNavigatorBroadcastResumeTaskEventMethodName,
    &moho::cfunc_CAiNavigatorImplBroadcastResumeTaskEvent,
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    kNavigatorImplLuaClassName,
    kNavigatorBroadcastResumeTaskEventHelpText
  );
  return &binder;
}

/**
 * Resolves one navigator and one boolean lane, then forwards it to
 * `IAiNavigator::SetSpeedThroughGoal`.
 */
int moho::cfunc_CAiNavigatorImplSetSpeedThroughGoalL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kNavigatorSetSpeedThroughGoalHelpText);

  const LuaPlus::LuaObject navigatorObject(LuaPlus::LuaStackObject(state, 1));
  CAiNavigatorImpl* const navigator = SCR_FromLua_CAiNavigatorImpl(navigatorObject, state);

  const bool enableSpeedThroughGoal = LuaPlus::LuaStackObject(state, 2).GetBoolean();
  navigator->SetSpeedThroughGoal(enableSpeedThroughGoal);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiNavigatorImplSetSpeedThroughGoalL`.
 */
int moho::cfunc_CAiNavigatorImplSetSpeedThroughGoal(
  lua_State* const luaContext
)
{
  return cfunc_CAiNavigatorImplSetSpeedThroughGoalL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiNavigatorImpl:SetSpeedThroughGoal(enabled)` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiNavigatorImplSetSpeedThroughGoal_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    kNavigatorSetSpeedThroughGoalMethodName,
    &moho::cfunc_CAiNavigatorImplSetSpeedThroughGoal,
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    kNavigatorImplLuaClassName,
    kNavigatorSetSpeedThroughGoalHelpText
  );
  return &binder;
}

/**
 * Resolves one navigator and returns current target world position to Lua.
 */
int moho::cfunc_CAiNavigatorImplGetCurrentTargetPosL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kNavigatorGetCurrentTargetPosHelpText);

  const LuaPlus::LuaObject navigatorObject(LuaPlus::LuaStackObject(state, 1));
  CAiNavigatorImpl* const navigator = SCR_FromLua_CAiNavigatorImpl(navigatorObject, state);

  const moho::math::Vector3f currentTargetPos = navigator->GetCurrentTargetPos();
  const LuaPlus::LuaObject currentTargetPosObject = SCR_ToLua<moho::math::Vector3<float>>(state, currentTargetPos);
  currentTargetPosObject.PushStack(state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiNavigatorImplGetCurrentTargetPosL`.
 */
int moho::cfunc_CAiNavigatorImplGetCurrentTargetPos(
  lua_State* const luaContext
)
{
  return cfunc_CAiNavigatorImplGetCurrentTargetPosL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiNavigatorImpl:GetCurrentTargetPos()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiNavigatorImplGetCurrentTargetPos_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    kNavigatorGetCurrentTargetPosMethodName,
    &moho::cfunc_CAiNavigatorImplGetCurrentTargetPos,
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    kNavigatorImplLuaClassName,
    kNavigatorGetCurrentTargetPosHelpText
  );
  return &binder;
}

/**
 * Resolves one navigator and returns current goal world position to Lua.
 */
int moho::cfunc_CAiNavigatorImplGetGoalPosL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kNavigatorGetGoalPosHelpText);

  const LuaPlus::LuaObject navigatorObject(LuaPlus::LuaStackObject(state, 1));
  CAiNavigatorImpl* const navigator = SCR_FromLua_CAiNavigatorImpl(navigatorObject, state);

  const moho::math::Vector3f goalPos = navigator->GetGoalPos();
  const LuaPlus::LuaObject goalPosObject = SCR_ToLua<moho::math::Vector3<float>>(state, goalPos);
  goalPosObject.PushStack(state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiNavigatorImplGetGoalPosL`.
 */
int moho::cfunc_CAiNavigatorImplGetGoalPos(
  lua_State* const luaContext
)
{
  return cfunc_CAiNavigatorImplGetGoalPosL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiNavigatorImpl:GetGoalPos()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiNavigatorImplGetGoalPos_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    kNavigatorGetGoalPosMethodName,
    &moho::cfunc_CAiNavigatorImplGetGoalPos,
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    kNavigatorImplLuaClassName,
    kNavigatorGetGoalPosHelpText
  );
  return &binder;
}

/**
 * Resolves one navigator and pushes its status enum as a Lua number.
 */
int moho::cfunc_CAiNavigatorImplGetStatusL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kNavigatorEmptyHelpText);

  const LuaPlus::LuaObject navigatorObject(LuaPlus::LuaStackObject(state, 1));
  CAiNavigatorImpl* const navigator = SCR_FromLua_CAiNavigatorImpl(navigatorObject, state);

  lua_pushnumber(rawState, static_cast<float>(navigator->GetStatus()));
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiNavigatorImplGetStatusL`.
 */
int moho::cfunc_CAiNavigatorImplGetStatus(
  lua_State* const luaContext
)
{
  return cfunc_CAiNavigatorImplGetStatusL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiNavigatorImpl:GetStatus()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiNavigatorImplGetStatus_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    kNavigatorGetStatusMethodName,
    &moho::cfunc_CAiNavigatorImplGetStatus,
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    kNavigatorImplLuaClassName,
    kNavigatorEmptyHelpText
  );
  return &binder;
}

/**
 * Resolves one navigator and returns whether its current path is considered
 * valid.
 */
int moho::cfunc_CAiNavigatorImplHasGoodPathL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kNavigatorEmptyHelpText);

  const LuaPlus::LuaObject navigatorObject(LuaPlus::LuaStackObject(state, 1));
  CAiNavigatorImpl* const navigator = SCR_FromLua_CAiNavigatorImpl(navigatorObject, state);

  lua_pushboolean(rawState, navigator->HasGoodPath() ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiNavigatorImplHasGoodPathL`.
 */
int moho::cfunc_CAiNavigatorImplHasGoodPath(
  lua_State* const luaContext
)
{
  return cfunc_CAiNavigatorImplHasGoodPathL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiNavigatorImpl:HasGoodPath()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiNavigatorImplHasGoodPath_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    kNavigatorHasGoodPathMethodName,
    &moho::cfunc_CAiNavigatorImplHasGoodPath,
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    kNavigatorImplLuaClassName,
    kNavigatorEmptyHelpText
  );
  return &binder;
}

/**
 * Resolves one navigator and returns whether it is currently following a
 * formation leader.
 */
int moho::cfunc_CAiNavigatorImplFollowingLeaderL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kNavigatorEmptyHelpText);

  const LuaPlus::LuaObject navigatorObject(LuaPlus::LuaStackObject(state, 1));
  CAiNavigatorImpl* const navigator = SCR_FromLua_CAiNavigatorImpl(navigatorObject, state);

  lua_pushboolean(rawState, navigator->FollowingLeader() ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiNavigatorImplFollowingLeaderL`.
 */
int moho::cfunc_CAiNavigatorImplFollowingLeader(
  lua_State* const luaContext
)
{
  return cfunc_CAiNavigatorImplFollowingLeaderL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiNavigatorImpl:FollowingLeader()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiNavigatorImplFollowingLeader_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    kNavigatorFollowingLeaderMethodName,
    &moho::cfunc_CAiNavigatorImplFollowingLeader,
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    kNavigatorImplLuaClassName,
    kNavigatorEmptyHelpText
  );
  return &binder;
}

/**
 * Resolves one navigator and applies one boolean ignore-formation flag.
 */
int moho::cfunc_CAiNavigatorImplIgnoreFormationL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kNavigatorEmptyHelpText);

  const LuaPlus::LuaObject navigatorObject(LuaPlus::LuaStackObject(state, 1));
  CAiNavigatorImpl* const navigator = SCR_FromLua_CAiNavigatorImpl(navigatorObject, state);

  const bool ignoreFormation = LuaPlus::LuaStackObject(state, 2).GetBoolean();
  navigator->IgnoreFormation(ignoreFormation);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiNavigatorImplIgnoreFormationL`.
 */
int moho::cfunc_CAiNavigatorImplIgnoreFormation(
  lua_State* const luaContext
)
{
  return cfunc_CAiNavigatorImplIgnoreFormationL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiNavigatorImpl:IgnoreFormation(ignore)` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiNavigatorImplIgnoreFormation_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    kNavigatorIgnoreFormationMethodName,
    &moho::cfunc_CAiNavigatorImplIgnoreFormation,
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    kNavigatorImplLuaClassName,
    kNavigatorEmptyHelpText
  );
  return &binder;
}

/**
 * Resolves one navigator and returns whether formation constraints are ignored.
 */
int moho::cfunc_CAiNavigatorImplIsIgnorningFormationL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kNavigatorEmptyHelpText);

  const LuaPlus::LuaObject navigatorObject(LuaPlus::LuaStackObject(state, 1));
  CAiNavigatorImpl* const navigator = SCR_FromLua_CAiNavigatorImpl(navigatorObject, state);

  lua_pushboolean(rawState, navigator->IsIgnoringFormation() ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiNavigatorImplIsIgnorningFormationL`.
 */
int moho::cfunc_CAiNavigatorImplIsIgnorningFormation(
  lua_State* const luaContext
)
{
  return cfunc_CAiNavigatorImplIsIgnorningFormationL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiNavigatorImpl:IsIgnorningFormation()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiNavigatorImplIsIgnorningFormation_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    kNavigatorIsIgnorningFormationMethodName,
    &moho::cfunc_CAiNavigatorImplIsIgnorningFormation,
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    kNavigatorImplLuaClassName,
    kNavigatorEmptyHelpText
  );
  return &binder;
}

/**
 * Resolves one navigator and returns whether it has reached its goal area.
 */
int moho::cfunc_CAiNavigatorImplAtgoalL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kNavigatorEmptyHelpText);

  const LuaPlus::LuaObject navigatorObject(LuaPlus::LuaStackObject(state, 1));
  CAiNavigatorImpl* const navigator = SCR_FromLua_CAiNavigatorImpl(navigatorObject, state);

  lua_pushboolean(rawState, navigator->AtGoal() ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiNavigatorImplAtgoalL`.
 */
int moho::cfunc_CAiNavigatorImplAtgoal(
  lua_State* const luaContext
)
{
  return cfunc_CAiNavigatorImplAtgoalL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiNavigatorImpl:AtGoal()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiNavigatorImplAtgoal_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    kNavigatorAtGoalMethodName,
    &moho::cfunc_CAiNavigatorImplAtgoal,
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    kNavigatorImplLuaClassName,
    kNavigatorEmptyHelpText
  );
  return &binder;
}

/**
 * Resolves one navigator plus goal-position lane, builds one-cell goal rect,
 * and returns `CanPathTo(...)` as Lua boolean.
 */
int moho::cfunc_CAiNavigatorImplCanPathToGoalL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  const int argumentCount = lua_gettop(rawState);
  // Keep binary shape: this lane checks for one arg but still reads stack slot
  // #2 as goal-position payload.
  if (argumentCount != 1) {
    LuaPlus::LuaState::Error(state, kLuaExpectedArgsWarning, kNavigatorEmptyHelpText, 1, argumentCount);
  }

  const LuaPlus::LuaObject navigatorObject(LuaPlus::LuaStackObject(state, 1));
  CAiNavigatorImpl* const navigator = SCR_FromLua_CAiNavigatorImpl(navigatorObject, state);

  const LuaPlus::LuaObject goalPosObject(LuaPlus::LuaStackObject(state, 2));
  moho::math::Vector3f goalPos = SCR_FromLuaCopy<moho::math::Vector3<float>>(goalPosObject);
  const SAiNavigatorGoal goal = BuildSingleCellGoalFromWorldPos(goalPos, navigator->GetUnit()->GetFootprint());

  // Slot-15 lane writes its target-lane probe back into the goal-position
  // scratch slot; the value itself is discarded (only the bool is returned).
  lua_pushboolean(rawState, navigator->CanPathTo(&goalPos, goal) ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiNavigatorImplCanPathToGoalL`.
 */
int moho::cfunc_CAiNavigatorImplCanPathToGoal(
  lua_State* const luaContext
)
{
  return cfunc_CAiNavigatorImplCanPathToGoalL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiNavigatorImpl:CanPathToGoal(...)` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiNavigatorImplCanPathToGoal_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    kNavigatorCanPathToGoalMethodName,
    &moho::cfunc_CAiNavigatorImplCanPathToGoal,
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    kNavigatorImplLuaClassName,
    kNavigatorEmptyHelpText
  );
  return &binder;
}

/**
 * Publishes CAiNavigatorImpl's method table as `moho.navigator_methods`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplLuaInitFormAnchor()
{
  static CScrLuaClassBinder binder(
    SimLuaInitSet(),
    "moho.navigator_methods",
    &CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance(),
    "CAiNavigatorImpl",
    ""
  );
  return &binder;
}

/**
 * Forwards startup thunk to `func_CAiNavigatorImplSetGoal_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplSetGoal_LuaFuncDef()
{
  return ForwardNavigatorLuaThunk<&func_CAiNavigatorImplSetGoal_LuaFuncDef>();
}

/**
 * Forwards startup thunk to `func_CAiNavigatorImplSetDestUnit_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplSetDestUnit_LuaFuncDef()
{
  return ForwardNavigatorLuaThunk<&func_CAiNavigatorImplSetDestUnit_LuaFuncDef>();
}

/**
 * Forwards startup thunk to `func_CAiNavigatorImplAbortMove_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplAbortMove_LuaFuncDef()
{
  return ForwardNavigatorLuaThunk<&func_CAiNavigatorImplAbortMove_LuaFuncDef>();
}

/**
 * Forwards startup thunk to `func_CAiNavigatorImplBroadcastResumeTaskEvent_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplBroadcastResumeTaskEvent_LuaFuncDef()
{
  return ForwardNavigatorLuaThunk<&func_CAiNavigatorImplBroadcastResumeTaskEvent_LuaFuncDef>();
}

/**
 * Forwards startup thunk to `func_CAiNavigatorImplSetSpeedThroughGoal_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplSetSpeedThroughGoal_LuaFuncDef()
{
  return ForwardNavigatorLuaThunk<&func_CAiNavigatorImplSetSpeedThroughGoal_LuaFuncDef>();
}

/**
 * Forwards startup thunk to `func_CAiNavigatorImplGetCurrentTargetPos_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplGetCurrentTargetPos_LuaFuncDef()
{
  return ForwardNavigatorLuaThunk<&func_CAiNavigatorImplGetCurrentTargetPos_LuaFuncDef>();
}

/**
 * Forwards startup thunk to `func_CAiNavigatorImplGetGoalPos_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplGetGoalPos_LuaFuncDef()
{
  return ForwardNavigatorLuaThunk<&func_CAiNavigatorImplGetGoalPos_LuaFuncDef>();
}

/**
 * Forwards startup thunk to `func_CAiNavigatorImplGetStatus_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplGetStatus_LuaFuncDef()
{
  return ForwardNavigatorLuaThunk<&func_CAiNavigatorImplGetStatus_LuaFuncDef>();
}

/**
 * Forwards startup thunk to `func_CAiNavigatorImplHasGoodPath_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplHasGoodPath_LuaFuncDef()
{
  return ForwardNavigatorLuaThunk<&func_CAiNavigatorImplHasGoodPath_LuaFuncDef>();
}

/**
 * Forwards startup thunk to `func_CAiNavigatorImplFollowingLeader_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplFollowingLeader_LuaFuncDef()
{
  return ForwardNavigatorLuaThunk<&func_CAiNavigatorImplFollowingLeader_LuaFuncDef>();
}

/**
 * Forwards startup thunk to `func_CAiNavigatorImplIgnoreFormation_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplIgnoreFormation_LuaFuncDef()
{
  return ForwardNavigatorLuaThunk<&func_CAiNavigatorImplIgnoreFormation_LuaFuncDef>();
}

/**
 * Forwards startup thunk to `func_CAiNavigatorImplIsIgnorningFormation_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplIsIgnorningFormation_LuaFuncDef()
{
  return ForwardNavigatorLuaThunk<&func_CAiNavigatorImplIsIgnorningFormation_LuaFuncDef>();
}

/**
 * Forwards startup thunk to `func_CAiNavigatorImplAtgoal_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplAtGoal_LuaFuncDef()
{
  return ForwardNavigatorLuaThunk<&func_CAiNavigatorImplAtgoal_LuaFuncDef>();
}

/**
 * Forwards startup thunk to `func_CAiNavigatorImplCanPathToGoal_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiNavigatorImplCanPathToGoal_LuaFuncDef()
{
  return ForwardNavigatorLuaThunk<&func_CAiNavigatorImplCanPathToGoal_LuaFuncDef>();
}

/**
 * Allocates and stores the startup Lua metatable-factory index for
 * `CScrLuaMetatableFactory<CAiNavigatorImpl>`.
 */
int moho::register_CScrLuaMetatableFactory_CAiNavigatorImpl_Index()
{
  const int index = CScrLuaObjectFactory::AllocateFactoryObjectIndex();
  CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance().SetFactoryObjectIndexForRecovery(index);
  return index;
}

namespace
{
  struct CAiNavigatorImplStartupBootstrap
  {
    CAiNavigatorImplStartupBootstrap()
    {
      (void)moho::register_CAiNavigatorImplLuaInitFormAnchor();
      (void)moho::register_CAiNavigatorImplSetGoal_LuaFuncDef();
      (void)moho::register_CAiNavigatorImplSetDestUnit_LuaFuncDef();
      (void)moho::register_CAiNavigatorImplAbortMove_LuaFuncDef();
      (void)moho::register_CAiNavigatorImplBroadcastResumeTaskEvent_LuaFuncDef();
      (void)moho::register_CAiNavigatorImplSetSpeedThroughGoal_LuaFuncDef();
      (void)moho::register_CAiNavigatorImplGetCurrentTargetPos_LuaFuncDef();
      (void)moho::register_CAiNavigatorImplGetGoalPos_LuaFuncDef();
      (void)moho::register_CAiNavigatorImplGetStatus_LuaFuncDef();
      (void)moho::register_CAiNavigatorImplHasGoodPath_LuaFuncDef();
      (void)moho::register_CAiNavigatorImplFollowingLeader_LuaFuncDef();
      (void)moho::register_CAiNavigatorImplIgnoreFormation_LuaFuncDef();
      (void)moho::register_CAiNavigatorImplIsIgnorningFormation_LuaFuncDef();
      (void)moho::register_CAiNavigatorImplAtGoal_LuaFuncDef();
      (void)moho::register_CAiNavigatorImplCanPathToGoal_LuaFuncDef();
      (void)moho::register_CScrLuaMetatableFactory_CAiNavigatorImpl_Index();
    }
  };

  [[maybe_unused]] CAiNavigatorImplStartupBootstrap gCAiNavigatorImplStartupBootstrap;

} // namespace

CScrLuaMetatableFactory<CAiNavigatorImpl>::CScrLuaMetatableFactory()
  : CScrLuaObjectFactory(CScrLuaObjectFactory::AllocateFactoryObjectIndex())
{}

CScrLuaMetatableFactory<CAiNavigatorImpl>& CScrLuaMetatableFactory<CAiNavigatorImpl>::Instance()
{
  return sInstance;
}

LuaPlus::LuaObject CScrLuaMetatableFactory<CAiNavigatorImpl>::Create(
  LuaPlus::LuaState* const state
)
{
  return SCR_CreateSimpleMetatable(state);
}

CAiNavigatorImpl::CAiNavigatorImpl()
  : CTask(nullptr, false)
  , mUnit(nullptr)
  , mIgnoreFormation(0)
  , mStatus(AINAVSTATUS_Idle)
{}

CAiNavigatorImpl::CAiNavigatorImpl(
  Unit* const unit
)
  : CAiNavigatorImpl()
{
  SCFA_ASSERT(unit != nullptr);
  LuaPlus::LuaState* const luaState = unit->SimulationRef ? unit->SimulationRef->mLuaState : nullptr;

  LuaPlus::LuaObject arg1;
  LuaPlus::LuaObject arg2;
  LuaPlus::LuaObject arg3;
  LuaPlus::LuaObject metatable = GetMetatable(luaState);
  CreateLuaObject(metatable, arg1, arg2, arg3);

  mUnit = unit;
  mIgnoreFormation = 0u;
  mStatus = AINAVSTATUS_Idle;

  SCFA_ASSERT(unit->ArmyRef != nullptr);
  CAiBrain* const brain = unit->ArmyRef->GetArmyBrain();
  SCFA_ASSERT(brain != nullptr);
  CTask::CreateTaskThread(static_cast<CTask*>(this), brain->mAiThreadStage, false);
}

CAiNavigatorImpl::~CAiNavigatorImpl()
{
  // Everything here is base teardown: InstanceCounter<CAiNavigatorImpl>'s -1,
  // then ~CScriptObject, ~CTask and ~IAiNavigator (with the
  // Broadcaster<EAiNavigatorEvent> owner-chain unlink).
}

/**
 * Loads reflected base lanes (`IAiNavigator`, `CScriptObject`, `CTask`)
 * followed by unit pointer, ignore-formation flag, and navigator status.
 */
void CAiNavigatorImpl::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int version
)
{
  if (!archive) {
    return;
  }

  if (version < 1) {
    throw scfa::SerializationError("version is stale.");
  }

  const scfa::RRef ownerRef{};
  archive->Read(scfa::RTypeOf<IAiNavigator>(), this, ownerRef);
  archive->Read(scfa::RTypeOf<CScriptObject>(), static_cast<CScriptObject*>(this), ownerRef);
  archive->Read(scfa::CachedLookup<CTask>(CTask::sType), static_cast<CTask*>(this), ownerRef);

  Unit* const loadedUnit = ReadPointerWithType<Unit>(archive, ownerRef, scfa::RTypeOf<Unit>());

  bool ignoreFormation = false;
  archive->ReadBool(&ignoreFormation);

  EAiNavigatorStatus status = AINAVSTATUS_Idle;
  archive->Read(scfa::RTypeOf<EAiNavigatorStatus>(), &status, ownerRef);

  mUnit = loadedUnit;
  mIgnoreFormation = ignoreFormation ? 1u : 0u;
  mStatus = status;
}

/**
 * Saves reflected base lanes (`IAiNavigator`, `CScriptObject`, `CTask`)
 * followed by unit pointer, ignore-formation flag, and navigator status.
 */
void CAiNavigatorImpl::MemberSerialize(
  scfa::WriteArchive* const archive,
  const int version
) const
{
  if (!archive) {
    return;
  }

  if (version < 1) {
    throw scfa::SerializationError("version is stale.");
  }

  const scfa::RRef ownerRef{};
  archive->Write(scfa::RTypeOf<IAiNavigator>(), this, ownerRef);
  archive->Write(scfa::RTypeOf<CScriptObject>(), static_cast<const CScriptObject*>(this), ownerRef);
  archive->Write(scfa::CachedLookup<CTask>(CTask::sType), static_cast<const CTask*>(this), ownerRef);

  WritePointerWithType(archive, mUnit, scfa::RTypeOf<Unit>(), scfa::TrackedPointerState::Unowned, ownerRef);

  archive->WriteBool(mIgnoreFormation != 0u);
  archive->Write(scfa::RTypeOf<EAiNavigatorStatus>(), &mStatus, ownerRef);
}

scfa::RType* CAiNavigatorImpl::GetClass() const
{
  scfa::RType* type = CAiNavigatorImpl::sType;
  if (!type) {
    type = scfa::LookupRType(typeid(CAiNavigatorImpl));
    CAiNavigatorImpl::sType = type;
  }
  return type;
}

scfa::RRef CAiNavigatorImpl::GetDerivedObjectRef()
{
  return scfa::MakeSelfRef(this);
}

LuaPlus::LuaObject CAiNavigatorImpl::GetMetatable(
  LuaPlus::LuaState* const luaState
)
{
  if (!luaState) {
    return {};
  }

  LuaPlus::LuaObject metatable;
  LuaPlus::LuaObject moduleObject = SCR_ImportLuaModule(luaState, kNavigatorLuaModulePath);
  if (!moduleObject.IsNil()) {
    LuaPlus::LuaObject navigatorTable = SCR_GetLuaTableField(luaState, moduleObject, kNavigatorLuaClassName);
    metatable = navigatorTable;
  }

  if (metatable.IsNil()) {
    metatable = GetNavigatorImplFactoryMetatable(luaState);
  }
  return metatable;
}

Unit* CAiNavigatorImpl::GetUnit()
{
  return mUnit;
}

void CAiNavigatorImpl::AbortMove()
{
  if (mUnit != nullptr && mUnit->SimulationRef != nullptr) {
    mUnit->SimulationRef->Logf(
      "  0x%08x->CAiNavigatorImpl::NavigatorAbortMove()\n", static_cast<std::uint32_t>(mUnit->GetEntityId())
    );
  }
  SetSpeedThroughGoal(false);
  if (NavigatorMakeIdle()) {
    BroadcastEvent(AINAVEVENT_Aborted);
  }
}

void CAiNavigatorImpl::BroadcastResumeTaskEvent()
{
  BroadcastEvent(AINAVEVENT_ResumeTask);
}

EAiNavigatorStatus CAiNavigatorImpl::GetStatus() const
{
  return mStatus;
}

void CAiNavigatorImpl::Func1() {}

SNavPath* CAiNavigatorImpl::GetNavPath() const
{
  return nullptr;
}

void CAiNavigatorImpl::PushStack(
  LuaPlus::LuaState* const luaState
)
{
  mLuaObj.PushStack(luaState);
}

void CAiNavigatorImpl::NoteNavigatorInput() const noexcept
{
  if (mUnit != nullptr) {
    UNIT_NoteOwnInput(*mUnit);
  }
}

bool CAiNavigatorImpl::NavigatorMakeIdle()
{
  if (mStatus == AINAVSTATUS_Idle) {
    return false;
  }

  mStatus = AINAVSTATUS_Idle;
  NoteNavigatorInput();
  return true;
}

namespace
{
  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct CAiNavigatorImplLuaFuncDefBootstrap
  {
    CAiNavigatorImplLuaFuncDefBootstrap()
    {
      (void)::moho::func_CAiNavigatorImplSetGoal_LuaFuncDef();
      (void)::moho::func_CAiNavigatorImplSetDestUnit_LuaFuncDef();
      (void)::moho::func_CAiNavigatorImplAbortMove_LuaFuncDef();
      (void)::moho::func_CAiNavigatorImplBroadcastResumeTaskEvent_LuaFuncDef();
      (void)::moho::func_CAiNavigatorImplSetSpeedThroughGoal_LuaFuncDef();
      (void)::moho::func_CAiNavigatorImplGetCurrentTargetPos_LuaFuncDef();
      (void)::moho::func_CAiNavigatorImplGetGoalPos_LuaFuncDef();
      (void)::moho::func_CAiNavigatorImplGetStatus_LuaFuncDef();
      (void)::moho::func_CAiNavigatorImplHasGoodPath_LuaFuncDef();
      (void)::moho::func_CAiNavigatorImplFollowingLeader_LuaFuncDef();
      (void)::moho::func_CAiNavigatorImplIgnoreFormation_LuaFuncDef();
      (void)::moho::func_CAiNavigatorImplIsIgnorningFormation_LuaFuncDef();
      (void)::moho::func_CAiNavigatorImplAtgoal_LuaFuncDef();
      (void)::moho::func_CAiNavigatorImplCanPathToGoal_LuaFuncDef();
    }
  };

  const CAiNavigatorImplLuaFuncDefBootstrap gCAiNavigatorImplLuaFuncDefBootstrap{};
} // namespace

namespace moho
{
  struct CAiNavigatorImplSerializer : scfa::SerSaveLoadHelper<CAiNavigatorImpl>
  {};
} // namespace moho

namespace
{
  moho::CAiNavigatorImplSerializer gCAiNavigatorImplSerializer;
} // namespace
