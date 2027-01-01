// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UserQueueReorder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/sim/UserLuaPrivate.h"
#include "scfa/core/diagnostics/BuildInfo.h"
#include "moho/ui/UiDisplayScale.h"
#include "moho/ui/UiRuntimeTypes.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/app/OnlineLauncher.h"
#include "moho/misc/StartupHelpers.h"

#include <algorithm>
#include <charconv>
#include <string_view>
#include <system_error>

namespace
{
  constexpr const char* kAddToSessionExtraSelectListHelpText = "Add unit to the session extra select list";
  constexpr const char* kClearSessionExtraSelectListHelpText = "Clear the session extra select list";
  constexpr const char* kCurrentTimeHelpText = "Get the current time in seconds, counting from 0 at application start. "
                                               "This is wall-clock time and is unaffected by gameplay.";
  constexpr const char* kEjectSessionClientHelpText =
    "EjectSessionClient(int clientIndex) -- eject another client from your session";
  constexpr const char* kExitGameHelpText = "ExitGame() - Quits the sim, but not the app";
  constexpr const char* kFormatTimeHelpText =
    "string FormatTime(seconds) - format a string displaying the time specified in seconds";
  constexpr const char* kGameTickUserHelpText =
    "Get the current game time in ticks. The game time is the simulation time, that stops when the game is paused.";
  constexpr const char* kGameTimeUserHelpText =
    "Get the current game time in seconds. The game time is the simulation time, that stops when the game is paused.";
  constexpr const char* kGetGameSpeedHelpText = "Return the current game speed";
  constexpr const char* kGetGameTimeHelpText =
    "string GetGameTime() - returns a formatted string displaying the time the game has been played";
  constexpr const char* kGetGameTimeSecondsUserHelpText = "float GetGameTimeSeconds() - returns game time in seconds";
  constexpr const char* kGetSimRateHelpText = "number GetSimRate()";
  constexpr const char* kGetSimTicksPerSecondHelpText = "int GetSimTicksPerSecond()";
  constexpr const char* kGetSystemTimeHelpText =
    "string GetSystemTime() - returns a formatted string displaying the System time";
  constexpr const char* kGetSystemTimeSecondsHelpText = "float GetSystemTimeSeconds() - returns System time in seconds";
  constexpr CommandSourceId kInvalidCommandSource = 0xFF;
  constexpr const char* kNoActiveSessionPeriodText = "There is no active session.";
  constexpr const char* kNoActiveSessionText = "No session in use";
  constexpr const char* kRandomUserHelpText = "Random([[min,] max])";
  constexpr const char* kRemoveFromSessionExtraSelectListHelpText = "Remove unit from the session extra select list";
  constexpr const char* kRestartSessionHelpText = "RestartSession() - Restart the current mission/skirmish/etc";
  constexpr const char* kSessionCanRestartHelpText = "Return true iff the active session can be restarted.";
  constexpr const char* kSessionEndGameHelpText =
    "End the current game session.  The session says active, we just disconnect from everyone else and freeze play.";
  constexpr const char* kSessionGetLocalCommandSourceHelpText =
    "Return the local command source.  Returns 0 if the local client can't issue commands.";
  constexpr const char* kSessionGetLocalCommandSourceNoActiveSessionText =
    "SessionGetLocalCommandSource(): there is no active session.";
  constexpr const char* kSessionGetScenarioInfoHelpText =
    "Return the table of scenario info that was originally passed to the sim on launch.";
  constexpr const char* kSessionGetScenarioInfoNoActiveSessionText = "there is no active session.";
  constexpr const char* kSessionIsActiveHelpText = "Return true iff there is a session currently running";
  constexpr const char* kSessionIsBeingRecordedHelpText = "Return true iff the active session is a being recorded.";
  constexpr const char* kSessionIsGameOverHelpText = "Return true iff the session has been won or lost yet.";
  constexpr const char* kSessionIsGameOverNoActiveSessionText = "SessionIsGameOver(): there is no active session.";
  constexpr const char* kSessionIsMultiplayerHelpText = "Return true iff the active session is a multiplayer session.";
  constexpr const char* kSessionIsObservingAllowedHelpText =
    "Return true iff observing is allowed in the active session.";
  constexpr const char* kSessionIsPausedHelpText = "Return true iff the session is paused.";
  constexpr const char* kSessionIsPausedNoActiveSessionText = "SessionIsPaused(): there is no active session.";
  constexpr const char* kSessionIsReplayUserHelpText = "Return true iff the active session is a replay session.";
  constexpr const char* kSessionRequestPauseHelpText = "Pause the world simulation.";
  constexpr const char* kSessionRequestPauseNoActiveSessionText = "SessionRequestPause(): there is no active session.";
  constexpr const char* kSessionResumeHelpText = "Resume the world simulation.";
  constexpr const char* kSessionResumeNoActiveSessionText = "SessionResume(): there is no active session.";
  constexpr const char* kSetGameSpeedHelpText = "Set the desired game speed";
  constexpr const char* kSyncPlayableRectHelpText = "SyncPlayableRect(region)";
  constexpr const char* kWorldIsLoadingHelpText = "bool = WorldIsLoading()";
  constexpr const char* kWorldIsPlayingHelpText = "bool = WorldIsPlaying()";
  constexpr const char* kWrongLuaStateText = "incorrect lua state.";
} // namespace

/**
 * Validates one client index argument and ejects the selected non-local
 * client from the active session.
 */
int moho::cfunc_EjectSessionClientL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kEjectSessionClientHelpText);

  auto* const simDriver = dynamic_cast<CSimDriver*>(WLD_GetDriver());
  if (simDriver == nullptr) {
    LuaPlus::LuaState::Error(state, kNoActiveSessionPeriodText);
  }

  IClientManager* const clientManager = simDriver->GetClientManager();
  if (clientManager == nullptr) {
    LuaPlus::LuaState::Error(state, kNoActiveSessionPeriodText);
  }

  LuaPlus::LuaStackObject clientIndexArg{};
  clientIndexArg.m_state = state;
  clientIndexArg.m_stackIndex = 1;
  if (lua_type(rawState, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&clientIndexArg, "integer");
  }

  const int clientIndex = static_cast<int>(lua_tonumber(rawState, 1));
  const int clientCount = static_cast<int>(clientManager->NumberOfClients());
  if (clientIndex < 1 || clientIndex > clientCount) {
    LuaPlus::LuaState::Error(state, "Client index %d is invalid, must be >= 1 and <= %d", clientIndex, clientCount);
  }

  IClient* const targetClient = clientManager->GetClient(clientIndex - 1);
  if (targetClient == nullptr) {
    LuaPlus::LuaState::Error(state, "Client index %d is invalid, must be >= 1 and <= %d", clientIndex, clientCount);
  }

  if (targetClient == clientManager->GetLocalClient()) {
    LuaPlus::LuaState::Error(state, "Cannot eject ourselves!");
  }

  targetClient->Eject();
  return 0;
}

/**
 * Unwraps Lua callback state and forwards to `cfunc_EjectSessionClientL`.
 */
int moho::cfunc_EjectSessionClient(
  lua_State* const luaContext
)
{
  return cfunc_EjectSessionClientL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `EjectSessionClient`.
 */
moho::CScrLuaInitForm* moho::func_EjectSessionClient_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "EjectSessionClient",
    &moho::cfunc_EjectSessionClient,
    nullptr,
    "<global>",
    kEjectSessionClientHelpText
  );
  return &binder;
}

/**
 * Returns whether the current world frame action is loading or preload.
 */
int moho::cfunc_WorldIsLoadingL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 0, kWorldIsLoadingHelpText);

  lua_pushboolean(state->m_state, WLD_IsLoading());
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps Lua callback state and forwards to `cfunc_WorldIsLoadingL`.
 */
