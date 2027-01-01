// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiPrivate.h"

#include "scfa/gal/RenderProfiler.h"
#include "moho/console/TConVarbool.h"
#include "moho/ui/UiLazyVar.h"
#include "platform/NanSign.h"
#include <utility>
#include <vector>

extern "C" const LuaPlus::TObject* luaH_getnum(Table* t, int key);

namespace moho
{
  /**
   * Added in our engine implementation: the engine gives a text its width again on every SetText and a picture its
   * texture's size on every SetTexture, and scripts call both each frame or beat with what is already shown.
   */
  bool ui_LazySetSame = true;
  TConVar<bool> gTConVar_ui_LazySetSame(
    "ui_LazySetSame",
    "Interface: 1 (default) leaves out an engine-side set of a layout value (a text's width, a picture's size) that "
    "already holds that number as a plain value and has no script's OnDirty handler waiting, on it or on a held "
    "value worked out from it; 0 sets it every time, after which scripts work out again everything computed from "
    "it. Same layout.",
    &ui_LazySetSame
  );

  bool ui_LazySetSameVerify = false;
  TConVar<bool> gTConVar_ui_LazySetSameVerify(
    "ui_LazySetSameVerify",
    "Interface check, slower: 1 makes the sets ui_LazySetSame leaves out as well and logs a value computed from one "
    "that comes out different. 0 (default) off.",
    &ui_LazySetSameVerify
  );
} // namespace moho

namespace
{
  /**
   * The lazy var's table when it is one, else null.
   */
  Table* TableOf(
    const LuaPlus::LuaObject& object
  ) noexcept
  {
    return object.m_object.tt == LUA_TTABLE ? static_cast<Table*>(object.m_object.value.p) : nullptr;
  }

  /**
   * Calls the lazy var's Lua-side SetValue with `next`.
   */
  void CallSetValue(
    LuaPlus::LuaState* const activeState,
    const LuaPlus::LuaObject& lazyVarObject,
    const float next
  )
  {
    lua_State* const rawState = activeState->m_state;
    const int savedTop = lua_gettop(rawState);

    lazyVarObject.PushStack(activeState);
    lua_pushstring(rawState, "SetValue");
    lua_gettable(rawState, -2);
    lazyVarObject.PushStack(activeState);
    lua_pushnumber(rawState, next);

    if (LuaCallProtected(rawState, 2, 0) != 0) {
      LuaPlus::LuaStackObject errorStack(activeState, -1);
      const char* errorText = errorStack.GetString();
      if (errorText == nullptr) {
        errorStack.TypeError("string");
        errorText = "<non-string>";
      }
      scfa::Warnf("Assigning the LazyVar value failed: %s", errorText);
    }

    lua_settop(rawState, savedTop);
  }

  /**
   * ui_LazySetSameVerify: makes a set that ui_LazySetSame leaves out and logs each value computed from this lazy var
   * that comes out different afterwards.
   */
  void SetAndCompare(
    LuaPlus::LuaState* const activeState,
    const LuaPlus::LuaObject& lazyVarObject,
    const float next
  )
  {
    lua_State* const rawState = activeState->m_state;
    const int savedTop = lua_gettop(rawState);

    // the lazy vars computed from this one (slot 6 in FAF's lazyvar.lua, `used_by` in the original's) and what
    // each holds now
    std::vector<std::pair<LuaPlus::LuaObject, float>> users;
    lazyVarObject.PushStack(activeState);
    lua_rawgeti(rawState, -1, 6);
    if (!lua_istable(rawState, -1)) {
      lua_pop(rawState, 1);
      lua_pushstring(rawState, "used_by");
      lua_rawget(rawState, -2);
    }
    if (lua_istable(rawState, -1)) {
      const int usersIndex = lua_gettop(rawState);
      lua_pushnil(rawState);
      while (lua_next(rawState, usersIndex) != 0) {
        lua_pop(rawState, 1);
        LuaPlus::LuaObject user(activeState, -1);
        if (Table* const table = TableOf(user); table != nullptr) {
          const LuaPlus::TObject* const slot = luaH_getnum(table, 1);
          if (slot->tt == LUA_TNUMBER) {
            users.emplace_back(user, platform::NanFromPc(static_cast<float>(slot->value.n)));
          }
        }
      }
    }
    lua_settop(rawState, savedTop);

    CallSetValue(activeState, lazyVarObject, next);

    for (const auto& [user, was] : users) {
      user.PushStack(activeState);
      if (LuaCallProtected(rawState, 0, 1) == 0 && lua_isnumber(rawState, -1)) {
        const float now = static_cast<float>(lua_tonumber(rawState, -1));
        static int sWarnings = 0;
        if (now != was && sWarnings < 20) {
          ++sWarnings;
          scfa::Warnf(
            "ui_LazySetSameVerify: a value computed from one set to %g again is %g, was %g",
            static_cast<double>(next),
            static_cast<double>(now),
            static_cast<double>(was)
          );
        }
      }
      lua_settop(rawState, savedTop);
    }
  }
} // namespace

/**
 * Imports `/lua/lazyvar.lua` and initializes this lazy-var from
 * `lazyvar.Create(0.0)`.
 */
