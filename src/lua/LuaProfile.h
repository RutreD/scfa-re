// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

struct global_State;
struct lua_State;
union GCObject;

/**
 * Added in our engine implementation (lua_Profile): the calls and the times that `debug.profiledata` reports.
 *
 * A state is profiled from its first `debug.profiledata()` while the switch is on until its first one while it is off.
 * Only then does a bit in its hookmask send each call and return here, by the way that the call and return hooks of
 * scripts go. Nothing asks for it otherwise, instruction by instruction or call by call, so it costs nothing.
 *
 * The times are those of this PC's clock. So a script of the simulation that does something by them makes the players'
 * games differ.
 */
namespace lua::profile
{
  /**
   * The bit of a global_State's hookmask that marks a profiled state. No hook uses it.
   */
  inline constexpr unsigned char kProfiledBit = 0x20;

  struct SFunction
  {
    double clocked = 0.0; // seconds from calls to returns, with the time that it waited
    double here = 0.0;    // in the function itself
    double inEngine = 0.0;
    double inScripts = 0.0;
    double yielded = 0.0; // until a coroutine went on
    double calls = 0.0;
  };

  [[nodiscard]] bool IsOn(const global_State* state) noexcept;
  void Start(global_State* state);
  void Stop(global_State* state) noexcept;

  /**
   * The frame on top of `state` has just begun, or is about to end. For a profiled state only.
   */
  void NoteCall(lua_State* state);
  void NoteReturn(lua_State* state);

  /**
   * The hooks that the scripts of a profiled state have set, which the hookmask doesn't tell.
   */
  [[nodiscard]] int HookMask(const global_State* state) noexcept;
  void SetHookMask(global_State* state, int mask) noexcept;

  /**
   * What is known of a function: `object` is a C closure or the prototype of a script's. Null: it wasn't called.
   */
  [[nodiscard]] const SFunction* Find(const global_State* state, const GCObject* object) noexcept;
} // namespace lua::profile