int moho::cfunc_WorldIsLoading(
  lua_State* const luaContext
)
{
  return cfunc_WorldIsLoadingL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `WorldIsLoading`.
 */
moho::CScrLuaInitForm* moho::func_WorldIsLoading_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "WorldIsLoading",
    &moho::cfunc_WorldIsLoading,
    nullptr,
    "<global>",
    kWorldIsLoadingHelpText
  );
  return &binder;
}

/**
 * Returns whether the current world frame action is actively playing.
 */
int moho::cfunc_WorldIsPlayingL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 0, kWorldIsPlayingHelpText);

  lua_pushboolean(state->m_state, WLD_GetFrameAction() == EWldFrameAction::Playing);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps Lua callback state and forwards to `cfunc_WorldIsPlayingL`.
 */
int moho::cfunc_WorldIsPlaying(
  lua_State* const luaContext
)
{
  return cfunc_WorldIsPlayingL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `WorldIsPlaying`.
 */
moho::CScrLuaInitForm* moho::func_WorldIsPlaying_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "WorldIsPlaying",
    &moho::cfunc_WorldIsPlaying,
    nullptr,
    "<global>",
    kWorldIsPlayingHelpText
  );
  return &binder;
}

/**
 * Returns the current requested sim speed from the active client manager.
 */
int moho::cfunc_GetGameSpeedL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 0, kGetGameSpeedHelpText);

  ISTIDriver* const activeDriver = WLD_GetDriver();
  if (activeDriver == nullptr) {
    LuaPlus::LuaState::Error(state, kNoActiveSessionPeriodText);
  }

  CClientManagerImpl* const clientManager = activeDriver->GetClientManager();
  lua_pushnumber(state->m_state, static_cast<float>(clientManager->GetSimRateRequested()));
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps Lua callback state and forwards to `cfunc_GetGameSpeedL`.
 */
int moho::cfunc_GetGameSpeed(
  lua_State* const luaContext
)
{
  return cfunc_GetGameSpeedL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `GetGameSpeed`.
 */
moho::CScrLuaInitForm* moho::func_GetGameSpeed_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "GetGameSpeed", &moho::cfunc_GetGameSpeed, nullptr, "<global>", kGetGameSpeedHelpText
  );
  return &binder;
}

/**
 * Validates one requested speed and forwards it to the active client manager.
 */
int moho::cfunc_SetGameSpeedL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kSetGameSpeedHelpText);

  ISTIDriver* const activeDriver = WLD_GetDriver();
  if (activeDriver == nullptr) {
    LuaPlus::LuaState::Error(state, kNoActiveSessionPeriodText);
  }

  if (WLD_CanAdjustSimRate()) {
    CClientManagerImpl* const clientManager = activeDriver->GetClientManager();
    LuaPlus::LuaStackObject speedArg(state, 1);
    if (lua_type(state->m_state, 1) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&speedArg, "integer");
    }

    const int requestedSpeed = static_cast<int>(lua_tonumber(state->m_state, 1));
    clientManager->SetSimRate(requestedSpeed);
  }

  return 0;
}

/**
 * Unwraps Lua callback state and forwards to `cfunc_SetGameSpeedL`.
 */
int moho::cfunc_SetGameSpeed(
  lua_State* const luaContext
)
{
  return cfunc_SetGameSpeedL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SetGameSpeed`.
 */
moho::CScrLuaInitForm* moho::func_SetGameSpeed_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "SetGameSpeed", &moho::cfunc_SetGameSpeed, nullptr, "<global>", kSetGameSpeedHelpText
  );
  return &binder;
}

/**
 * Reads one user-unit Lua object and adds it to world-session extra selection.
 */
int moho::cfunc_AddToSessionExtraSelectListL(
  LuaPlus::LuaState* const state
)
{
  if (CWldSession* const session = WLD_GetActiveSession(); session != nullptr) {
    moho::SCR_ExpectExactArgs(state, 1, kAddToSessionExtraSelectListHelpText);

    LuaPlus::LuaObject unitObject(LuaPlus::LuaStackObject(state, 1));
    UserUnit* const userUnit = SCR_FromLua_UserUnit(unitObject, state);
    UserEntity* const userEntity = userUnit; // base conversion, not a reinterpretation
    session->AddToExtraSelectList(userEntity);
  }

  return 0;
}

/**
 * Unwraps Lua callback state and dispatches to
 * `cfunc_AddToSessionExtraSelectListL`.
 */
int moho::cfunc_AddToSessionExtraSelectList(
  lua_State* const luaContext
)
{
  return cfunc_AddToSessionExtraSelectListL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for
 * `AddToSessionExtraSelectList`.
 */
moho::CScrLuaInitForm* moho::func_AddToSessionExtraSelectList_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "AddToSessionExtraSelectList",
    &moho::cfunc_AddToSessionExtraSelectList,
    nullptr,
    "<global>",
    kAddToSessionExtraSelectListHelpText
  );
  return &binder;
}

/**
 * Reads one user-unit Lua object and removes it from world-session extra
 * selection.
 */
int moho::cfunc_RemoveFromSessionExtraSelectListL(
  LuaPlus::LuaState* const state
)
{
  if (CWldSession* const session = WLD_GetActiveSession(); session != nullptr) {
    moho::SCR_ExpectExactArgs(state, 1, kRemoveFromSessionExtraSelectListHelpText);

    LuaPlus::LuaObject unitObject(LuaPlus::LuaStackObject(state, 1));
    UserUnit* const userUnit = SCR_FromLua_UserUnit(unitObject, state);
    UserEntity* const userEntity = userUnit; // base conversion, not a reinterpretation
    session->RemoveFromExtraSelectList(userEntity);
  }

  return 0;
}

/**
 * Unwraps Lua callback state and dispatches to
 * `cfunc_RemoveFromSessionExtraSelectListL`.
 */
int moho::cfunc_RemoveFromSessionExtraSelectList(
  lua_State* const luaContext
)
{
  return cfunc_RemoveFromSessionExtraSelectListL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for
 * `RemoveFromSessionExtraSelectList`.
 */
moho::CScrLuaInitForm* moho::func_RemoveFromSessionExtraSelectList_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "RemoveFromSessionExtraSelectList",
    &moho::cfunc_RemoveFromSessionExtraSelectList,
    nullptr,
    "<global>",
    kRemoveFromSessionExtraSelectListHelpText
  );
  return &binder;
}

/**
 * Validates zero-argument call shape and clears the active session extra
 * selection set when a world session exists.
 */
int moho::cfunc_ClearSessionExtraSelectList(
  lua_State* const luaContext
)
{
  LuaPlus::LuaState* const state = LuaPlus::LuaState::CastState(luaContext);
  CWldSession* const activeSession = WLD_GetActiveSession();
  if (activeSession == nullptr) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 0, kClearSessionExtraSelectListHelpText);

  activeSession->ClearExtraSelectList();
  return 0;
}

/**
 * Publishes the global Lua binder definition for
 * `ClearSessionExtraSelectList`.
 */
moho::CScrLuaInitForm* moho::func_ClearSessionExtraSelectList_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "ClearSessionExtraSelectList",
    &moho::cfunc_ClearSessionExtraSelectList,
    nullptr,
    "<global>",
    kClearSessionExtraSelectListHelpText
  );
  return &binder;
}

/**
 * Unwraps Lua callback state and forwards to `cfunc_CurrentTimeL`.
 */
int moho::cfunc_CurrentTime(
  lua_State* const luaContext
)
{
  return cfunc_CurrentTimeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `CurrentTime`.
 */
moho::CScrLuaInitForm* moho::func_CurrentTime_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "CurrentTime", &moho::cfunc_CurrentTime, nullptr, "<global>", kCurrentTimeHelpText
  );
  return &binder;
}

/**
 * Validates zero-argument call shape and returns wall-clock elapsed seconds.
 */
int moho::cfunc_CurrentTimeL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kCurrentTimeHelpText);

  lua_pushnumber(rawState, scfa::time::GetSystemTimer().ElapsedSeconds());
  return 1;
}

/**
 * Unwraps Lua callback state and forwards to `cfunc_GameTimeL`.
 */
int moho::cfunc_GameTime(
  lua_State* const luaContext
)
{
  return cfunc_GameTimeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `GameTime`.
 */
moho::CScrLuaInitForm* moho::func_GameTime_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "GameTime", &moho::cfunc_GameTime, nullptr, "<global>", kGameTimeUserHelpText
  );
  return &binder;
}

/**
 * Returns current game time in seconds from the active world session.
 */
int moho::cfunc_GameTimeL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kGameTimeUserHelpText);

  const CWldSession* const session = WLD_GetActiveSession();
  if (!session) {
    LuaPlus::LuaState::Error(state, kNoActiveSessionText);
  }

  const float gameTimeSeconds = (static_cast<float>(session->mGameTick) + session->mTimeSinceLastTick) * 0.1f;
  lua_pushnumber(rawState, gameTimeSeconds);
  return 1;
}

/**
 * Unwraps Lua callback state and forwards to `cfunc_GameTickL`.
 */
int moho::cfunc_GameTick(
  lua_State* const luaContext
)
{
  return cfunc_GameTickL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `GameTick`.
 */
moho::CScrLuaInitForm* moho::func_GameTick_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "GameTick", &moho::cfunc_GameTick, nullptr, "<global>", kGameTickUserHelpText
  );
  return &binder;
}

/**
 * Returns current game time in ticks from the active world session.
 */
int moho::cfunc_GameTickL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kGameTickUserHelpText);

  const CWldSession* const session = WLD_GetActiveSession();
  if (!session) {
    LuaPlus::LuaState::Error(state, kNoActiveSessionText);
  }

  lua_pushnumber(rawState, static_cast<float>(session->mGameTick));
  return 1;
}

/**
 * Reads one rect table and synchronizes active-session playable bounds +
 * user-entity visibility against that rectangle.
 */
int moho::cfunc_SyncPlayableRectL(
  LuaPlus::LuaState* const state
)
{
  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr || state == nullptr || state->m_state == nullptr) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 1, kSyncPlayableRectHelpText);

  const LuaPlus::LuaObject rectObject(LuaPlus::LuaStackObject(state, 1));
  const scfa::Rect2i playableRect = SCR_FromLuaCopy<scfa::Rect2<int>>(rectObject);
  session->SyncPlayableRect(playableRect);
  return 0;
}

/**
 * Unwraps Lua callback state and forwards to `cfunc_SyncPlayableRectL`.
 */
int moho::cfunc_SyncPlayableRect(
  lua_State* const luaContext
)
{
  return cfunc_SyncPlayableRectL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SyncPlayableRect`.
 */
moho::CScrLuaInitForm* moho::func_SyncPlayableRect_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SyncPlayableRect",
    &moho::cfunc_SyncPlayableRect,
    nullptr,
    "<global>",
    kSyncPlayableRectHelpText
  );
  return &binder;
}

