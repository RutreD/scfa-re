// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/LanModInfo.h"

#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"

std::expected<scfa::online::LanModInfo, std::string> moho::ReadLanModInfo(
  const std::string& text
)
{
  auto info = scfa::online::ReadModInfo(text);
  if (!info) {
    return info;
  }
  // A state of its own without the libraries: whatever the script holds, it finds nothing to call.
  LuaPlus::LuaState state(LuaPlus::LuaState::LIB_NONE);
  lua_State* const L = state.GetCState();
  scfa::online::LanModInfo inGame;
  if (luaL_loadbuffer(L, text.data(), text.size(), "=mod_info.lua") == 0 && LuaCallProtected(L, 0, 0) == 0) {
    const auto textOf = [L](const char* const name) {
      lua_getglobal(L, name);
      const std::string value =
        lua_type(L, -1) == LUA_TSTRING ? std::string(lua_tostring(L, -1), lua_strlen(L, -1)) : std::string();
      lua_pop(L, 1);
      return value;
    };
    inGame.uid = textOf("uid");
    inGame.name = textOf("name");
    lua_getglobal(L, "ui_only");
    inGame.uiOnly = lua_toboolean(L, -1) != 0;
  }
  if (inGame != *info) {
    return std::unexpected(std::string("the game reads its mod_info.lua in another way"));
  }
  return info;
}
