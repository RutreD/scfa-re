// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "lua/LuaCallGate.h"

namespace moho
{
  /**
   * Added in our engine implementation: whether a script may call `function` while sim workers run path searches or the
   * navigators' questions ahead. False for library functions (see LUA_IsLibraryCFunction) and all that isn't listed.
   */
  [[nodiscard]] bool SIM_IsHarmlessCall(LuaCFunctionPtr function) noexcept;
} // namespace moho