/**
 * Unwraps Lua callback state and forwards to `cfunc_RandomUserL`.
 */
int moho::cfunc_RandomUser(
  lua_State* const luaContext
)
{
  return cfunc_RandomUserL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the user-lane Lua binder definition for global `Random`.
 */
moho::CScrLuaInitForm* moho::func_RandomUser_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "Random", &moho::cfunc_RandomUser, nullptr, "<global>", kRandomUserHelpText
  );
  return &binder;
}

/**
 * Produces one random float or integer range sample from the process-wide
 * random stream for `Random([[min,] max])`.
 */
int moho::cfunc_RandomUserL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  const int argumentCount = lua_gettop(rawState);
  if (argumentCount > 2) {
    LuaPlus::LuaState::Error(
      state, "%s\n  accepts %d to %d arguments, but received %d", kRandomUserHelpText, 0, 2, argumentCount
    );
  }

  std::lock_guard<std::mutex> randomLock(math_GlobalRandomMutex);
  if (argumentCount == 0) {
    // `fild; jge; fadd 2^32; fmul`, the float 2^-32 (0x2F800000), stored to
    // float once.
    constexpr float kInvTwoTo32 = 0x1p-32f;
    const float value = fa::MulTwisterWord(kInvTwoTo32, math_GlobalRandomStream.twister.NextUInt32());
    lua_pushnumber(rawState, value);
    return 1;
  }

  if (argumentCount == 1) {
    const int maxValue = LuaPlus::LuaStackObject(state, 1).GetInteger();
    const std::uint32_t randomValue = math_GlobalRandomStream.twister.NextUInt32();
    const std::uint32_t scaledValue = static_cast<std::uint32_t>(
      (static_cast<std::uint64_t>(static_cast<std::uint32_t>(maxValue)) * static_cast<std::uint64_t>(randomValue)) >>
      32u
    );
    const int result = static_cast<int>(scaledValue + 1u);
    lua_pushnumber(rawState, static_cast<float>(result));
    return 1;
  }

  const int minValue = LuaPlus::LuaStackObject(state, 1).GetInteger();
  const int maxValue = LuaPlus::LuaStackObject(state, 2).GetInteger();
  const std::uint32_t randomValue = math_GlobalRandomStream.twister.NextUInt32();
  const std::uint32_t span = (static_cast<std::uint32_t>(maxValue) + 1u) - static_cast<std::uint32_t>(minValue);
  const std::uint32_t scaledOffset =
    static_cast<std::uint32_t>((static_cast<std::uint64_t>(span) * static_cast<std::uint64_t>(randomValue)) >> 32u);
  const int result = static_cast<int>(static_cast<std::uint32_t>(minValue) + scaledOffset);
  lua_pushnumber(rawState, static_cast<float>(result));
  return 1;
}

/**
 * Casts Lua callback state, validates zero args, and requests sim exit.
 */
int moho::cfunc_ExitGame(
  lua_State* const luaContext
)
{
  return cfunc_ExitGameL(LuaPlus::LuaState::CastState(luaContext));
}

/**
 * Validates zero args and requests world-frame action `Exit`.
 */
int moho::cfunc_ExitGameL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 0, kExitGameHelpText);

  if (WLD_GetFrameAction() != EWldFrameAction::Inactive) {
    WLD_SetFrameAction(EWldFrameAction::Exit);
  }

  return 0;
}

/**
 * Publishes the global Lua binder definition for `ExitGame`.
 */
moho::CScrLuaInitForm* moho::func_ExitGame_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "ExitGame", &moho::cfunc_ExitGame, nullptr, "<global>", kExitGameHelpText
  );
  return &binder;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_RestartSessionL`.
 */
int moho::cfunc_RestartSession(
  lua_State* const luaContext
)
{
  return cfunc_RestartSessionL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `RestartSession`.
 */
moho::CScrLuaInitForm* moho::func_RestartSession_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "RestartSession",
    &moho::cfunc_RestartSession,
    nullptr,
    "<global>",
    kRestartSessionHelpText
  );
  return &binder;
}

/**
 * Validates zero arguments and requests world-frame action `CreateSession`
 * when restart prerequisites are present.
 */
int moho::cfunc_RestartSessionL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 0, kRestartSessionHelpText);

  if (WLD_GetFrameAction() != EWldFrameAction::Inactive) {
    CWldSession* const session = WLD_GetActiveSession();
    if (session != nullptr && session->mLaunchInfo.get() != nullptr) {
      WLD_SetFrameAction(EWldFrameAction::CreateSession);
    }
  }

  return 0;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_GetSimTicksPerSecondL`.
 */
int moho::cfunc_GetSimTicksPerSecond(
  lua_State* const luaContext
)
{
  return cfunc_GetSimTicksPerSecondL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `GetSimTicksPerSecond`.
 */
moho::CScrLuaInitForm* moho::func_GetSimTicksPerSecond_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetSimTicksPerSecond",
    &moho::cfunc_GetSimTicksPerSecond,
    nullptr,
    "<global>",
    kGetSimTicksPerSecondHelpText
  );
  return &binder;
}

/**
 * Pushes fixed simulation ticks-per-second (10.0) as a Lua number.
 */