moho::CScriptLazyVar_float::CScriptLazyVar_float(
  LuaPlus::LuaState* const state
)
{
  LuaPlus::LuaObject& lazyVarObject = *this;

  if (state == nullptr || state->m_state == nullptr) {
    return;
  }

  LuaPlus::LuaObject lazyVarModule = SCR_Import(state, "/lua/lazyvar.lua");
  LuaPlus::LuaObject createFn = lazyVarModule.GetByName("Create");

  lua_State* const rawState = state->m_state;
  const int savedTop = lua_gettop(rawState);

  createFn.PushStack(state);
  lua_pushnumber(rawState, 0.0f);

  if (LuaCallProtected(rawState, 1, 1) != 0) {
    LuaPlus::LuaStackObject errorStack(state, -1);
    const char* errorText = errorStack.GetString();
    if (errorText == nullptr) {
      errorStack.TypeError("string");
      errorText = "<non-string>";
    }
    scfa::Warnf("Failure inside lazyvar.Create(): %s", errorText);
  } else {
    LuaPlus::LuaObject created(state, -1);
    lazyVarObject = created;
  }

  lua_settop(rawState, savedTop);
}

/**
 * Resolves lazy-var value lane `1`, evaluating the lazy callback when the
 * lane is nil and coercing error/non-number paths back to `0.0`.
 */
float moho::CScriptLazyVar_float::GetValue(
  const CScriptLazyVar_float* const value
) noexcept
{
  if (value == nullptr) {
    return 0.0f;
  }

  const LuaPlus::LuaObject& lazyVarObject = *value;
  if (lazyVarObject.m_state == nullptr) {
    return 0.0f;
  }
  SCFA_PROFILE_COUNT("ui.lazyvar.reads", 1); // FAF instrumentation

  // Changed in our engine implementation: what GetByIndex finds first when slot 1 holds a number,
  // without linking a LuaObject into the state's used list and out again. Each UI control reads
  // several of these each frame.
  if (lazyVarObject.m_object.tt == LUA_TTABLE) {
    const LuaPlus::TObject* const slot = luaH_getnum(static_cast<Table*>(lazyVarObject.m_object.value.p), 1);
    if (slot->tt == LUA_TNUMBER) {
      return platform::NanFromPc(static_cast<float>(slot->value.n));
    }
  }

  LuaPlus::LuaObject resolvedValue = lazyVarObject.GetByIndex(1);
  if (resolvedValue.IsNil()) {
    SCFA_PROFILE_COUNT("ui.lazyvar.evals", 1); // FAF instrumentation
    LuaPlus::LuaState* const activeState = lazyVarObject.GetActiveState();
    if (activeState == nullptr || activeState->m_state == nullptr) {
      return 0.0f;
    }

    lua_State* const rawState = activeState->m_state;
    const int savedTop = lua_gettop(rawState);

    lazyVarObject.PushStack(activeState);
    if (LuaCallProtected(rawState, 0, 1) != 0) {
      LuaPlus::LuaStackObject errorStack(activeState, -1);
      const char* errorText = errorStack.GetString();
      if (errorText == nullptr) {
        errorStack.TypeError("string");
        errorText = "<non-string>";
      }
      scfa::Warnf("Could not evaluate LazyVar: %s", errorText);
      const_cast<LuaPlus::LuaObject&>(lazyVarObject).SetNumber(1, 0.0f);
      lua_settop(rawState, savedTop);
      return 0.0f;
    }

    resolvedValue = LuaPlus::LuaObject(LuaPlus::LuaStackObject(activeState, -1));
    lua_settop(rawState, savedTop);
  }

  if (resolvedValue.IsNumber()) {
    return static_cast<float>(resolvedValue.GetNumber());
  }

  const_cast<LuaPlus::LuaObject&>(lazyVarObject).SetNumber(1, 0.0f);
  scfa::Warnf("LazyVar holds a value that is not a number.");
  return 0.0f;
}

/**
 * Calls the Lua-side `SetValue` method on this lazy-var with `next`.
 */
void moho::CScriptLazyVar_float::SetValue(
  CScriptLazyVar_float* const value,
  const float next
) noexcept
{
  if (value == nullptr) {
    return;
  }

  LuaPlus::LuaObject& lazyVarObject = *value;
  LuaPlus::LuaState* const activeState = lazyVarObject.GetActiveState();
  if (activeState == nullptr || activeState->m_state == nullptr) {
    return;
  }

  SCFA_PROFILE_COUNT("ui.lazyvar.sets", 1);
  // Added in our engine implementation (ui_LazySetSame): the Lua-side SetValue marks everything computed from this
  // lazy var for working out again, also when the value is the one it holds. Such a set changes nothing, so it is
  // left out, unless a script's OnDirty handler waits for it: those are called on every set. The controls' layout
  // observers don't count: their handler only has the engine read the values again, and they are the same.
  if (
    ui_LazySetSame && UiLazyVarHoldsPlain(activeState, lazyVarObject, next) &&
    UiLazyVarSetCallsNothing(activeState, lazyVarObject, UI_LayoutObserverHandler())
  ) {
    SCFA_PROFILE_COUNT("ui.lazyvar.sets.same", 1);
    if (ui_LazySetSameVerify) {
      SetAndCompare(activeState, lazyVarObject, next);
    }
    return;
  }
  CallSetValue(activeState, lazyVarObject, next);
}
