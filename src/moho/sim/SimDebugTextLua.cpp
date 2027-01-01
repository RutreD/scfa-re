// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #780): text for debugging AI and mods from sim Lua, beside DrawLine and
// DrawCircle. Both only add to the tick's debug canvas, which the player's view draws; nothing in the sim reads it
// back, so a game's checksums are the same with or without them.

#include "moho/sim/SimLuaPrivate.h"

#include <algorithm>
#include <cstdint>
#include <string>

#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/SCR_Color.h"
#include "moho/lua/SCR_FromLua.h"
#include "moho/sim/CDebugCanvas.h"

namespace
{
  constexpr const char* kDrawWorldTextHelpText =
    "DrawWorldText(position, text, color, [size]) - a debug label at a point on the map, drawn this tick";
  constexpr const char* kDrawScreenTableHelpText =
    "DrawScreenTable(x, y, rows, [color], [size]) - debug lines pinned at screen pixels x, y, drawn this tick; each "
    "row a string or { label, value }";

  constexpr int kDefaultSize = 12;
  constexpr int kMaxRows = 64;

  [[nodiscard]] int TextSize(
    lua_State* const L,
    const int index
  )
  {
    if (lua_type(L, index) != LUA_TNUMBER) {
      return kDefaultSize;
    }
    return std::clamp(static_cast<int>(lua_tonumber(L, index)), 6, 64);
  }

  [[nodiscard]] moho::CDebugCanvas* Canvas(
    lua_State* const L
  )
  {
    moho::Sim* const sim = ResolveGlobalSim(L);
    return sim != nullptr ? sim->GetDebugCanvas() : nullptr;
  }

  /**
   * The text of the value at `index` (strings and numbers as Lua writes them, booleans as words), read from a copy so
   * the caller's value stays as it was.
   */
  [[nodiscard]] std::string TextAt(
    lua_State* const L,
    const int index
  )
  {
    const int type = lua_type(L, index);
    if (type == LUA_TBOOLEAN) {
      return lua_toboolean(L, index) != 0 ? "true" : "false";
    }
    if (type != LUA_TSTRING && type != LUA_TNUMBER) {
      return type == LUA_TNIL ? "nil" : lua_typename(L, type);
    }
    lua_pushvalue(L, index);
    const char* const text = lua_tostring(L, -1);
    std::string out = text != nullptr ? text : "";
    lua_pop(L, 1);
    return out;
  }

  int DrawWorldTextBody(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const L = state->m_state;
    if (lua_gettop(L) < 3) {
      luaL_error(L, "%s", kDrawWorldTextHelpText);
    }
    moho::CDebugCanvas* const canvas = Canvas(L);
    if (canvas == nullptr) {
      return 0;
    }
    const moho::math::Vector3f position =
      moho::SCR_FromLuaCopy<moho::math::Vector3f>(LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 1)));
    const std::string text = TextAt(L, 2);
    const std::uint32_t color = moho::SCR_DecodeColor(state, LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 3)));
    canvas->AddText(position, text.c_str(), TextSize(L, 4), color);
    return 0;
  }

  int DrawScreenTableBody(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const L = state->m_state;
    if (lua_type(L, 1) != LUA_TNUMBER || lua_type(L, 2) != LUA_TNUMBER || !lua_istable(L, 3)) {
      luaL_error(L, "%s", kDrawScreenTableHelpText);
    }
    moho::CDebugCanvas* const canvas = Canvas(L);
    if (canvas == nullptr) {
      return 0;
    }
    const float x = static_cast<float>(lua_tonumber(L, 1));
    const float y = static_cast<float>(lua_tonumber(L, 2));
    const std::uint32_t color = lua_gettop(L) < 4 || lua_isnil(L, 4)
      ? 0xFFFFFFFFu
      : moho::SCR_DecodeColor(state, LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 4)));
    const int size = TextSize(L, 5);
    const float step = static_cast<float>(size) * 1.25f;
    for (int row = 1; row <= kMaxRows; ++row) {
      lua_rawgeti(L, 3, row);
      if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        break;
      }
      std::string line;
      if (lua_istable(L, -1)) {
        lua_rawgeti(L, -1, 1);
        line = TextAt(L, -1);
        lua_pop(L, 1);
        lua_rawgeti(L, -1, 2);
        if (!lua_isnil(L, -1)) {
          line += ": " + TextAt(L, -1);
        }
        lua_pop(L, 1);
      } else {
        line = TextAt(L, -1);
      }
      lua_pop(L, 1);
      moho::SDebugScreenText entry{};
      entry.origin = moho::math::Vector3f{x, y + step * static_cast<float>(row), 0.0f};
      entry.text.assign_owned(line.c_str());
      entry.pointSize = size;
      entry.color = color;
      canvas->pinnedText.push_back(entry);
    }
    return 0;
  }

  template <int (*Body)(LuaPlus::LuaState*)>
  int Binding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    return state != nullptr && state->m_state != nullptr ? Body(state) : 0;
  }

  moho::CScrLuaBinder sDrawWorldText(
    SimLuaInitSet(),
    "DrawWorldText",
    &Binding<&DrawWorldTextBody>,
    nullptr,
    "<global>",
    kDrawWorldTextHelpText
  );
  moho::CScrLuaBinder sDrawScreenTable(
    SimLuaInitSet(),
    "DrawScreenTable",
    &Binding<&DrawScreenTableBody>,
    nullptr,
    "<global>",
    kDrawScreenTableHelpText
  );
} // namespace
