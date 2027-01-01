// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (ui_NativeLayout, F3): the Lua side of moho/ui/UiLayoutSolver.h, called by
// /scfa/modules/lua/ui/core/ui.lua when one of a build's inputs changed.

#include <cstddef>
#include <vector>

#include "lua/LuaObject.h"
#include "moho/console/CConCommand.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/ui/UiLayoutSolver.h"

namespace moho
{
  bool ui_NativeLayout = false;

  TConVar<bool> gTConVar_ui_NativeLayout(
    "ui_NativeLayout",
    "Interface: 1 solves the layout of the launcher's table-built dialogs (ui.lua) in the engine, once per change; 0 "
    "leaves each edge to its own Lua function (the default). Takes effect for dialogs opened afterwards.",
    &ui_NativeLayout
  );
} // namespace moho

namespace
{
  constexpr int kRuleFields = 19; // parent, then 9 per axis
  constexpr int kInputFields = 4; // near x, near y, size x, size y
  constexpr int kRootFields = 6;  // left, top, right, bottom, width, height
  constexpr int kOutFields = 6;   // left, top, right, bottom, width, height

  float Number(
    lua_State* const L,
    const int table,
    const int at
  )
  {
    lua_rawgeti(L, table, at);
    const float value = lua_isnumber(L, -1) ? static_cast<float>(lua_tonumber(L, -1)) : 0.0f;
    lua_pop(L, 1);
    return value;
  }

  /**
   * A node index as ui.lua writes it (0-based, -1 for none), or -2 when it is no whole number.
   */
  int Index(
    const float value
  )
  {
    const int index = static_cast<int>(value);
    return static_cast<float>(index) == value && index >= -1 ? index : -2;
  }

  bool ReadAxis(
    lua_State* const L,
    const int at,
    moho::ui::UiLayoutAxis& axis
  )
  {
    const int nearKind = static_cast<int>(Number(L, 1, at));
    const int farKind = static_cast<int>(Number(L, 1, at + 4));
    if (
      nearKind < 0 || nearKind > static_cast<int>(moho::ui::UiLayoutAxis::Near::CenterOnNode) || farKind < 0 ||
      farKind > static_cast<int>(moho::ui::UiLayoutAxis::Far::NodeFarMinus)
    ) {
      return false;
    }
    axis.nearRule = static_cast<moho::ui::UiLayoutAxis::Near>(nearKind);
    axis.nearNode = Index(Number(L, 1, at + 1));
    axis.nearOffset = Number(L, 1, at + 2);
    axis.nearOffsetGiven = Number(L, 1, at + 3) != 0.0f;
    axis.farRule = static_cast<moho::ui::UiLayoutAxis::Far>(farKind);
    axis.farNode = Index(Number(L, 1, at + 5));
    axis.farOffset = Number(L, 1, at + 6);
    const float sizeMode = Number(L, 1, at + 7); // 0 from the edges, 1 given, 2 the control's own
    axis.sizeGiven = sizeMode == 1.0f;
    axis.sizeFromInput = sizeMode == 2.0f;
    axis.size = Number(L, 1, at + 8);
    return axis.nearNode != -2 && axis.farNode != -2;
  }

  /**
   * ok = ScfaUi_SolveLayout(rules, inputs, scale, out): rules holds 19 numbers per node (parent, then per axis near
   * rule, node, offset, offset given, far rule, node, offset, size mode, size), inputs the root's six edges and sizes
   * and 4 per node; out gets 6 per node (left, top, right, bottom, width, height). False on a circle or a bad node.
   */
  int SolveLayoutBody(
    lua_State* const L
  )
  {
    if (!lua_istable(L, 1) || !lua_istable(L, 2) || !lua_isnumber(L, 3) || !lua_istable(L, 4)) {
      luaL_error(L, "ScfaUi_SolveLayout(rules, inputs, scale, out) takes three tables and a number");
    }
    const int ruleCount = lua_getn(L, 1);
    const int count = ruleCount / kRuleFields;
    bool ok = count * kRuleFields == ruleCount && lua_getn(L, 2) >= kRootFields + (count * kInputFields);
    std::vector<moho::ui::UiLayoutNode> nodes(static_cast<std::size_t>(ok ? count : 0));
    for (int i = 0; ok && i < count; ++i) {
      moho::ui::UiLayoutNode& node = nodes[static_cast<std::size_t>(i)];
      const int at = (i * kRuleFields) + 1;
      node.parent = Index(Number(L, 1, at));
      ok = node.parent >= -1 && node.parent < count && ReadAxis(L, at + 1, node.axis[0]) &&
        ReadAxis(L, at + 10, node.axis[1]);
      const int in = kRootFields + (i * kInputFields) + 1;
      for (int axis = 0; axis < 2; ++axis) {
        node.axis[axis].inputNear = Number(L, 2, in + axis);
        node.axis[axis].inputSize = Number(L, 2, in + 2 + axis);
      }
    }
    std::vector<moho::ui::UiLayoutRect> rects;
    if (ok) {
      moho::ui::UiLayoutRect root;
      for (int axis = 0; axis < 2; ++axis) {
        root.nearEdge[axis] = Number(L, 2, 1 + axis);
        root.farEdge[axis] = Number(L, 2, 3 + axis);
        root.size[axis] = Number(L, 2, 5 + axis);
      }
      ok = moho::ui::SolveUiLayout(nodes, root, static_cast<float>(lua_tonumber(L, 3)), rects);
    }
    if (ok) {
      for (int i = 0; i < count; ++i) {
        const moho::ui::UiLayoutRect& rect = rects[static_cast<std::size_t>(i)];
        const float values[kOutFields] = {
          rect.nearEdge[0], rect.nearEdge[1], rect.farEdge[0], rect.farEdge[1], rect.size[0], rect.size[1]
        };
        for (int k = 0; k < kOutFields; ++k) {
          lua_pushnumber(L, static_cast<lua_Number>(values[k]));
          lua_rawseti(L, 4, (i * kOutFields) + k + 1);
        }
      }
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
  }

  /**
   * bool = ScfaUi_NativeLayout(): whether ui.lua solves its builds' layout in the engine (ui_NativeLayout).
   */
  int NativeLayoutBinding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }
    lua_pushboolean(state->m_state, moho::ui_NativeLayout ? 1 : 0);
    return 1;
  }

  int SolveLayoutBinding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    return state != nullptr && state->m_state != nullptr ? SolveLayoutBody(state->m_state) : 0;
  }

  struct UiLayoutLuaFuncDefBootstrap
  {
    UiLayoutLuaFuncDefBootstrap()
    {
      static moho::CScrLuaBinder solveLayout(
        moho::SCR_UserLuaInitSet(),
        "ScfaUi_SolveLayout",
        &SolveLayoutBinding,
        nullptr,
        "<global>",
        "bool ScfaUi_SolveLayout(rules, inputs, scale, out) - the edges of a ui.lua build solved in one call: 19 rule "
        "numbers per node, the root's 6 and 4 inputs per node, 6 numbers per node into out."
      );
      static moho::CScrLuaBinder nativeLayout(
        moho::SCR_UserLuaInitSet(),
        "ScfaUi_NativeLayout",
        &NativeLayoutBinding,
        nullptr,
        "<global>",
        "bool ScfaUi_NativeLayout() - whether ui.lua solves the layout of its builds in the engine (ui_NativeLayout)."
      );
    }
  };

  UiLayoutLuaFuncDefBootstrap gUiLayoutLuaFuncDefBootstrap;
} // namespace
