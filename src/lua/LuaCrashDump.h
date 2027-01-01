// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef LUA_LUACRASHDUMP_H
#define LUA_LUACRASHDUMP_H

#include <cstdio>

struct lua_State;

namespace lua
{

  /**
   * Added in our engine implementation: the open Lua states, for the crash report. Any thread may call these.
   */
  void RegisterLuaVm(lua_State* state);
  void UnregisterLuaVm(lua_State* state);

  /**
   * Attaches a diagnostics-only display name ("UI", "Sim", "Lobby", ...) to one registered root VM. The name lives in
   * the crash-dump registry only - never in lua_State, never serialized, invisible to the simulation.
   */
  void NameLuaVm(lua_State* state, const char* name);

  /**
   * Records one Lua error message (already traceback-formatted - callers pass lua_Error::what()) into a bounded ring
   * the crash report prints.
   */
  void RecordLuaError(lua_State* state, const char* message);

  /**
   * Crash-report section writer: dumps every registered VM.
   */
  void WriteLuaCrashSection(std::FILE* sink, const void* faultAddress, const void* accessTarget);

  /**
   * Extra annotation when the faulting address or AV target belongs to a
   * registered VM's stack or a table being dumped. Best-effort; quiet.
   */
  void AnnotateLuaAddress(std::FILE* sink, const void* address);

} // namespace lua

#endif // LUA_LUACRASHDUMP_H
