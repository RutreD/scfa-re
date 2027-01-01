// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

struct lua_State;

namespace LuaPlus
{
  class LuaObject;
}

namespace moho
{
  /**
   * A C function as Lua calls it (`lua_CFunction`).
   */
  using LuaCFunctionPtr = int (*)(lua_State*);

  /**
   * Added in our engine implementation: a check the calling thread's Lua runs before each C
   * function it calls (with that function) and before each garbage collection (with null). A sim
   * phase that keeps worker jobs running next to Lua uses it to finish them before Lua can reach
   * engine state the jobs read. Pure Lua never reaches it.
   */
  using LuaCallGate = void (*)(LuaCFunctionPtr function);

  /**
   * Sets this thread's gate (null removes it).
   */
  void LUA_SetCallGate(LuaCallGate gate) noexcept;

  /**
   * Runs this thread's gate as for a collection: a C function some gate lets through calls it before a rare branch
   * that does more than read.
   */
  void LUA_RunCallGate();

  /**
   * True for the C functions of the Lua libraries (base, coroutine, string, table with FAF's
   * additions, math): they read and write only Lua values, never engine objects.
   */
  [[nodiscard]] bool LUA_IsLibraryCFunction(LuaCFunctionPtr function) noexcept;

  /**
   * Added in our engine implementation: true when `object:name()` from C++ (`CScriptObject::RunScript`) would change
   * nothing: there is no such function or its body is empty, and no garbage collection is due. False when in doubt.
   */
  [[nodiscard]] bool LUA_MethodDoesNothing(const LuaPlus::LuaObject& object, const char* name);
} // namespace moho
