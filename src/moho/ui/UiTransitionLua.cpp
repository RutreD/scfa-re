// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the control methods of UiTransition.h - Control:Transition(spec),
// Control:SetShowTransition(spec|nil), Control:SetHideTransition(spec|nil), Control:IsTransitioning() - and those of
// UiPlacement.h: Control:SetPlacement(scale, x, y), Control:GetScreenRect().

#include <cmath>
#include <string>

#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/script/CScriptEvent.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/ui/UiPrivate.h"
#include "moho/ui/UiTransition.h"

namespace
{
  using moho::CMauiControl;

  CMauiControl* ControlArg(
    LuaPlus::LuaState* const state
  )
  {
    LuaPlus::LuaObject object(LuaPlus::LuaStackObject(state, 1));
    return moho::SCR_FromLua_CMauiControl(object, state);
  }

  moho::UiTransitionState& StateOf(
    CMauiControl* const control
  )
  {
    if (control->mTransitions == nullptr) {
      control->mTransitions = new moho::UiTransitionState();
    }
    return *control->mTransitions;
  }

  int TransitionBody(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    lua_State* const L = state->m_state;
    if (lua_gettop(L) != 2) {
      luaL_error(L, "Control:Transition(spec) takes one table");
    }
    CMauiControl* const control = ControlArg(state);
    if (control == nullptr) {
      return 0;
    }
    moho::UiTransitionSpec spec;
    std::string why;
    if (!moho::UiTransitionSpecFromLua(L, 2, spec, why)) {
      luaL_error(L, "Control:Transition: %s", why.c_str());
    }
    moho::UI_StartTransition(control, spec, false);
    return 0;
  }

  template <bool Hide>
  int SetOnHiddenBody(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    lua_State* const L = state->m_state;
    if (lua_gettop(L) != 2) {
      luaL_error(L, Hide ? "Control:SetHideTransition(spec|nil)" : "Control:SetShowTransition(spec|nil)");
    }
    CMauiControl* const control = ControlArg(state);
    if (control == nullptr) {
      return 0;
    }
    moho::UiTransitionState& s = StateOf(control);
    bool& has = Hide ? s.mHasHide : s.mHasShow;
    moho::UiTransitionSpec& spec = Hide ? s.mHide : s.mShow;
    if (lua_isnil(L, 2)) {
      has = false;
      return 0;
    }
    std::string why;
    if (!moho::UiTransitionSpecFromLua(L, 2, spec, why)) {
      luaL_error(L, "%s: %s", Hide ? "Control:SetHideTransition" : "Control:SetShowTransition", why.c_str());
    }
    has = true;
    return 0;
  }

  int IsTransitioningBody(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    CMauiControl* const control = ControlArg(state);
    lua_pushboolean(
      state->m_state, control != nullptr && control->mTransitions != nullptr && control->mTransitions->mActive ? 1 : 0
    );
    return 1;
  }

  int SetPlacementBody(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    lua_State* const L = state->m_state;
    if (lua_gettop(L) != 4) {
      luaL_error(L, "Control:SetPlacement(scale, x, y) takes three numbers");
    }
    const moho::UiPlacement placement{
      static_cast<float>(luaL_checknumber(L, 2)),
      static_cast<float>(luaL_checknumber(L, 3)),
      static_cast<float>(luaL_checknumber(L, 4))
    };
    // nothing could be found again that is as good as gone
    if (
      !(placement.mScale >= 0.1f && placement.mScale <= 10.0f) || !std::isfinite(placement.mX) ||
      !std::isfinite(placement.mY)
    ) {
      luaL_error(L, "Control:SetPlacement: a scale from 0.1 to 10 and finite x and y");
    }
    if (CMauiControl* const control = ControlArg(state); control != nullptr) {
      moho::UI_SetPlacement(control, placement);
    }
    return 0;
  }

  int GetScreenRectBody(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    lua_State* const L = state->m_state;
    if (lua_gettop(L) != 1) {
      luaL_error(L, "Control:GetScreenRect() takes nothing");
    }
    CMauiControl* const control = ControlArg(state);
    if (control == nullptr) {
      return 0;
    }
    const scfa::Rect2f bounds = control->GetBoundsRect();
    const moho::UiPlacement placement = moho::UI_PlacementInUnits(control);
    const moho::math::Vector2f first = placement.ToScreen(bounds.x0, bounds.z0);
    const moho::math::Vector2f last = placement.ToScreen(bounds.x1, bounds.z1);
    for (const float value : {first.x, first.y, last.x, last.y}) {
      lua_pushnumber(L, value);
    }
    return 4;
  }
} // namespace

moho::CScrLuaInitForm* moho::func_CMauiControlTransitions_LuaFuncDef()
{
  using Factory = moho::CScrLuaMetatableFactory<moho::CMauiControl>;
  static CScrLuaBinder transition(
    moho::SCR_UserLuaInitSet(),
    "Transition",
    &TransitionBody,
    &Factory::Instance(),
    "CMauiControl",
    "Control:Transition(spec) - fades, slides or scales the control and its children as drawn, in the engine: "
    "{ alpha, x, y, scale, scalex, scaley (one side alone; each a target, or { from, to }), seconds = 0.2, delay = 0, "
    "ease = "
    "'out' ('linear', 'in', "
    "'inout', 'back'), notify = false (calls OnTransitionDone(self, leaving) at the end) }. Layout and hit test stay."
  );
  static CScrLuaBinder show(
    moho::SCR_UserLuaInitSet(),
    "SetShowTransition",
    &SetOnHiddenBody<false>,
    &Factory::Instance(),
    "CMauiControl",
    "Control:SetShowTransition(spec|nil) - the transition Show() plays (see Transition)"
  );
  static CScrLuaBinder hide(
    moho::SCR_UserLuaInitSet(),
    "SetHideTransition",
    &SetOnHiddenBody<true>,
    &Factory::Instance(),
    "CMauiControl",
    "Control:SetHideTransition(spec|nil) - the transition Hide() plays before the control leaves the screen; "
    "IsHidden() is true at once"
  );
  static CScrLuaBinder transitioning(
    moho::SCR_UserLuaInitSet(),
    "IsTransitioning",
    &IsTransitioningBody,
    &Factory::Instance(),
    "CMauiControl",
    "bool Control:IsTransitioning() - whether a transition of this control runs"
  );
  static CScrLuaBinder placement(
    moho::SCR_UserLuaInitSet(),
    "SetPlacement",
    &SetPlacementBody,
    &Factory::Instance(),
    "CMauiControl",
    "Control:SetPlacement(scale, x, y) - the control and its children are drawn at their layout times scale plus x, y "
    "(units of the interface), and the mouse finds them there, for good; 1, 0, 0 takes it back. Their layout stays: "
    "events and "
    "drags reach them with points in it"
  );
  static CScrLuaBinder screenRect(
    moho::SCR_UserLuaInitSet(),
    "GetScreenRect",
    &GetScreenRectBody,
    &Factory::Instance(),
    "CMauiControl",
    "left, top, right, bottom = Control:GetScreenRect() - where the control is on the screen, in units of the "
    "interface, its placement and those of the controls above it included"
  );
  return &transition;
}
