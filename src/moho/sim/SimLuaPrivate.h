// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Private to moho/sim: helpers the pieces of the former SimLuaFunctions.cpp share.

#include "moho/sim/EmbeddedSim.h"
#include "moho/sim/SimPrivate.h"
#include "moho/lua/CScrLuaObjectFactory.h"

namespace
{

  [[nodiscard]] CScrLuaInitFormSet& SimLuaInitSet()
  {
    if (CScrLuaInitFormSet* const set = moho::SCR_FindLuaInitFormSet("Sim"); set != nullptr) {
      return *set;
    }

    static CScrLuaInitFormSet fallbackSet("Sim");
    return fallbackSet;
  }
} // namespace
