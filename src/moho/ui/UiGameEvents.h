// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <functional>

struct lua_State;

namespace LuaPlus
{
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class UserEntity;
  template <class T>
  class WeakSet;

  /**
   * Added in our engine implementation: calls `function` of gamemain.lua when a script has defined it
   * (docs/modding/INTERFACE_EVENTS.md). `pushArguments` pushes the arguments and returns how many.
   */
  void
  UI_CallGameEvent(LuaPlus::LuaState* state, const char* function, const std::function<int(lua_State*)>& pushArguments);

  /**
   * Added in our engine implementation: once per beat, tells the interface which selected units have other orders than
   * on the last beat, by gamemain.lua's `OnOrdersChanged(units)`.
   */
  void UI_SelectedOrdersBeat(LuaPlus::LuaState* state);

  /**
   * Added in our engine implementation: a game whose interface was up is about to close, however it was left; calls
   * gamemain.lua's `OnGameClosing()`.
   */
  void UI_GameClosing(LuaPlus::LuaState* state);

  /**
   * Added in our engine implementation: leaves in `units`, what the player has just boxed, only those that
   * gamemain.lua's `FilterBoxSelection(units)` returns. A script can't add any.
   */
  void UI_FilterBoxSelection(LuaPlus::LuaState* state, WeakSet<UserEntity>& units);
} // namespace moho
