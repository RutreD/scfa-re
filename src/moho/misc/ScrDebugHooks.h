// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"

struct lua_State;
struct lua_Debug;

namespace LuaPlus
{
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class ScrActivation;
  class ScrBreakpoint;
  class ScrWatch;

  /**
   * Binds one Lua state to the script debug hook callback when a debug window
   * runtime is active.
   */
  void SCR_HookState(LuaPlus::LuaState* state);

  /**
   * Removes one Lua state from script debug hook dispatch and clears the Lua
   * hook callback.
   */
  void SCR_UnhookState(LuaPlus::LuaState* state);

  /**
   * Inserts one breakpoint in sorted unique order and persists preferences
   * after successful insertion.
   */
  void SCR_AddBreakpoint(const ScrBreakpoint& breakpoint);

  /**
   * Updates one existing breakpoint enabled lane and persists preferences.
   */
  void SCR_EnableBreakpoint(const ScrBreakpoint& breakpoint, bool enabled);

  /**
   * bool Applies one enabled lane to every global breakpoint and persists preferences.
   */
  void SCR_EnableAllBreakpoints(bool enabled);

  /**
   * Removes one matching global breakpoint and persists preferences.
   */
  void SCR_RemoveBreakpoint(const ScrBreakpoint& breakpoint);

  /**
   * Clears all global breakpoints, refreshes enabled-state cache, and persists
   * preferences.
   */
  void SCR_RemoveAllBreakpoints();

  /**
   * std::string const &,std::vector<moho::ScrBreakpoint> &
   *
   * Enumerates breakpoints matching one mounted source path into output storage.
   */
  void SCR_EnumerateBreakpoints(const fa::string& sourcePath, fa::vector<ScrBreakpoint>& outBreakpoints);

  /**
   * Enumerates call-stack activation frames for the currently paused script state.
   */
  void SCR_EnumerateCallStack(fa::vector<ScrActivation>& outActivations);

  /**
   * Enumerates locals and closure upvalues from one Lua stack level.
   */
  void SCR_EnumerateLocals(int level, fa::vector<ScrWatch>& outWatches);

  /**
   * Enumerates global Lua table entries for the currently paused script state.
   */
  void SCR_EnumerateGlobals(fa::vector<ScrWatch>& outWatches);

  /**
   * Resumes the oldest paused script thread and schedules one single-step stop
   * for that thread root state.
   */
  void SCR_DebugStep();

  /**
   * Resumes the oldest paused script thread without scheduling a step stop.
   */
  void SCR_DebugResume();

  /**
   * Loads persisted breakpoint entries from user preferences and rebuilds the
   * in-memory sorted breakpoint list.
   */
  void SCR_LoadBreakpoints();

  /**
   * Handles Lua line-hook notifications, checking queued single-step roots and
   * explicit file/line breakpoints before pausing the current script thread.
   */
  void DebugLuaHook(lua_State* state, lua_Debug* debugFrame);

  /**
   * Creates and shows the script-debug window when no instance is active: captures the current thread id as runtime
   * owner, loads persisted breakpoints, constructs one `ScrDebugWindow`, registers it with the debug runtime.
   */
  void SCR_CreateDebugWindow();

  /**
   * Destroys the active script-debug window when present, clears the runtime window pointer, persists breakpoints,
   * drops the in-memory breakpoint list and queued paused threads.
   */
  void SCR_DestroyDebugWindow();

  /**
   * Returns whether the script debug window runtime is currently active.
   */
  [[nodiscard]] bool SCR_IsDebugWindowActive();

  class ScrDebugWindow;

  /**
   * Added in our engine implementation (dedicated-server plan WPL.4): the
   * debugger's window, which is client code. moho/misc/ScrDebugWindow.cpp sets
   * these during static initialisation; without a client they are null and no
   * window opens, so no breakpoint pauses a thread.
   *
   * - sScrDebugWindowOpen: SCR_CreateDebugWindow's `window = new ScrDebugWindow();
   *   runtimeWindow = window; window->Show(true);`, publishing before showing.
   * - sScrDebugWindowDestroy: SCR_DestroyDebugWindow's `window.Destroy()`, which
   *   takes the window down on its next frame.
   * - sScrDebugWindowPostPause: hands `source`:`line` to the window, under the
   *   paused-queue lock; the window shows it on the main thread.
   */
  using ScrDebugWindowOpenHook = void (*)(ScrDebugWindow*& runtimeWindow);
  using ScrDebugWindowDestroyHook = void (*)(ScrDebugWindow& window);
  using ScrDebugWindowPostPauseHook = void (*)(ScrDebugWindow& window, const fa::string& source, int line);
  extern ScrDebugWindowOpenHook sScrDebugWindowOpen;
  extern ScrDebugWindowDestroyHook sScrDebugWindowDestroy;
  extern ScrDebugWindowPostPauseHook sScrDebugWindowPostPause;
} // namespace moho