int moho::cfunc_GetSimTicksPerSecondL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kGetSimTicksPerSecondHelpText);

  lua_pushnumber(rawState, 10.0);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_SessionRequestPauseL`.
 */
int moho::cfunc_SessionRequestPause(
  lua_State* const luaContext
)
{
  return cfunc_SessionRequestPauseL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SessionRequestPause`.
 */
moho::CScrLuaInitForm* moho::func_SessionRequestPause_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SessionRequestPause",
    &moho::cfunc_SessionRequestPause,
    nullptr,
    "<global>",
    kSessionRequestPauseHelpText
  );
  return &binder;
}

/**
 * Requests world-session pause from Lua after validating active session.
 */
int moho::cfunc_SessionRequestPauseL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 0, kSessionRequestPauseHelpText);

  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr) {
    LuaPlus::LuaState::Error(state, kSessionRequestPauseNoActiveSessionText);
  }

  session->RequestPause();
  return 0;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_SessionResumeL`.
 */
int moho::cfunc_SessionResume(
  lua_State* const luaContext
)
{
  return cfunc_SessionResumeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SessionResume`.
 */
moho::CScrLuaInitForm* moho::func_SessionResume_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "SessionResume", &moho::cfunc_SessionResume, nullptr, "<global>", kSessionResumeHelpText
  );
  return &binder;
}

/**
 * Requests world-session resume from Lua after validating active session.
 */
int moho::cfunc_SessionResumeL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 0, kSessionResumeHelpText);

  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr) {
    LuaPlus::LuaState::Error(state, kSessionResumeNoActiveSessionText);
  }

  session->Resume();
  return 0;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_SessionIsPausedL`.
 */
int moho::cfunc_SessionIsPaused(
  lua_State* const luaContext
)
{
  return cfunc_SessionIsPausedL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SessionIsPaused`.
 */
moho::CScrLuaInitForm* moho::func_SessionIsPaused_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SessionIsPaused",
    &moho::cfunc_SessionIsPaused,
    nullptr,
    "<global>",
    kSessionIsPausedHelpText
  );
  return &binder;
}

/**
 * Pushes pause state from replay/requested/non-local session lanes.
 */
int moho::cfunc_SessionIsPausedL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr) {
    LuaPlus::LuaState::Error(state, kSessionIsPausedNoActiveSessionText);
  }

  lua_pushboolean(state->m_state, session->IsPausedOrPausing() ? 1 : 0);
  return 1;
}

/**
 * Pushes whether the active world-session game-over flag is set.
 */
int moho::cfunc_SessionIsGameOver(
  lua_State* const luaContext
)
{
  LuaPlus::LuaState* const state = LuaPlus::LuaState::CastState(luaContext);
  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr) {
    LuaPlus::LuaState::Error(state, kSessionIsGameOverNoActiveSessionText);
  }

  lua_pushboolean(state->m_state, session->IsGameOver != 0u ? 1 : 0);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `SessionIsGameOver`.
 */
moho::CScrLuaInitForm* moho::func_SessionIsGameOver_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SessionIsGameOver",
    &moho::cfunc_SessionIsGameOver,
    nullptr,
    "<global>",
    kSessionIsGameOverHelpText
  );
  return &binder;
}

/**
 * Unwraps Lua callback context and dispatches to
 * `cfunc_SessionGetLocalCommandSourceL`.
 */
int moho::cfunc_SessionGetLocalCommandSource(
  lua_State* const luaContext
)
{
  return cfunc_SessionGetLocalCommandSourceL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SessionGetLocalCommandSource`.
 */
moho::CScrLuaInitForm* moho::func_SessionGetLocalCommandSource_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SessionGetLocalCommandSource",
    &moho::cfunc_SessionGetLocalCommandSource,
    nullptr,
    "<global>",
    kSessionGetLocalCommandSourceHelpText
  );
  return &binder;
}

/**
 * Returns one-based local command-source id (`0` when unavailable).
 */
int moho::cfunc_SessionGetLocalCommandSourceL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kSessionGetLocalCommandSourceHelpText);

  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr) {
    LuaPlus::LuaState::Error(state, kSessionGetLocalCommandSourceNoActiveSessionText);
  }

  int localCommandSource = session->ourCmdSource;
  if (localCommandSource == static_cast<int>(kInvalidCommandSource)) {
    localCommandSource = 0;
  } else {
    ++localCommandSource;
  }

  lua_pushnumber(rawState, static_cast<float>(localCommandSource));
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_SessionIsReplayUserL`.
 */
int moho::cfunc_SessionIsReplayUser(
  lua_State* const luaContext
)
{
  return cfunc_SessionIsReplayUserL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SessionIsReplay`.
 */
moho::CScrLuaInitForm* moho::func_SessionIsReplayUser_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SessionIsReplay",
    &moho::cfunc_SessionIsReplayUser,
    nullptr,
    "<global>",
    kSessionIsReplayUserHelpText
  );
  return &binder;
}

/**
 * Pushes whether the active world-session is replay-backed.
 */
int moho::cfunc_SessionIsReplayUserL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kSessionIsReplayUserHelpText);

  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr) {
    LuaPlus::LuaState::Error(state, kSessionGetScenarioInfoNoActiveSessionText);
  }

  lua_pushboolean(rawState, session->IsReplay ? 1 : 0);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to
 * `cfunc_SessionIsBeingRecordedL`.
 */
int moho::cfunc_SessionIsBeingRecorded(
  lua_State* const luaContext
)
{
  return cfunc_SessionIsBeingRecordedL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SessionIsBeingRecorded`.
 */
moho::CScrLuaInitForm* moho::func_SessionIsBeingRecorded_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SessionIsBeingRecorded",
    &moho::cfunc_SessionIsBeingRecorded,
    nullptr,
    "<global>",
    kSessionIsBeingRecordedHelpText
  );
  return &binder;
}

/**
 * Pushes whether the active world-session is currently being recorded.
 */
int moho::cfunc_SessionIsBeingRecordedL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kSessionIsBeingRecordedHelpText);

  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr) {
    LuaPlus::LuaState::Error(state, kSessionGetScenarioInfoNoActiveSessionText);
  }

  lua_pushboolean(rawState, session->IsBeingRecorded ? 1 : 0);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_SessionIsMultiplayerL`.
 */
int moho::cfunc_SessionIsMultiplayer(
  lua_State* const luaContext
)
{
  return cfunc_SessionIsMultiplayerL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SessionIsMultiplayer`.
 */
moho::CScrLuaInitForm* moho::func_SessionIsMultiplayer_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SessionIsMultiplayer",
    &moho::cfunc_SessionIsMultiplayer,
    nullptr,
    "<global>",
    kSessionIsMultiplayerHelpText
  );
  return &binder;
}

/**
 * Pushes whether the active world-session is multiplayer.
 */
int moho::cfunc_SessionIsMultiplayerL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kSessionIsMultiplayerHelpText);

  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr) {
    LuaPlus::LuaState::Error(state, kSessionGetScenarioInfoNoActiveSessionText);
  }

  lua_pushboolean(rawState, session->IsMultiplayer ? 1 : 0);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to
 * `cfunc_SessionIsObservingAllowedL`.
 */
