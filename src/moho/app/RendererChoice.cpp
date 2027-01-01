// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the renderers this build has, for the options screen.
#include "moho/app/RendererChoice.h"

#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"

namespace
{
  /**
   * table ScfaRenderers(): the option's value of each renderer this build has, in the option's order.
   */
  int RenderersBinding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }
    lua_State* const L = state->m_state;
    lua_newtable(L);
    int index = 0;
    for (const moho::Renderer& renderer : moho::kRenderers) {
      lua_pushlstring(L, renderer.key.data(), renderer.key.size());
      lua_rawseti(L, -2, ++index);
    }
    return 1;
  }

  moho::CScrLuaBinder gRenderersBinder(
    moho::SCR_UserLuaInitSet(),
    "ScfaRenderers",
    &RenderersBinding,
    nullptr,
    "<global>",
    "table ScfaRenderers() - the graphics_api values this build can start, such as {'d3d9', 'd3d11', 'd3d12', "
    "'vulkan'}."
  );
} // namespace
