// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: what the engine reads straight from a layout value's Lua table (a lazy var of
// /lua/lazyvar.lua).
#pragma once

#include "lua/LuaObject.h"

namespace moho
{
  /**
   * Whether the lazy var holds exactly `value` as a plain value: the number in slot 1 and no function to work it out
   * with, which FAF's lazyvar.lua keeps in slot 4 and the original game's in the field `compute`.
   */
  [[nodiscard]] bool UiLazyVarHoldsPlain(LuaPlus::LuaState* state, const LuaPlus::LuaObject& lazyVar, float value);

  /**
   * How many lazy vars UiLazyVarSetCallsNothing looks at before it gives up.
   */
  inline constexpr int kUiLazyVarWalkLimit = 48;

  /**
   * Whether a set of the lazy var would call no `OnDirty` handler: not its own, and not that of a value worked out
   * from it and still held, followed the way lazyvar.lua's SetDirty goes. False past kUiLazyVarWalkLimit lazy vars.
   * `engineHandler` does not count: a handler of the engine's own that only marks its copy of the values stale.
   */
  [[nodiscard]] bool UiLazyVarSetCallsNothing(
    LuaPlus::LuaState* state,
    const LuaPlus::LuaObject& lazyVar,
    lua_CFunction engineHandler = nullptr
  );

  /**
   * The `OnDirty` handler on each control's layout observer (CMauiControl::WatchLayout).
   */
  [[nodiscard]] lua_CFunction UI_LayoutObserverHandler() noexcept;
} // namespace moho