int moho::cfunc_SessionIsObservingAllowed(
  lua_State* const luaContext
)
{
  return cfunc_SessionIsObservingAllowedL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SessionIsObservingAllowed`.
 */
moho::CScrLuaInitForm* moho::func_SessionIsObservingAllowed_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SessionIsObservingAllowed",
    &moho::cfunc_SessionIsObservingAllowed,
    nullptr,
    "<global>",
    kSessionIsObservingAllowedHelpText
  );
  return &binder;
}

/**
 * Pushes whether observing is enabled for the active world-session.
 */
int moho::cfunc_SessionIsObservingAllowedL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kSessionIsObservingAllowedHelpText);

  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr) {
    LuaPlus::LuaState::Error(state, kSessionGetScenarioInfoNoActiveSessionText);
  }

  lua_pushboolean(rawState, session->IsObservingAllowed ? 1 : 0);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_SessionCanRestartL`.
 */
int moho::cfunc_SessionCanRestart(
  lua_State* const luaContext
)
{
  return cfunc_SessionCanRestartL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SessionCanRestart`.
 */
moho::CScrLuaInitForm* moho::func_SessionCanRestart_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SessionCanRestart",
    &moho::cfunc_SessionCanRestart,
    nullptr,
    "<global>",
    kSessionCanRestartHelpText
  );
  return &binder;
}

/**
 * Pushes whether restart launch metadata exists for the active session.
 */
int moho::cfunc_SessionCanRestartL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kSessionCanRestartHelpText);

  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr) {
    LuaPlus::LuaState::Error(state, kSessionGetScenarioInfoNoActiveSessionText);
  }

  lua_pushboolean(rawState, session->mLaunchInfo.get() != nullptr ? 1 : 0);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_SessionIsActiveL`.
 */
int moho::cfunc_SessionIsActive(
  lua_State* const luaContext
)
{
  return cfunc_SessionIsActiveL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SessionIsActive`.
 */
moho::CScrLuaInitForm* moho::func_SessionIsActive_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SessionIsActive",
    &moho::cfunc_SessionIsActive,
    nullptr,
    "<global>",
    kSessionIsActiveHelpText
  );
  return &binder;
}

/**
 * Pushes whether any world-session is currently active.
 */
int moho::cfunc_SessionIsActiveL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kSessionIsActiveHelpText);

  lua_pushboolean(rawState, WLD_GetActiveSession() != nullptr ? 1 : 0);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to
 * `cfunc_SessionGetScenarioInfoL`.
 */
int moho::cfunc_SessionGetScenarioInfo(
  lua_State* const luaContext
)
{
  return cfunc_SessionGetScenarioInfoL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SessionGetScenarioInfo`.
 */
moho::CScrLuaInitForm* moho::func_SessionGetScenarioInfo_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SessionGetScenarioInfo",
    &moho::cfunc_SessionGetScenarioInfo,
    nullptr,
    "<global>",
    kSessionGetScenarioInfoHelpText
  );
  return &binder;
}

/**
 * Validates user-lua state ownership and pushes the active session
 * `ScenarioInfo` table.
 */
int moho::cfunc_SessionGetScenarioInfoL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 0, kSessionGetScenarioInfoHelpText);

  CWldSession* const session = WLD_GetActiveSession();
  if (!session) {
    LuaPlus::LuaState::Error(state, kSessionGetScenarioInfoNoActiveSessionText);
  }

  if (state->m_rootState != session->mState) {
    LuaPlus::LuaState::Error(state, kWrongLuaStateText);
  }

  const LuaPlus::LuaObject scenarioInfo = session->GetScenarioInfo();
  scenarioInfo.PushStack(state);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_SessionEndGameL`.
 */
int moho::cfunc_SessionEndGame(
  lua_State* const luaContext
)
{
  return cfunc_SessionEndGameL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SessionEndGame`.
 */
moho::CScrLuaInitForm* moho::func_SessionEndGame_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SessionEndGame",
    &moho::cfunc_SessionEndGame,
    nullptr,
    "<global>",
    kSessionEndGameHelpText
  );
  return &binder;
}

/**
 * Validates zero args, then disconnects every client from the active sim driver. The world session is deliberately left
 * alive - the help text spells this out: play freezes, it is not torn down.
 */
int moho::cfunc_SessionEndGameL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 0, kSessionEndGameHelpText);

  ISTIDriver* const driver = WLD_GetDriver();
  if (driver == nullptr) {
    LuaPlus::LuaState::Error(state, kSessionGetScenarioInfoNoActiveSessionText);
    return 0;
  }

  driver->DisconnectClients();
  return 0;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_GetGameTimeL`.
 */
int moho::cfunc_GetGameTime(
  lua_State* const luaContext
)
{
  return cfunc_GetGameTimeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `GetGameTime`.
 */
moho::CScrLuaInitForm* moho::func_GetGameTime_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "GetGameTime", &moho::cfunc_GetGameTime, nullptr, "<global>", kGetGameTimeHelpText
  );
  return &binder;
}

/**
 * Formats active-session simulation time as `HH:MM:SS` and returns one Lua
 * string result.
 */
int moho::cfunc_GetGameTimeL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kGetGameTimeHelpText);

  CWldSession* session = WLD_GetActiveSession();
  if (!session) {
    LuaPlus::LuaState::Error(state, kNoSessionStartedText);
    session = WLD_GetActiveSession();
    if (!session) {
      LuaPlus::LuaState::Error(state, kNoActiveSessionText);
    }
  }

  const int wholeSeconds =
    static_cast<int>((static_cast<float>(session->mGameTick) + session->mTimeSinceLastTick) * 0.1f);
  const auto signedSeconds = static_cast<long long>(wholeSeconds);
  const bool isNegative = signedSeconds < 0;
  const unsigned long long absoluteSeconds = isNegative ? static_cast<unsigned long long>(-(signedSeconds + 1)) + 1ULL
                                                        : static_cast<unsigned long long>(signedSeconds);
  const int hours = static_cast<int>((absoluteSeconds / 3600ULL) % 24ULL);
  const int minutes = static_cast<int>((absoluteSeconds / 60ULL) % 60ULL);
  const int seconds = static_cast<int>(absoluteSeconds % 60ULL);

  char formatted[16]{};
  std::snprintf(
    formatted, sizeof(formatted), isNegative ? "-%02d:%02d:%02d" : "%02d:%02d:%02d", hours, minutes, seconds
  );

  lua_pushstring(rawState, formatted);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_GetGameTimeSecondsUserL`.
 */
int moho::cfunc_GetGameTimeSecondsUser(
  lua_State* const luaContext
)
{
  return cfunc_GetGameTimeSecondsUserL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `GetGameTimeSeconds`.
 */
moho::CScrLuaInitForm* moho::func_GetGameTimeSecondsUser_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetGameTimeSeconds",
    &moho::cfunc_GetGameTimeSecondsUser,
    nullptr,
    "<global>",
    kGetGameTimeSecondsUserHelpText
  );
  return &binder;
}

/**
 * Pushes active-session elapsed game time in seconds as a Lua number.
 */
int moho::cfunc_GetGameTimeSecondsUserL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kGetGameTimeSecondsUserHelpText);

  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr) {
    LuaPlus::LuaState::Error(state, kNoActiveSessionText);
  }

  const float gameTimeSeconds = (static_cast<float>(session->mGameTick) + session->mTimeSinceLastTick) * 0.1f;
  lua_pushnumber(rawState, gameTimeSeconds);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_GetSystemTimeL`.
 */
int moho::cfunc_GetSystemTime(
  lua_State* const luaContext
)
{
  return cfunc_GetSystemTimeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `GetSystemTime`.
 */
moho::CScrLuaInitForm* moho::func_GetSystemTime_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "GetSystemTime", &moho::cfunc_GetSystemTime, nullptr, "<global>", kGetSystemTimeHelpText
  );
  return &binder;
}

/**
 * Formats process-system elapsed seconds as `HH:MM:SS` and returns one Lua
 * string result.
 */
int moho::cfunc_GetSystemTimeL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kGetSystemTimeHelpText);

  const auto totalSeconds = static_cast<long long>(scfa::time::GetSystemTimer().ElapsedSeconds());
  const bool isNegative = totalSeconds < 0;
  const unsigned long long absoluteSeconds = isNegative ? static_cast<unsigned long long>(-(totalSeconds + 1)) + 1ULL
                                                        : static_cast<unsigned long long>(totalSeconds);
  const int hours = static_cast<int>((absoluteSeconds / 3600ULL) % 24ULL);
  const int minutes = static_cast<int>((absoluteSeconds / 60ULL) % 60ULL);
  const int seconds = static_cast<int>(absoluteSeconds % 60ULL);

  char formatted[16]{};
  std::snprintf(
    formatted, sizeof(formatted), isNegative ? "-%02d:%02d:%02d" : "%02d:%02d:%02d", hours, minutes, seconds
  );

  lua_pushstring(rawState, formatted);
  return 1;
}

/**
 * Normalizes Lua callback entry calling convention and forwards to
 * `cfunc_GetSystemTimeSecondsL`.
 */
static int cfunc_GetSystemTimeSecondsDispatch(
  lua_State* const luaContext
)
{
  return moho::cfunc_GetSystemTimeSecondsL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_GetSystemTimeSecondsL`.
 */
int moho::cfunc_GetSystemTimeSeconds(
  lua_State* const luaContext
)
{
  return cfunc_GetSystemTimeSecondsDispatch(luaContext);
}

/**
 * Publishes the global Lua binder definition for `GetSystemTimeSeconds`.
 */
moho::CScrLuaInitForm* moho::func_GetSystemTimeSeconds_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetSystemTimeSeconds",
    &moho::cfunc_GetSystemTimeSeconds,
    nullptr,
    "<global>",
    kGetSystemTimeSecondsHelpText
  );
  return &binder;
}

/**
 * Pushes process-system elapsed time in seconds as a Lua number.
 */
int moho::cfunc_GetSystemTimeSecondsL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kGetSystemTimeSecondsHelpText);

  lua_pushnumber(rawState, scfa::time::GetSystemTimer().ElapsedSeconds());
  return 1;
}

/**
 * Validates one numeric seconds argument and returns a formatted `HH:MM:SS`
 * text value for Lua scripts.
 */
int moho::cfunc_FormatTimeL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kFormatTimeHelpText);

  if (!WLD_GetActiveSession()) {
    LuaPlus::LuaState::Error(state, kNoSessionStartedText);
  }

  LuaPlus::LuaStackObject secondsArg(state, 1);
  if (lua_type(rawState, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&secondsArg, "number");
  }

  const auto totalSeconds = static_cast<long long>(lua_tonumber(rawState, 1));
  const bool isNegative = totalSeconds < 0;
  const unsigned long long absoluteSeconds = isNegative ? static_cast<unsigned long long>(-(totalSeconds + 1)) + 1ULL
                                                        : static_cast<unsigned long long>(totalSeconds);
  const int hours = static_cast<int>((absoluteSeconds / 3600ULL) % 24ULL);
  const int minutes = static_cast<int>((absoluteSeconds / 60ULL) % 60ULL);
  const int seconds = static_cast<int>(absoluteSeconds % 60ULL);

  char formatted[16]{};
  std::snprintf(
    formatted, sizeof(formatted), isNegative ? "-%02d:%02d:%02d" : "%02d:%02d:%02d", hours, minutes, seconds
  );

  lua_pushstring(rawState, formatted);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_FormatTimeL`.
 */
int moho::cfunc_FormatTime(
  lua_State* const luaContext
)
{
  return cfunc_FormatTimeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `FormatTime`.
 */
moho::CScrLuaInitForm* moho::func_FormatTime_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "FormatTime", &moho::cfunc_FormatTime, nullptr, "<global>", kFormatTimeHelpText
  );
  return &binder;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_GetSimRateL`.
 */
int moho::cfunc_GetSimRate(
  lua_State* const luaContext
)
{
  return cfunc_GetSimRateL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `GetSimRate`.
 */
moho::CScrLuaInitForm* moho::func_GetSimRate_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "GetSimRate", &moho::cfunc_GetSimRate, nullptr, "<global>", kGetSimRateHelpText
  );
  return &binder;
}

/**
 * Pushes the current client-manager simulation rate as a Lua number.
 */
int moho::cfunc_GetSimRateL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 0, kGetSimRateHelpText);

  if (!WLD_GetActiveSession()) {
    LuaPlus::LuaState::Error(state, kNoSessionStartedText);
  }

  ISTIDriver* const activeDriver = WLD_GetDriver();
  CClientManagerImpl* const clientManager = activeDriver->GetClientManager();
  lua_pushnumber(rawState, static_cast<float>(clientManager->GetSimRate()));
  return 1;
}
/**
 * Added in our engine implementation (replay timeline): the viewer's bar,
 * `/lua/ui/game/replay_timeline.lua`.
 */
namespace
{
  template <int (*Body)(lua_State*)>
  int ReplayTimelineBinding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    return state != nullptr && state->m_state != nullptr ? Body(state->m_state) : 0;
  }

  int ReplayTotalTicksBody(
    lua_State* const rawState
  )
  {
    lua_pushnumber(rawState, static_cast<lua_Number>(moho::REPLAY_TotalTicks()));
    return 1;
  }

  int ReplayKeyframeTicksBody(
    lua_State* const rawState
  )
  {
    const std::vector<std::int32_t> ticks = moho::REPLAY_KeyframeTicks();
    lua_newtable(rawState);
    int index = 1;
    for (const std::int32_t tick : ticks) {
      lua_pushnumber(rawState, static_cast<lua_Number>(index));
      lua_pushnumber(rawState, static_cast<lua_Number>(tick));
      lua_rawset(rawState, -3);
      ++index;
    }
    return 1;
  }

  int ReplayMomentLinesBody(
    lua_State* const rawState
  )
  {
    const std::vector<std::string>& lines = moho::REPLAY_MomentLines();
    const std::size_t from =
      lua_isnumber(rawState, 1) ? static_cast<std::size_t>(std::max<lua_Number>(1, lua_tonumber(rawState, 1))) : 1u;
    lua_newtable(rawState);
    int index = 1;
    for (std::size_t i = from - 1u; i < lines.size(); ++i) {
      lua_pushnumber(rawState, static_cast<lua_Number>(index));
      lua_pushstring(rawState, lines[i].c_str());
      lua_rawset(rawState, -3);
      ++index;
    }
    lua_pushboolean(rawState, moho::REPLAY_MomentsComing() ? 1 : 0);
    return 2;
  }

  int ReplaySeekBody(
    lua_State* const rawState
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session != nullptr && lua_isnumber(rawState, 1)) {
      moho::REPLAY_SeekTo(*session, static_cast<std::int32_t>(lua_tonumber(rawState, 1)));
    }
    return 0;
  }

  int ReplaySeekKindBody(
    lua_State* const rawState
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr || !lua_isnumber(rawState, 1)) {
      lua_pushnil(rawState);
      return 1;
    }
    switch (moho::REPLAY_SeekKind(*session, static_cast<std::int32_t>(lua_tonumber(rawState, 1)))) {
    case moho::EReplaySeekKind::LoadKeyframe:
      lua_pushstring(rawState, "load");
      break;
    case moho::EReplaySeekKind::PlayForward:
      lua_pushstring(rawState, "play");
      break;
    default:
      lua_pushnil(rawState);
      break;
    }
    return 1;
  }

  int ReplayCancelSeekBody(
    lua_State* const
  )
  {
    moho::REPLAY_CancelSeek();
    return 0;
  }

  int ReplaySeekProgressBody(
    lua_State* const rawState
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr || !moho::REPLAY_IsSeeking()) {
      lua_pushnil(rawState);
      return 1;
    }
    const moho::SReplaySeekProgress progress = moho::REPLAY_SeekProgress(*session);
    lua_newtable(rawState);
    lua_pushstring(rawState, "targetTick");
    lua_pushnumber(rawState, static_cast<lua_Number>(progress.targetTick));
    lua_rawset(rawState, -3);
    lua_pushstring(rawState, "currentTick");
    lua_pushnumber(rawState, static_cast<lua_Number>(progress.currentTick));
    lua_rawset(rawState, -3);
    lua_pushstring(rawState, "progress");
    lua_pushnumber(rawState, static_cast<lua_Number>(progress.progress));
    lua_rawset(rawState, -3);
    lua_pushstring(rawState, "restarting");
    lua_pushboolean(rawState, progress.restarting ? 1 : 0);
    lua_rawset(rawState, -3);
    return 1;
  }

  /**
   * Added in our engine implementation (issue #327): `GetEngineInfo()` - which engine runs the UI. Name is always
   * "faf-re".
   */
  int GetEngineInfoBody(
    lua_State* const rawState
  )
  {
    lua_newtable(rawState);
    lua_pushstring(rawState, "Name");
    lua_pushstring(rawState, "faf-re");
    lua_rawset(rawState, -3);
    lua_pushstring(rawState, "Version");
    lua_pushstring(rawState, scfa::diag::BuildVersion());
    lua_rawset(rawState, -3);
    lua_pushstring(rawState, "Commit");
    lua_pushstring(rawState, scfa::diag::BuildCommitShort());
    lua_rawset(rawState, -3);
    // The FAF game versions this build's replay parity checks play ({3835, 3840}), and the range of
    // versions whose engine patches it carries: the launcher compares FAF's running version with them.
    lua_pushstring(rawState, "TestedGameVersions");
    lua_newtable(rawState);
    {
      int index = 1;
      const std::string_view list = scfa::diag::BuildTestedGameVersions();
      for (std::size_t at = 0; at < list.size();) {
        const std::size_t end = std::min(list.find(',', at), list.size());
        int version = 0;
        const auto [next, error] = std::from_chars(list.data() + at, list.data() + end, version);
        if (error == std::errc{} && next == list.data() + end) {
          lua_pushnumber(rawState, static_cast<lua_Number>(version));
          lua_rawseti(rawState, -2, index++);
        }
        at = end + 1;
      }
    }
    lua_rawset(rawState, -3);
    lua_pushstring(rawState, "OldestGameVersion");
    lua_pushnumber(rawState, static_cast<lua_Number>(moho::kFafGameVersionOldestSupported));
    lua_rawset(rawState, -3);
    lua_pushstring(rawState, "LatestGameVersion");
    lua_pushnumber(rawState, static_cast<lua_Number>(moho::kFafGameVersionLatest));
    lua_rawset(rawState, -3);
    lua_pushstring(rawState, "CanReturnToLauncher");
    lua_pushboolean(rawState, moho::ONLINE_CanReturnToLauncher() ? 1 : 0);
    lua_rawset(rawState, -3);
    lua_pushstring(rawState, "FafClientStart");
    lua_pushboolean(rawState, moho::CFG_FafClientStart() ? 1 : 0);
    lua_rawset(rawState, -3);
    return 1;
  }

  /**
   * Added in our engine implementation (UI scaling and DPI): `GetDisplayScale()` - the system's scale of the display
   * the game window is on (1.5 at Windows' 150 %).
   */
  int GetDisplayScaleBody(
    lua_State* const rawState
  )
  {
    lua_pushnumber(rawState, static_cast<lua_Number>(moho::UI_GetDisplayScale()));
    return 1;
  }

  /**
   * Added in our engine implementation (`ui_ReclaimPropZoom`): `GetReclaimZoomThreshold()` - the camera zoom
   * threshold below which props (trees, rocks, wrecks) can be picked for reclaim.
   */
  int GetReclaimZoomThresholdBody(
    lua_State* const rawState
  )
  {
    lua_pushnumber(rawState, static_cast<lua_Number>(moho::ui_ReclaimPropZoom));
    return 1;
  }

  void RegisterReplayTimelineBindings()
  {
    static CScrLuaBinder displayScale(
      moho::SCR_UserLuaInitSet(),
      "GetDisplayScale",
      &ReplayTimelineBinding<&GetDisplayScaleBody>,
      nullptr,
      "<global>",
      "number GetDisplayScale() - the system's scale of the display the game window is on: 1.0 at 100 %, 1.5 at "
      "150 %. Absent on the original executable."
    );
    static CScrLuaBinder interfaceSize(
      moho::SCR_UserLuaInitSet(),
      "ScfaUi_InterfaceSize",
      &ReplayTimelineBinding<&moho::UI_InterfaceSizeForLua>,
      nullptr,
      "<global>",
      "number|nil ScfaUi_InterfaceSize([pixels]) - a unit of the interface is so many pixels of the picture from here "
      "on, 1 by default: root frames, layouts, events and the world view's functions count in units. Nil where Lua "
      "enlarges the interface itself (ui_EngineUnits 0). Absent on the original executable."
    );
    static CScrLuaBinder reclaimZoomThreshold(
      moho::SCR_UserLuaInitSet(),
      "GetReclaimZoomThreshold",
      &ReplayTimelineBinding<&GetReclaimZoomThresholdBody>,
      nullptr,
      "<global>",
      "number GetReclaimZoomThreshold() - Camera zoom threshold below which props (trees, rocks, wrecks) can be "
      "picked for reclaim. Absent on the original executable."
    );
    static CScrLuaBinder engineInfo(
      moho::SCR_UserLuaInitSet(),
      "GetEngineInfo",
      &ReplayTimelineBinding<&GetEngineInfoBody>,
      nullptr,
      "<global>",
      "table GetEngineInfo() - the engine running the UI: Name 'faf-re', Version (release or nightly tag), Commit, "
      "TestedGameVersions (the FAF game versions its replay checks play), OldestGameVersion and LatestGameVersion "
      "(the FAF game versions whose engine patches it carries), CanReturnToLauncher (active launcher match), "
      "FafClientStart (FAF's client started this game or "
      "replay). Absent on the original executable."
    );
    static CScrLuaBinder total(
      moho::SCR_UserLuaInitSet(),
      "GetReplayTotalTicks",
      &ReplayTimelineBinding<&ReplayTotalTicksBody>,
      nullptr,
      "<global>",
      "int GetReplayTotalTicks() - the replay's length in ticks; 0 when not known."
    );
    static CScrLuaBinder keyframes(
      moho::SCR_UserLuaInitSet(),
      "GetReplayKeyframeTicks",
      &ReplayTimelineBinding<&ReplayKeyframeTicksBody>,
      nullptr,
      "<global>",
      "table GetReplayKeyframeTicks() - the ticks with a keyframe to move back to, in order."
    );
    static CScrLuaBinder momentLines(
      moho::SCR_UserLuaInitSet(),
      "GetReplayMomentLines",
      &ReplayTimelineBinding<&ReplayMomentLinesBody>,
      nullptr,
      "<global>",
      "table, bool GetReplayMomentLines(from) - the replay's key moments found ahead of the viewer, as lines of text, "
      "from line `from` (1 if not given) on, empty when nothing prepares the replay ahead; and whether more can come "
      "(the hidden process still runs). Absent on the original executable."
    );
    static CScrLuaBinder seek(
      moho::SCR_UserLuaInitSet(),
      "ReplaySeek",
      &ReplayTimelineBinding<&ReplaySeekBody>,
      nullptr,
      "<global>",
      "ReplaySeek(tick) - moves the replay to a tick, either way, keeping the view."
    );
    static CScrLuaBinder seekKind(
      moho::SCR_UserLuaInitSet(),
      "ReplaySeekKind",
      &ReplayTimelineBinding<&ReplaySeekKindBody>,
      nullptr,
      "<global>",
      "string ReplaySeekKind(tick) - what ReplaySeek(tick) would do now: 'load' a keyframe or 'play' forward; nil when "
      "nothing or not known yet."
    );
    static CScrLuaBinder cancel(
      moho::SCR_UserLuaInitSet(),
      "ReplayCancelSeek",
      &ReplayTimelineBinding<&ReplayCancelSeekBody>,
      nullptr,
      "<global>",
      "ReplayCancelSeek() - stops a seek where it is."
    );
    static CScrLuaBinder progress(
      moho::SCR_UserLuaInitSet(),
      "ReplaySeekProgress",
      &ReplayTimelineBinding<&ReplaySeekProgressBody>,
      nullptr,
      "<global>",
      "table ReplaySeekProgress() - targetTick, currentTick, progress, restarting; nil when not seeking."
    );
  }
} // namespace

namespace
{
  /**
   * Added in our engine implementation (dedicated-server plan WPL.4): drives
   * this file's Lua binder definitions, the calls Sim.cpp's
   * SimLuaFuncDefBootstrap made for them, in the same order (see that object for
   * why a bootstrap is needed).
   */
  struct UserLuaFuncDefBootstrap
  {
    UserLuaFuncDefBootstrap()
    {
      RegisterReplayTimelineBindings();
      (void)::moho::func_ParseEntityCategoryUser_LuaFuncDef();
      (void)::moho::func_GetUnitCommandFromCommandCap_LuaFuncDef();
      (void)::moho::func_EjectSessionClient_LuaFuncDef();
      (void)::moho::func_WorldIsLoading_LuaFuncDef();
      (void)::moho::func_WorldIsPlaying_LuaFuncDef();
      (void)::moho::func_GetGameSpeed_LuaFuncDef();
      (void)::moho::func_SetGameSpeed_LuaFuncDef();
      (void)::moho::func_AddToSessionExtraSelectList_LuaFuncDef();
      (void)::moho::func_RemoveFromSessionExtraSelectList_LuaFuncDef();
      (void)::moho::func_ClearSessionExtraSelectList_LuaFuncDef();
      (void)::moho::func_CurrentTime_LuaFuncDef();
      (void)::moho::func_GameTime_LuaFuncDef();
      (void)::moho::func_GameTick_LuaFuncDef();
      (void)::moho::func_IsAllyUser_LuaFuncDef();
      (void)::moho::func_IsEnemyUser_LuaFuncDef();
      (void)::moho::func_IsNeutral_LuaFuncDef();
      (void)::moho::func_SyncPlayableRect_LuaFuncDef();
      (void)::moho::func_RandomUser_LuaFuncDef();
      (void)::moho::func_EntityCategoryContainsUser_LuaFuncDef();
      (void)::moho::func_EntityCategoryFilterDownUser_LuaFuncDef();
      (void)::moho::func_EntityCategoryFilterOut_LuaFuncDef();
      (void)::moho::func_ExecLuaInSim_LuaFuncDef();
      (void)::moho::func_SimCallback_LuaFuncDef();
      (void)::moho::func_SetAutoMode_LuaFuncDef();
      (void)::moho::func_SetAutoSurfaceMode_LuaFuncDef();
      (void)::moho::func_ToggleScriptBit_LuaFuncDef();
      (void)::moho::func_SetPaused_LuaFuncDef();
      (void)::moho::func_GetAttachedUnitsList_LuaFuncDef();
      (void)::moho::func_ValidateUnitsList_LuaFuncDef();
      (void)::moho::func_GetAssistingUnitsList_LuaFuncDef();
      (void)::moho::func_GetArmyAvatars_LuaFuncDef();
      (void)::moho::func_GetIdleEngineers_LuaFuncDef();
      (void)::moho::func_GetIdleFactories_LuaFuncDef();
      (void)::moho::func_GetSelectedUnits_LuaFuncDef();
      (void)::moho::func_GetValidAttackingUnits_LuaFuncDef();
      (void)::moho::func_SelectUnits_LuaFuncDef();
      (void)::moho::func_SelectCargoUnits_LuaFuncDef();
      (void)::moho::func_AddSelectUnits_LuaFuncDef();
      (void)::moho::func_EngineStartSplashScreens_LuaFuncDef();
      (void)::moho::func_EngineStartFrontEndUI_LuaFuncDef();
      (void)::moho::func_ExitApplication_LuaFuncDef();
      (void)::moho::func_ExitGame_LuaFuncDef();
      (void)::moho::func_RestartSession_LuaFuncDef();
      (void)::moho::func_GetFrame_LuaFuncDef();
      (void)::moho::func_ClearFrame_LuaFuncDef();
      (void)::moho::func_GetNumRootFrames_LuaFuncDef();
      (void)::moho::func_GetEconomyTotals_LuaFuncDef();
      (void)::moho::func_GetResourceSharing_LuaFuncDef();
      (void)::moho::func_GetCurrentUIState_LuaFuncDef();
      (void)::moho::func_GetSimTicksPerSecond_LuaFuncDef();
      (void)::moho::func_SessionRequestPause_LuaFuncDef();
      (void)::moho::func_SessionResume_LuaFuncDef();
      (void)::moho::func_SessionIsPaused_LuaFuncDef();
      (void)::moho::func_SessionIsGameOver_LuaFuncDef();
      (void)::moho::func_SessionGetLocalCommandSource_LuaFuncDef();
      (void)::moho::func_SessionIsReplayUser_LuaFuncDef();
      (void)::moho::func_SessionIsBeingRecorded_LuaFuncDef();
      (void)::moho::func_SessionIsMultiplayer_LuaFuncDef();
      (void)::moho::func_SessionIsObservingAllowed_LuaFuncDef();
      (void)::moho::func_SessionCanRestart_LuaFuncDef();
      (void)::moho::func_SessionIsActive_LuaFuncDef();
      (void)::moho::func_SessionGetScenarioInfo_LuaFuncDef();
      (void)::moho::func_SessionEndGame_LuaFuncDef();
      (void)::moho::func_GetMouseWorldPosUser_LuaFuncDef();
      (void)::moho::func_GetMouseScreenPos_LuaFuncDef();
      (void)::moho::func_CopyToClipboard_LuaFuncDef();
      (void)::moho::func_GetTimeForProfileUser_LuaFuncDef();
      (void)::moho::func_GetDepositsAroundPointUser_LuaFuncDef();
      (void)::moho::func_GetHighlightCommand_LuaFuncDef();
      (void)::moho::func_SetFocusArmyUser_LuaFuncDef();
      (void)::moho::func_SetInvertMidMouseButton_LuaFuncDef();
      (void)::moho::func_GetFocusArmyUser_LuaFuncDef();
      (void)::moho::func_IsObserver_LuaFuncDef();
      (void)::moho::func_GetGameTime_LuaFuncDef();
      (void)::moho::func_GetGameTimeSecondsUser_LuaFuncDef();
      (void)::moho::func_GetSystemTime_LuaFuncDef();
      (void)::moho::func_GetSystemTimeSeconds_LuaFuncDef();
      (void)::moho::func_FormatTime_LuaFuncDef();
      (void)::moho::func_GetSimRate_LuaFuncDef();
      (void)::moho::func_GetArmiesTable_LuaFuncDef();
      (void)::moho::func_GetArmyScore_LuaFuncDef();
      (void)::moho::func_DeleteCommand_LuaFuncDef();
      (void)::moho::func_QueueTakeFirst_LuaFuncDef();
      (void)::moho::func_QueueMoveCommand_LuaFuncDef();
      (void)::moho::func_GetSpecialFiles_LuaFuncDef();
      (void)::moho::func_GetSpecialFilePath_LuaFuncDef();
      (void)::moho::func_GetSpecialFolder_LuaFuncDef();
      (void)::moho::func_RemoveSpecialFile_LuaFuncDef();
      (void)::moho::func_GetSpecialFileInfo_LuaFuncDef();
      (void)::moho::func_RemoveProfileDirectories_LuaFuncDef();
      (void)::moho::func_CopyCurrentReplay_LuaFuncDef();
      (void)::moho::func_SetOverlayFilters_LuaFuncDef();
      (void)::moho::func_GenerateBuildTemplateFromSelection_LuaFuncDef();
      (void)::moho::func_ClearBuildTemplates_LuaFuncDef();
      (void)::moho::func_RenderOverlayMilitary_LuaFuncDef();
      (void)::moho::func_RenderOverlayIntel_LuaFuncDef();
      (void)::moho::func_RenderOverlayEconomy_LuaFuncDef();
      (void)::moho::func_TeamColorMode_LuaFuncDef();
      (void)::moho::func_GetUnitByIdUser_LuaFuncDef();
      (void)::moho::func_CreateUnitAtMouse_LuaFuncDef();
      (void)::moho::func_AudioSetLanguageUser_LuaFuncDef();
      (void)::moho::func_HasLocalizedVOUser_LuaFuncDef();
    }
  };

  const UserLuaFuncDefBootstrap gUserLuaFuncDefBootstrap{};
} // namespace
