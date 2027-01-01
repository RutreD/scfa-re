// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiPrivate.h"
#include "moho/ui/UiLazyVar.h"
#include "moho/ui/UiTransition.h"
#include "moho/ui/UiShownList.h"
#include "moho/misc/WeakPtr.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <unordered_map>
#include <vector>

#include "scfa/gal/RenderProfiler.h"

namespace
{
  constexpr const char* kCMauiControlDestroyHelpText = "Control:Destroy() -- destroy a control.\n";
  constexpr const char* kCMauiControlClearChildrenHelpText = "ClearChildren()";
  constexpr const char* kCMauiControlSetParentHelpText =
    "Control:SetParent(newParentControl) -- change the control's parent";
  constexpr const char* kCMauiControlDisableHitTestHelpText =
    "Control:DisableHitTest([recursive]) -- hit testing will be skipped for this control";
  constexpr const char* kCMauiControlEnableHitTestHelpText =
    "Control:EnableHitTest([recursive]) -- hit testing will be checked for this control";
  constexpr const char* kCMauiControlIsHitTestDisabledHelpText =
    "Control:IsHitTestDisabled() -- determine if hit testing is disabled";
  constexpr const char* kCMauiControlSetClipHelpText =
    "Control:SetClip(bool) -- clip child quads and lines (and axis-aligned glyphs) to this control's bounds";
  constexpr const char* kCMauiControlGetClipHelpText =
    "bool Control:GetClip() -- return whether child controls are clipped to this control's bounds";
  std::uint32_t gClipControlCount = 0u;
  std::uint32_t gTotalClipControlCount = 0u;

  void UpdateVisibleClipCount(
    const bool wasActive,
    const bool nowActive
  ) noexcept
  {
    if (wasActive == nowActive) {
      return;
    }
    if (nowActive) {
      ++gClipControlCount;
    } else if (gClipControlCount > 0u) {
      --gClipControlCount;
    }
  }
  constexpr const char* kCMauiControlApplyFunctionHelpText =
    "ApplyFunction(func) - applys a function to this control and all children, function will recieve the control "
    "object "
    "as the only parameter";
  constexpr const char* kCMauiControlHitTestHelpText =
    "bool HitTest(x, y) - given x,y coordinates, tells you if the control is under the coordinates";
  constexpr const char* kCMauiControlGetParentHelpText =
    "Control:GetParent() -- return the parent of this control, or nil if it doesn't have one.";
  constexpr const char* kCMauiControlHideHelpText = "Control:Hide() -- stop rendering and hit testing the control";
  constexpr const char* kCMauiControlShowHelpText = "Control:Show() -- start rendering and hit testing the control";
  constexpr const char* kCMauiControlSetHiddenHelpText = "Control:SetHidden() -- set the hidden state of the control";
  constexpr const char* kCMauiControlIsHiddenHelpText = "Control:IsHidden() -- determine if the control is hidden";
  constexpr const char* kCMauiControlGetRootFrameHelpText = "Frame GetRootFrame()";
  constexpr const char* kCMauiControlSetAlphaHelpText =
    "SetAlpha(float, children) - Set the alpha of a given control, if children is true, also sets childrens alpha";
  constexpr const char* kCMauiControlGetAlphaHelpText = "float GetAlpha()";
  constexpr const char* kCMauiControlGetRenderPassHelpText = "int GetRenderPass()";
  constexpr const char* kCMauiControlSetRenderPassHelpText = "int SetRenderPass()";
  constexpr const char* kCMauiControlGetNameHelpText = "string GetName()";
  constexpr const char* kCMauiControlSetNameHelpText = "SetName(string)";
  constexpr const char* kCMauiControlDumpHelpText = "Dump";
  constexpr const char* kCMauiControlGetCurrentFocusControlHelpText = "GetCurrentFocusControl()";
  constexpr const char* kCMauiControlAcquireKeyboardFocusHelpText = "AcquireKeyboardFocus(bool blocksKeyDown)";
  constexpr const char* kCMauiControlAbandonKeyboardFocusHelpText = "AbandonKeyboardFocus()";
  constexpr const char* kCMauiControlNeedsFrameUpdateHelpText = "bool NeedsFrameUpdate()";
  constexpr const char* kCMauiControlSetNeedsFrameUpdateHelpText = "SetNeedsFrameUpdate(bool needsIt)";
  constexpr const char* kGetInputCaptureHelpText =
    "control GetInputCapture() - returns the current capture control, or nil if none";
  constexpr const char* kAddInputCaptureHelpText = "AddInputCapture(control) - set a control as the current capture";
  constexpr const char* kRemoveInputCaptureHelpText =
    "RemoveInputCapture(control) - remove the control from the capture array (always first from back)";
  constexpr const char* kGetFrontEndDataHelpText = "GetFrontEndData(key)";
  constexpr const char* kGetScrollValuesResultWarning =
    "GetScrollValues must give back 4 values, minRange, maxRange, minVisible, maxVisible)";
  constexpr const char* kCMauiControlNegativeAlphaWarning =
    "Tried to set a negative alpha value (%d) on control %s, using 0 instead";
  constexpr const char* kCMauiControlAboveOneAlphaWarning =
    "Tried to set an alpha value above 1.0 (%d) on control %s, are you sure you want that?";

  [[nodiscard]] moho::CMauiControl* FirstChildControl(
    moho::CMauiControl* const control
  ) noexcept
  {
    if (control == nullptr) {
      return nullptr;
    }

    CMauiControlListNode* const sentinel = static_cast<CMauiControlListNode*>(&control->mChildrenList);
    CMauiControlListNode* const firstChildNode = control->mChildrenList.mNext;
    if (firstChildNode == sentinel) {
      return nullptr;
    }

    return ControlFromParentListNode(firstChildNode);
  }

  [[nodiscard]] moho::CMauiControl* NextSiblingControl(
    moho::CMauiControl* const control
  ) noexcept
  {
    if (control == nullptr) {
      return nullptr;
    }

    moho::CMauiControl* const parentControl = control->mParent;
    if (parentControl == nullptr) {
      return nullptr;
    }

    CMauiControlListNode* const sentinel = static_cast<CMauiControlListNode*>(&parentControl->mChildrenList);
    CMauiControlListNode* const siblingNode = static_cast<CMauiControlListNode*>(control)->mNext;
    if (siblingNode == sentinel) {
      return nullptr;
    }

    return ControlFromParentListNode(siblingNode);
  }

  /**
   * Added in our engine implementation (ui_DepthDirty): the controls whose layout Lua changed since their root's last
   * depth refresh; and per root, whether a full refresh read its current shown list, and the shown controls whose
   * layout can't be cached (read every frame, as the full refresh reads them). A full refresh stands only while the
   * epoch it saw is current: a full queue moves the epoch, so the queue's change hook never frees state in use.
   */
  struct DepthQueued
  {
    moho::WeakPtr<moho::CMauiControl> control;
    std::uint64_t queuedAt = 0;
  };
  struct DepthClean
  {
    std::uint64_t shownGeneration = 0;
    std::uint64_t epoch = 0;
    bool clean = false;
    std::vector<moho::CMauiControl*> uncached; // from the shown list, so they live as long as it stays current
  };
  [[clang::no_destroy]] std::vector<DepthQueued> gDepthQueue;
  [[clang::no_destroy]] std::unordered_map<const moho::CMauiControl*, DepthClean> gDepthClean;
  std::uint64_t gDepthEpoch = 1;
  std::uint64_t gDepthRefreshes = 0; // depth refreshes of any root so far
  std::uint64_t gLayoutUncachedReads = 0;
  std::uint32_t gDepthMissedWarnings = 0;
  constexpr std::size_t kDepthQueueMax = 4096;
  constexpr std::uint64_t kDepthQueueKeep = 16; // refreshes an entry of a root that isn't refreshed is kept for

  // The frame at the top of `control`'s parents, the root whose refresh reads it (a control can move to another root).
  [[nodiscard]] const moho::CMauiControl* DepthRootOf(
    const moho::CMauiControl* control
  ) noexcept
  {
    while (control->mParent != nullptr) {
      control = control->mParent;
    }
    return control;
  }

  /**
   * Resolves one control's `Depth` lazy-var lane into the cached depth scalar
   * and reports whether the cached value changed.
   */
  [[nodiscard]] bool RefreshDepthLaneForControl(
    moho::CMauiControl* const control
  ) noexcept
  {
    if (control == nullptr) {
      return false;
    }

    const float resolvedDepth = control->Layout(moho::CMauiControl::kLayoutDepth);
    if (control->mDepth == resolvedDepth) {
      return false;
    }

    control->mDepth = resolvedDepth;
    return true;
  }

  /**
   * The queued controls now under `root`, taken off the queue. Destroyed ones are dropped, and so are those waiting
   * for a root that hasn't refreshed for a while: that root reads every control at its next refresh.
   */
  void TakeQueued(
    const moho::CMauiControl* const root,
    std::vector<moho::CMauiControl*>* const out
  )
  {
    auto keep = gDepthQueue.begin();
    for (auto it = gDepthQueue.begin(); it != gDepthQueue.end(); ++it) {
      moho::CMauiControl* const control = it->control.GetObjectPtr();
      if (control == nullptr) {
        continue;
      }
      if (DepthRootOf(control) == root) {
        if (out != nullptr) {
          out->push_back(control);
        }
        continue;
      }
      if (gDepthRefreshes - it->queuedAt > kDepthQueueKeep) {
        if (const auto found = gDepthClean.find(DepthRootOf(control)); found != gDepthClean.end()) {
          found->second.clean = false; // a lookup, never an insert, so the caller's state stays where it is
        }
        continue;
      }
      if (keep != it) {
        *keep = std::move(*it);
      }
      ++keep;
    }
    gDepthQueue.erase(keep, gDepthQueue.end());
  }

  struct CMauiDepthTraversalCursor
  {
    moho::CMauiControl* mSubtreeRoot = nullptr;
    moho::CMauiControl* mCurrent = nullptr;
  };

  /**
   * Advances one `(subtreeRoot,current)` depth-first traversal cursor lane to
   * the next control and returns the updated cursor.
   */
  CMauiDepthTraversalCursor* AdvanceDepthTraversalCursor(
    CMauiDepthTraversalCursor* const cursor
  ) noexcept
  {
    if (cursor != nullptr && cursor->mCurrent != nullptr) {
      cursor->mCurrent = cursor->mCurrent->DepthFirstSuccessor(cursor->mSubtreeRoot);
    }
    return cursor;
  }

  [[nodiscard]] bool RefreshDepthLaneForSubtree(
    moho::CMauiControl* const subtreeRoot
  ) noexcept
  {
    bool depthChanged = false;
    CMauiDepthTraversalCursor traversalCursor{subtreeRoot, subtreeRoot};

    while (traversalCursor.mCurrent != nullptr) {
      moho::CMauiControl* const controlCursor = traversalCursor.mCurrent;
      if (controlCursor->IsHidden()) {
        (void)AdvanceDepthTraversalCursor(&traversalCursor);
        continue;
      }

      if (RefreshDepthLaneForControl(controlCursor)) {
        depthChanged = true;
      }

      (void)AdvanceDepthTraversalCursor(&traversalCursor);
    }

    return depthChanged;
  }
  void RebuildRenderedChildrenLane(
    moho::CMauiControl* const subtreeRoot
  )
  {
    subtreeRoot->mRenderedChildren.clear();

    for (moho::CMauiControl* controlCursor = subtreeRoot; controlCursor != nullptr;
         controlCursor = controlCursor->DepthFirstSuccessor(subtreeRoot)) {
      if (controlCursor->mInvisible) {
        continue;
      }

      subtreeRoot->mRenderedChildren.push_back(controlCursor);
    }
  }

  /**
   * Stable-sorts the rendered-child lane by each control's resolved depth.
   */
  void SortRenderedChildrenByDepth(
    fa::vector<moho::CMauiControl*>& renderedChildren
  )
  {
    moho::CMauiControl** const begin = renderedChildren.begin();
    moho::CMauiControl** const end = renderedChildren.end();
    if (begin == nullptr || begin == end) {
      return;
    }

    std::stable_sort(
      begin, end, [](const moho::CMauiControl* const lhs, const moho::CMauiControl* const rhs) noexcept -> bool {
      if (lhs == nullptr || rhs == nullptr) {
        return lhs != nullptr && rhs == nullptr;
      }

      return lhs->mDepth < rhs->mDepth;
    }
    );
  }

  /**
   * Wraps one control into one temporary weak-owner link and appends that
   * weak reference to the global input-capture stack.
   */
  void AddInputCaptureControl(
    moho::CMauiControl* const control
  )
  {
    // A null control is pushed too.
    const moho::WeakPtr<moho::CMauiControl> capture(control);
    sInputCapture.push_back(capture);
  }

  /**
   * Resolves one optional `CMauiControl` from Lua object payload; raises Lua errors for non-game-object or
   * incorrect-type payloads and returns null for destroyed objects.
   */
  [[nodiscard]]
  moho::CMauiControl* ResolveControlFromLuaObjectOptionalOrError(
    const LuaPlus::LuaObject& object,
    LuaPlus::LuaState* state
  )
  {
    constexpr const char* kExpectedGameObjectError = "A game object is required. (Did you use '.' where ':' belongs?)";
    constexpr const char* kIncorrectGameObjectTypeError =
      "Wrong type of game object.  (Did you call it using '.' instead of ':'?)";

    moho::CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(object);
    if (scriptObjectSlot == nullptr) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kExpectedGameObjectError);
      return nullptr;
    }

    moho::CScriptObject* const scriptObject = *scriptObjectSlot;
    if (scriptObject == nullptr) {
      return nullptr;
    }

    const scfa::RRef sourceRef = moho::SCR_MakeScriptObjectRef(scriptObject);
    const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<moho::CMauiControl>());
    if (!upcast.mObj) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
      return nullptr;
    }

    return static_cast<moho::CMauiControl*>(upcast.mObj);
  }

  /**
   * Logs one `OnHide` Lua callback exception into script-warning output.
   */
  void LogOnHideCallbackException(
    moho::CScriptObject* const scriptObject,
    const std::exception& exception
  ) noexcept
  {
    if (scriptObject == nullptr) {
      return;
    }

    const char* const message = exception.what() != nullptr ? exception.what() : "";
    scriptObject->LogScriptWarning(scriptObject, "OnHide", message);
  }

  /**
   * Logs one `IsScrollable` Lua callback exception into script-warning output.
   */
  void LogIsScrollableCallbackException(
    moho::CScriptObject* const scriptObject,
    const std::exception& exception
  ) noexcept
  {
    if (scriptObject == nullptr) {
      return;
    }

    const char* const message = exception.what() != nullptr ? exception.what() : "";
    scriptObject->LogScriptWarning(scriptObject, "IsScrollable", message);
  }
} // namespace

scfa::RType* moho::CMauiControl::sType = nullptr;

/**
 * Rebinds global focus owner and notifies previous focus owner through
 * `LosingKeyboardFocus()`.
 */
void moho::MAUI_SetKeyboardFocus(
  CMauiControl* const control,
  const bool blocksKeyDown
)
{
  // The previous owner is held through a weak link for the notification below:
  // the copy goes onto that control's weak chain, so if the callback destroys
  // it the control's drain empties the link rather than leaving it dangling,
  // and the copy's destructor takes it off the chain again.
  const WeakPtr<CMauiControl> previousFocus(Maui_CurrentFocusControl);
  Maui_CurrentFocusControl.ResetFromObject(control);
  Maui_ControlHasFocus = blocksKeyDown;

  // The notification is OnKeyboardFocusChange, not LosingKeyboardFocus;
  // CMauiControl has both.
  //
  // The difference is not cosmetic. This runs unconditionally on the previous
  // owner, including when the previous owner is the control being focused -
  // which is the normal case, because a click on an edit box focuses it once
  // through the Lua binding and again from CMauiEdit::HandleClickEvent.
  // CMauiEdit overrides LosingKeyboardFocus to abandon focus, so calling that
  // one made the second acquire immediately clear the focus it had just set,
  // and every keystroke then found no focus control and went nowhere.
  if (CMauiControl* const previousOwner = previousFocus.GetObjectPtr(); previousOwner != nullptr) {
    previousOwner->OnKeyboardFocusChange();
  }
  // Added in our engine implementation (the Android client): the window learns whether an edit box
  // took the keyboard.
  MAUI_UpdateTyping(true);
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlDestroyL`.
 */
int moho::cfunc_CMauiControlDestroy(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlDestroyL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:Destroy()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlDestroy_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "Destroy",
    &moho::cfunc_CMauiControlDestroy,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlDestroyHelpText
  );
  return &binder;
}

/**
 * Resolves optional `CMauiControl`, blocks root-frame destruction, and
 * destroys non-root controls.
 */
int moho::cfunc_CMauiControlDestroyL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlDestroyHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = ResolveControlFromLuaObjectOptionalOrError(controlObject, state);
  if (control != nullptr) {
    if (control == control->mRootFrame) {
      LuaPlus::LuaState::Error(state, "The root frame cannot be destroyed");
    }
    control->Destroy();
  }

  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlGetParentL`.
 */
int moho::cfunc_CMauiControlGetParent(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlGetParentL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:GetParent()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlGetParent_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetParent",
    &moho::cfunc_CMauiControlGetParent,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlGetParentHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl`, pushes parent control object when available, and
 * pushes `nil` otherwise.
 */
int moho::cfunc_CMauiControlGetParentL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlGetParentHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  CMauiControl* const parent = control->GetParent();
  if (parent != nullptr) {
    parent->mLuaObj.PushStack(state);
  } else {
    lua_pushnil(state->m_state);
    (void)lua_gettop(state->m_state);
  }
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlClearChildrenL`.
 */
int moho::cfunc_CMauiControlClearChildren(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlClearChildrenL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:ClearChildren()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlClearChildren_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "ClearChildren",
    &moho::cfunc_CMauiControlClearChildren,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlClearChildrenHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` and clears all child controls.
 */
int moho::cfunc_CMauiControlClearChildrenL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlClearChildrenHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);
  control->ClearChildren();

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlSetParentL`.
 */
int moho::cfunc_CMauiControlSetParent(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlSetParentL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:SetParent(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlSetParent_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetParent",
    &moho::cfunc_CMauiControlSetParent,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlSetParentHelpText
  );
  return &binder;
}

/**
 * Reads `CMauiControl` + parent control args, updates parent ownership, and
 * returns the control object lane.
 */
int moho::cfunc_CMauiControlSetParentL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiControlSetParentHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  LuaPlus::LuaObject parentObject(LuaPlus::LuaStackObject(state, 2));
  CMauiControl* const parentControl = SCR_FromLua_CMauiControl(parentObject, state);
  control->SetParent(parentControl);

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlDisableHitTestL`.
 */
int moho::cfunc_CMauiControlDisableHitTest(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlDisableHitTestL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:DisableHitTest([recursive])` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlDisableHitTest_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "DisableHitTest",
    &moho::cfunc_CMauiControlDisableHitTest,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlDisableHitTestHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` plus optional recursion boolean and disables hit
 * testing.
 */
int moho::cfunc_CMauiControlDisableHitTestL(
  LuaPlus::LuaState* const state
)
{
  const int argumentCount = lua_gettop(state->m_state);
  if (argumentCount < 1 || argumentCount > 2) {
    LuaPlus::LuaState::Error(
      state,
      "%s\n  accepts %d to %d arguments, but received %d",
      kCMauiControlDisableHitTestHelpText,
      1,
      2,
      argumentCount
    );
  }

  lua_settop(state->m_state, 2);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  bool applyChildren = false;
  if (lua_type(state->m_state, 2) != LUA_TNIL) {
    LuaPlus::LuaStackObject recursiveArg(state, 2);
    applyChildren = LuaPlus::LuaStackObject::GetBoolean(&recursiveArg);
  }

  control->DisableHitTest(true, applyChildren);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlEnableHitTestL`.
 */
int moho::cfunc_CMauiControlEnableHitTest(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlEnableHitTestL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:EnableHitTest([recursive])` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlEnableHitTest_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "EnableHitTest",
    &moho::cfunc_CMauiControlEnableHitTest,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlEnableHitTestHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` plus optional recursion boolean and enables hit
 * testing.
 */
int moho::cfunc_CMauiControlEnableHitTestL(
  LuaPlus::LuaState* const state
)
{
  const int argumentCount = lua_gettop(state->m_state);
  if (argumentCount < 1 || argumentCount > 2) {
    LuaPlus::LuaState::Error(
      state,
      "%s\n  accepts %d to %d arguments, but received %d",
      kCMauiControlEnableHitTestHelpText,
      1,
      2,
      argumentCount
    );
  }

  lua_settop(state->m_state, 2);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  bool applyChildren = false;
  if (lua_type(state->m_state, 2) != LUA_TNIL) {
    LuaPlus::LuaStackObject recursiveArg(state, 2);
    applyChildren = LuaPlus::LuaStackObject::GetBoolean(&recursiveArg);
  }

  control->DisableHitTest(false, applyChildren);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlIsHitTestDisabledL`.
 */
int moho::cfunc_CMauiControlIsHitTestDisabled(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlIsHitTestDisabledL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:IsHitTestDisabled()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlIsHitTestDisabled_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "IsHitTestDisabled",
    &moho::cfunc_CMauiControlIsHitTestDisabled,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlIsHitTestDisabledHelpText
  );
  return &binder;
}

/**
 * Reads one control and pushes `IsHitTestDisabled()` boolean result.
 */
int moho::cfunc_CMauiControlIsHitTestDisabledL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlIsHitTestDisabledHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  lua_pushboolean(state->m_state, control->IsHitTestDisabled());
  (void)lua_gettop(state->m_state);
  return 1;
}

int moho::cfunc_CMauiControlSetClip(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlSetClipL(ResolveBindingState(luaContext));
}

moho::CScrLuaInitForm* moho::func_CMauiControlSetClip_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetClip",
    &moho::cfunc_CMauiControlSetClip,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlSetClipHelpText
  );
  return &binder;
}

int moho::cfunc_CMauiControlSetClipL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiControlSetClipHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);
  LuaPlus::LuaStackObject clipArg(state, 2);
  const bool clipChildren = LuaPlus::LuaStackObject::GetBoolean(&clipArg);

  control->SetClip(clipChildren);
  return 0;
}

int moho::cfunc_CMauiControlGetClip(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlGetClipL(ResolveBindingState(luaContext));
}

moho::CScrLuaInitForm* moho::func_CMauiControlGetClip_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetClip",
    &moho::cfunc_CMauiControlGetClip,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlGetClipHelpText
  );
  return &binder;
}

int moho::cfunc_CMauiControlGetClipL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlGetClipHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  lua_pushboolean(state->m_state, control->GetClip() ? 1 : 0);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CMauiControlHideL`.
 */
int moho::cfunc_CMauiControlHide(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlHideL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:Hide()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlHide_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "Hide",
    &moho::cfunc_CMauiControlHide,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlHideHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` and sets hidden-state to `true`.
 */
int moho::cfunc_CMauiControlHideL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlHideHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);
  control->SetHiddenByScript(true);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CMauiControlShowL`.
 */
int moho::cfunc_CMauiControlShow(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlShowL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:Show()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlShow_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "Show",
    &moho::cfunc_CMauiControlShow,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlShowHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` and sets hidden-state to `false`.
 */
int moho::cfunc_CMauiControlShowL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlShowHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);
  control->SetHiddenByScript(false);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlSetHiddenL`.
 */
int moho::cfunc_CMauiControlSetHidden(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlSetHiddenL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:SetHidden(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlSetHidden_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetHidden",
    &moho::cfunc_CMauiControlSetHidden,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlSetHiddenHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` plus boolean hidden lane and applies it.
 */
int moho::cfunc_CMauiControlSetHiddenL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiControlSetHiddenHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  LuaPlus::LuaStackObject hiddenArg(state, 2);
  const bool hidden = LuaPlus::LuaStackObject::GetBoolean(&hiddenArg);
  control->SetHiddenByScript(hidden);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlIsHiddenL`.
 */
int moho::cfunc_CMauiControlIsHidden(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlIsHiddenL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:IsHidden()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlIsHidden_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "IsHidden",
    &moho::cfunc_CMauiControlIsHidden,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlIsHiddenHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` and pushes its hidden-state to Lua.
 */
int moho::cfunc_CMauiControlIsHiddenL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlIsHiddenHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  lua_pushboolean(state->m_state, control->IsHidden());
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlGetRenderPassL`.
 */
int moho::cfunc_CMauiControlGetRenderPass(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlGetRenderPassL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:GetRenderPass()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlGetRenderPass_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetRenderPass",
    &moho::cfunc_CMauiControlGetRenderPass,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlGetRenderPassHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` and pushes its render-pass lane to Lua.
 */
int moho::cfunc_CMauiControlGetRenderPassL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlGetRenderPassHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  lua_pushnumber(state->m_state, static_cast<float>(control->GetRenderPass()));
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlSetRenderPassL`.
 */
int moho::cfunc_CMauiControlSetRenderPass(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlSetRenderPassL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:SetRenderPass(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlSetRenderPass_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetRenderPass",
    &moho::cfunc_CMauiControlSetRenderPass,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlSetRenderPassHelpText
  );
  return &binder;
}

/**
 * Added in our engine implementation: `CMauiControl:SetKeepHidden(keep)`.
 */
int moho::cfunc_CMauiControlSetKeepHidden(
  lua_State* const luaContext
)
{
  LuaPlus::LuaState* const state = ResolveBindingState(luaContext);
  SCR_ExpectExactArgs(state, 2, "Control:SetKeepHidden(keep)");
  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  SCR_FromLua_CMauiControl(controlObject, state)->SetKeepsHidden(lua_toboolean(state->m_state, 2) != 0);
  return 0;
}

/**
 * Added in our engine implementation: publishes the `CMauiControl:SetKeepHidden(keep)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlSetKeepHidden_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SCR_UserLuaInitSet(),
    "SetKeepHidden",
    &moho::cfunc_CMauiControlSetKeepHidden,
    &CScrLuaMetatableFactory<CMauiControl>::Instance(),
    "CMauiControl",
    "Control:SetKeepHidden(keep) - true: showing the parent leaves this control hidden when a script hid it, and "
    "showing this control while its parent is hidden lets it appear together with the parent"
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` plus integer render-pass lane from Lua and stores
 * it into the control runtime view.
 */
int moho::cfunc_CMauiControlSetRenderPassL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiControlSetRenderPassHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  LuaPlus::LuaStackObject renderPassArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&renderPassArg, "integer");
  }

  control->SetRenderPass(static_cast<std::int32_t>(lua_tonumber(state->m_state, 2)));
  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Added in our engine implementation.
 */
int moho::cfunc_CMauiControlSetDrawApart(
  lua_State* const luaContext
)
{
  LuaPlus::LuaState* const state = ResolveBindingState(luaContext);
  SCR_ExpectExactArgs(state, 2, "Control:SetDrawApart(apart)");
  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  SCR_FromLua_CMauiControl(controlObject, state)->SetDrawApart(lua_toboolean(state->m_state, 2) != 0);
  lua_settop(state->m_state, 1);
  return 1;
}

moho::CScrLuaInitForm* moho::func_CMauiControlSetDrawApart_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetDrawApart",
    &moho::cfunc_CMauiControlSetDrawApart,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    "Control:SetDrawApart(apart) - true: a new draw begins with this control. For one that changes often, so that what "
    "is drawn before it can stay the last frame's (ui_DrawApart)"
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlGetNameL`.
 */
int moho::cfunc_CMauiControlGetName(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlGetNameL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:GetName()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlGetName_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetName",
    &moho::cfunc_CMauiControlGetName,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlGetNameHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` and pushes its debug-name lane to Lua.
 */
int moho::cfunc_CMauiControlGetNameL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlGetNameHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  const fa::string debugName = control->GetDebugName();
  lua_pushstring(state->m_state, debugName.c_str());
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlSetNameL`.
 */
int moho::cfunc_CMauiControlSetName(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlSetNameL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:SetName(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlSetName_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetName",
    &moho::cfunc_CMauiControlSetName,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlSetNameHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` plus debug-name string from Lua and stores it in
 * the control debug-name lane.
 */
int moho::cfunc_CMauiControlSetNameL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiControlSetNameHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  LuaPlus::LuaStackObject nameArg(state, 2);
  const char* debugName = lua_tostring(state->m_state, 2);
  if (debugName == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&nameArg, "string");
    debugName = "";
  }

  control->SetDebugName(fa::string(debugName));
  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CMauiControlDumpL`.
 */
int moho::cfunc_CMauiControlDump(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlDumpL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:Dump()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlDump_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "Dump",
    &moho::cfunc_CMauiControlDump,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlDumpHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl`, invokes `Dump()`, and returns the original control
 * object.
 */
int moho::cfunc_CMauiControlDumpL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlDumpHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);
  control->Dump();

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlGetCurrentFocusControlL`.
 */
int moho::cfunc_CMauiControlGetCurrentFocusControl(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlGetCurrentFocusControlL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:GetCurrentFocusControl()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlGetCurrentFocusControl_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetCurrentFocusControl",
    &moho::cfunc_CMauiControlGetCurrentFocusControl,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlGetCurrentFocusControlHelpText
  );
  return &binder;
}

/**
 * Pushes the currently focused control Lua object, or `nil` when no control
 * currently owns keyboard focus.
 */
int moho::cfunc_CMauiControlGetCurrentFocusControlL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlGetCurrentFocusControlHelpText);

  CMauiControl* const focusedControl = Maui_CurrentFocusControl.GetObjectPtr();
  if (focusedControl != nullptr) {
    focusedControl->mLuaObj.PushStack(state);
    return 1;
  }

  lua_pushnil(state->m_state);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlAcquireKeyboardFocusL`.
 */
int moho::cfunc_CMauiControlAcquireKeyboardFocus(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlAcquireKeyboardFocusL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:AcquireKeyboardFocus(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlAcquireKeyboardFocus_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "AcquireKeyboardFocus",
    &moho::cfunc_CMauiControlAcquireKeyboardFocus,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlAcquireKeyboardFocusHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` plus boolean `blocksKeyDown` lane and forwards to
 * `CMauiControl::AcquireKeyboardFocus`.
 */
int moho::cfunc_CMauiControlAcquireKeyboardFocusL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiControlAcquireKeyboardFocusHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  LuaPlus::LuaStackObject blocksKeyDownArg(state, 2);
  const bool blocksKeyDown = LuaPlus::LuaStackObject::GetBoolean(&blocksKeyDownArg);
  control->AcquireKeyboardFocus(blocksKeyDown);

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlAbandonKeyboardFocusL`.
 */
int moho::cfunc_CMauiControlAbandonKeyboardFocus(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlAbandonKeyboardFocusL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:AbandonKeyboardFocus()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlAbandonKeyboardFocus_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "AbandonKeyboardFocus",
    &moho::cfunc_CMauiControlAbandonKeyboardFocus,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlAbandonKeyboardFocusHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` and forwards to
 * `CMauiControl::AbandonKeyboardFocus`.
 */
int moho::cfunc_CMauiControlAbandonKeyboardFocusL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlAbandonKeyboardFocusHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);
  control->AbandonKeyboardFocus();

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlNeedsFrameUpdateL`.
 */
int moho::cfunc_CMauiControlNeedsFrameUpdate(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlNeedsFrameUpdateL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:NeedsFrameUpdate()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlNeedsFrameUpdate_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "NeedsFrameUpdate",
    &moho::cfunc_CMauiControlNeedsFrameUpdate,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlNeedsFrameUpdateHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` and pushes its frame-update flag lane to Lua.
 */
int moho::cfunc_CMauiControlNeedsFrameUpdateL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlNeedsFrameUpdateHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  lua_pushboolean(state->m_state, control->NeedsFrameUpdate());
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlSetNeedsFrameUpdateL`.
 */
int moho::cfunc_CMauiControlSetNeedsFrameUpdate(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlSetNeedsFrameUpdateL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:SetNeedsFrameUpdate(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlSetNeedsFrameUpdate_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetNeedsFrameUpdate",
    &moho::cfunc_CMauiControlSetNeedsFrameUpdate,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlSetNeedsFrameUpdateHelpText
  );
  return &binder;
}

/**
 * Resolves optional `CMauiControl` plus one boolean lane and updates the
 * control frame-update flag.
 */
int moho::cfunc_CMauiControlSetNeedsFrameUpdateL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiControlSetNeedsFrameUpdateHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = ResolveControlFromLuaObjectOptionalOrError(controlObject, state);
  if (control != nullptr) {
    LuaPlus::LuaStackObject needsUpdateArg(state, 2);
    const bool needsUpdate = LuaPlus::LuaStackObject::GetBoolean(&needsUpdateArg);
    control->SetNeedsFrameUpdate(needsUpdate);
  }

  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlGetRootFrameL`.
 */
int moho::cfunc_CMauiControlGetRootFrame(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlGetRootFrameL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:GetRootFrame()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlGetRootFrame_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetRootFrame",
    &moho::cfunc_CMauiControlGetRootFrame,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlGetRootFrameHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` and pushes root-frame Lua object lane.
 */
int moho::cfunc_CMauiControlGetRootFrameL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlGetRootFrameHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);
  CMauiFrame* const rootFrame = control->GetRootFrame();
  (static_cast<CMauiControl*>(rootFrame))->mLuaObj.PushStack(state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlSetAlphaL`.
 */
int moho::cfunc_CMauiControlSetAlpha(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlSetAlphaL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:SetAlpha(alpha[, children])` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlSetAlpha_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetAlpha",
    &moho::cfunc_CMauiControlSetAlpha,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlSetAlphaHelpText
  );
  return &binder;
}

/**
 * Reads alpha (and optional recursive flag) and updates one control or its
 * full descendant closure alpha lanes.
 */
int moho::cfunc_CMauiControlSetAlphaL(
  LuaPlus::LuaState* const state
)
{
  const int argumentCount = lua_gettop(state->m_state);
  if (argumentCount < 2 || argumentCount > 3) {
    LuaPlus::LuaState::Error(
      state, "%s\n  accepts %d to %d arguments, but received %d", kCMauiControlSetAlphaHelpText, 2, 3, argumentCount
    );
  }

  lua_settop(state->m_state, 3);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  LuaPlus::LuaStackObject alphaArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&alphaArg, "number");
  }

  float alpha = static_cast<float>(lua_tonumber(state->m_state, 2));
  if (alpha < 0.0f) {
    const fa::string debugName = control->GetDebugName();
    scfa::Warnf(kCMauiControlNegativeAlphaWarning, static_cast<int>(alpha), debugName.c_str());
    alpha = 0.0f;
  } else if (alpha > 1.0f) {
    const fa::string debugName = control->GetDebugName();
    scfa::Warnf(kCMauiControlAboveOneAlphaWarning, static_cast<int>(alpha), debugName.c_str());
  }

  const float scaledAlpha = 255.0f * alpha;
  const std::uint32_t alphaByte = scaledAlpha >= 255.0f ? 0xFFu : static_cast<std::uint32_t>(scaledAlpha);
  const auto applyAlpha = [alpha, alphaByte](CMauiControl& target) {
    const std::uint32_t vertexAlpha = (target.mVertexAlpha & 0x00FFFFFFu) | (alphaByte << 24);
    if (target.mAlpha != alpha || target.mVertexAlpha != vertexAlpha) {
      target.LookChanged();
    }
    target.mAlpha = alpha;
    target.mVertexAlpha = vertexAlpha;
  };

  if (lua_toboolean(state->m_state, 3) != 0) {
    for (CMauiControl* traversalCursor = control; traversalCursor != nullptr;
         traversalCursor = traversalCursor->DepthFirstSuccessor(control)) {
      applyAlpha(*traversalCursor);
    }
  } else {
    applyAlpha(*control);
  }

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlGetAlphaL`.
 */
int moho::cfunc_CMauiControlGetAlpha(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlGetAlphaL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:GetAlpha()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlGetAlpha_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetAlpha",
    &moho::cfunc_CMauiControlGetAlpha,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlGetAlphaHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiControl` and pushes current alpha lane to Lua.
 */
int moho::cfunc_CMauiControlGetAlphaL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiControlGetAlphaHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  lua_pushnumber(state->m_state, control->GetAlpha());
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlApplyFunctionL`.
 */
int moho::cfunc_CMauiControlApplyFunction(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlApplyFunctionL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:ApplyFunction(func)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlApplyFunction_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "ApplyFunction",
    &moho::cfunc_CMauiControlApplyFunction,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlApplyFunctionHelpText
  );
  return &binder;
}

/**
 * Reads one control plus Lua function object and applies it to control +
 * direct children.
 */
int moho::cfunc_CMauiControlApplyFunctionL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiControlApplyFunctionHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  LuaPlus::LuaObject functionObject(LuaPlus::LuaStackObject(state, 2));
  control->ApplyFunction(functionObject);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiControlHitTestL`.
 */
int moho::cfunc_CMauiControlHitTest(
  lua_State* const luaContext
)
{
  return cfunc_CMauiControlHitTestL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiControl:HitTest(x, y)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiControlHitTest_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "HitTest",
    &moho::cfunc_CMauiControlHitTest,
    &moho::CScrLuaMetatableFactory<moho::CMauiControl>::Instance(),
    "CMauiControl",
    kCMauiControlHitTestHelpText
  );
  return &binder;
}

/**
 * Reads one control plus `(x,y)` numeric lanes and pushes hit-test result.
 */
int moho::cfunc_CMauiControlHitTestL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 3, kCMauiControlHitTestHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);

  LuaPlus::LuaStackObject yArg(state, 3);
  if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&yArg, "number");
  }
  const float y = static_cast<float>(lua_tonumber(state->m_state, 3));

  LuaPlus::LuaStackObject xArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&xArg, "number");
  }
  const float x = static_cast<float>(lua_tonumber(state->m_state, 2));

  lua_pushboolean(state->m_state, control->HitTest(x, y) ? 1 : 0);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_GetFrontEndDataL`.
 */
int moho::cfunc_GetFrontEndData(
  lua_State* const luaContext
)
{
  return cfunc_GetFrontEndDataL(ResolveBindingState(luaContext));
}

/**
 * Publishes the global `GetFrontEndData(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_GetFrontEndData_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetFrontEndData",
    &moho::cfunc_GetFrontEndData,
    nullptr,
    "<global>",
    kGetFrontEndDataHelpText
  );
  return &binder;
}

/**
 * Resolves one key from caller Lua state against user-state `FrontEndData`
 * and pushes the copied lookup result back to caller state.
 */
int moho::cfunc_GetFrontEndDataL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kGetFrontEndDataHelpText);

  LuaPlus::LuaState* const userState = USER_GetLuaState();
  LuaPlus::LuaObject frontEndData = userState->GetGlobals()["FrontEndData"];

  const LuaPlus::LuaObject keyObject(LuaPlus::LuaStackObject(state, 1));
  const LuaPlus::LuaObject keyOnUserState = SCR_Copy(keyObject, userState);
  const LuaPlus::LuaObject valueOnUserState = frontEndData.GetByObject(keyOnUserState);
  LuaPlus::LuaObject valueOnCallerState = SCR_Copy(valueOnUserState, state);
  valueOnCallerState.PushStack(state);
  return 1;
}

/**
 * Returns cached reflection type for `CMauiControl`, resolving via RTTI on
 * first use.
 */
scfa::RType* moho::CMauiControl::StaticGetClass()
{
  if (!sType) {
    sType = scfa::LookupRType(typeid(CMauiControl));
  }
  return sType;
}

/**
 * Initializes one control root lane from Lua object + parent, builds lazy-var wrappers for layout fields, links into
 * parent child-list when present, and binds Lua field aliases (`Left/Right/Top/Bottom/Width/Height/Depth`).
 */
moho::CMauiControl::CMauiControl(
  LuaPlus::LuaObject* const luaObject,
  CMauiControl* const parent,
  fa::string controlKind
)
  : CScriptObject()
  , TDatListItem<CMauiControl, void>()
  , mParent(parent)
  , mChildrenList()
  , mLeftLV(LuaStateOf(luaObject))
  , mRightLV(LuaStateOf(luaObject))
  , mTopLV(LuaStateOf(luaObject))
  , mBottomLV(LuaStateOf(luaObject))
  , mWidthLV(LuaStateOf(luaObject))
  , mHeightLV(LuaStateOf(luaObject))
  , mDepthLV(LuaStateOf(luaObject))
  , mDepth(0.0f)
  , mRenderedChildren()
  , mInvalidated(true)
  , mDisableHitTest(false)
  , mIsHidden(false)
  , mNeedsFrameUpdate(false)
  , mInvisible(false)
  , mAlpha(1.0f)
  , mVertexAlpha(0xFFFFFFFFu)
  , mRenderPass(0)
  , mRootFrame(nullptr)
  , mDebugName()
  , mClipChildren(false)
{
  mDebugName = controlKind;

  if (luaObject != nullptr) {
    SetLuaObject(*luaObject);
  }

  if (parent != nullptr) {
    ListLinkBefore(static_cast<CMauiControlListNode*>(&parent->mChildrenList));
    SetHidden(parent->IsHidden());
    // Added in our engine implementation: a child made while its parent's hide transition runs fades out with it.
    mLeaving = parent->mLeaving;

    mRenderPass = parent->mRenderPass;
    mRootFrame = parent->mRootFrame;
    UI_ShownListControlAdded(mRootFrame); // Added in our engine implementation (UiShownList.h)
    UI_FrameListStale();                  // Added in our engine implementation (UiFrameList.h)
  }

  LuaPlus::LuaObject& controlLuaObject = mLuaObj;
  controlLuaObject.SetObject("Left", &mLeftLV);
  controlLuaObject.SetObject("Right", &mRightLV);
  controlLuaObject.SetObject("Top", &mTopLV);
  controlLuaObject.SetObject("Bottom", &mBottomLV);
  controlLuaObject.SetObject("Width", &mWidthLV);
  controlLuaObject.SetObject("Height", &mHeightLV);
  controlLuaObject.SetObject("Depth", &mDepthLV);

  mDepth = CScriptLazyVar_float::GetValue(&mDepthLV);
  if (mRenderedChildren.begin() != mRenderedChildren.end()) {
    mRenderedChildren.clear();
  }
}

/**
 * Invalidates parent ownership, destroys/unlinks child controls, tears down
 * control runtime lanes, then destroys embedded script-object state.
 */
moho::CMauiControl::~CMauiControl()
{
  // Empty every weak link aimed at this control - the focus and mouse-over
  // links, and the one the mouse dispatcher keeps on its stack while script
  // runs - before the children go. ~CScriptObject drains the same chain;
  // draining here as well is deliberate. Script can destroy the control it is
  // being dispatched to (the splash screen does on the click that leaves it),
  // and the children's destructors run before ~CScriptObject would get to it.
  DetachAllWeakReferences();

  // FAF community binary-patch addition: forget this control's custom-render
  // flag (kept in a side table, see SetCustomRender), so a control allocated
  // at the same address later does not inherit it.
  SetCustomRender(false);

  // And drop any input-capture entry naming this control. The capture stack is
  // the hit-test root - ResolveTopInputCaptureControl feeds GetTopmostControl -
  // so an entry left behind after the control dies makes the next mouse event
  // walk a freed control tree and dispatch to whatever the reused memory looks
  // like. The splash screen reaches this: it captures its screen group, and
  // the group is destroyed on the click that leaves the splash.
  func_RemoveInputCapture(this);
  SetClip(false);

  // Added in our engine implementation: no transition may name this control once it is gone.
  UI_ForgetTransitions(this);
  UI_QuietFramesForget(*this);
  UI_FrameListStale();

  mInvalidated = true;

  if (CMauiControl* const parentControl = mParent; parentControl != nullptr) {
    parentControl->Invalidate();
  }

  CMauiControlListNode* const childSentinel = static_cast<CMauiControlListNode*>(&mChildrenList);
  while (childSentinel->mNext != childSentinel) {
    CMauiControlListNode* const childNode = childSentinel->mPrev;
    childNode->ListUnlink();
    if (CMauiControl* const childControl = ControlFromParentListNode(childNode); childControl != nullptr) {
      delete childControl;
    }
  }

  // `mDebugName` and `mRenderedChildren` are destroyed by the compiler after
  // this body. The lazy vars are still raw storage (`CScriptLazyVar_float`),
  // so their Lua objects are released by hand, last-declared first.

  // `mChildrenList` and this control's own parent-list link unlink in their own
  // destructors, then ~CScriptObject() runs: CMauiControl derives from it for
  // real, so the compiler chains the base destructor.
}

/**
 * Returns writable reference to the left-edge lazy-var lane.
 */
moho::CScriptLazyVar_float& moho::CMauiControl::Left()
{
  return mLeftLV;
}

/**
 * Updates frame-update-needed flag lane.
 */
void moho::CMauiControl::SetNeedsFrameUpdate(
  const bool needsFrameUpdate
)
{
  if (mNeedsFrameUpdate != needsFrameUpdate) {
    mNeedsFrameUpdate = needsFrameUpdate;
    UI_FrameListStale(); // Added in our engine implementation (UiFrameList.h)
  }
}

/**
 * Returns owning parent control lane.
 */
moho::CMauiControl* moho::CMauiControl::GetParent() const
{
  return mParent;
}

/**
 * Returns cached root-frame owner lane.
 */
moho::CMauiFrame* moho::CMauiControl::GetRootFrame()
{
  return static_cast<CMauiFrame*>(mRootFrame);
}

/**
 * Replaces the input ARGB alpha channel with this control's current alpha lane
 * while preserving RGB channels.
 */
std::uint32_t moho::CMauiControl::AdjustARGBAlpha(
  const std::uint32_t color
)
{
  const float alpha = mAlpha;
  const std::int32_t alphaByteLane = static_cast<std::int32_t>(alpha * -255.0f);
  return (color & 0x00FFFFFFu) - (static_cast<std::uint32_t>(alphaByteLane) << 24u);
}

/**
 * Returns current alpha lane used by control rendering.
 */
float moho::CMauiControl::GetAlpha()
{
  return mAlpha;
}

/**
 * Updates integer render-pass lane.
 */
void moho::CMauiControl::SetRenderPass(
  const std::int32_t renderPass
)
{
  if (mRenderPass != renderPass) {
    UI_KeptBlocksStale();
    UI_ShownListStale();
  }
  mRenderPass = renderPass;
}

/**
 * Returns integer render-pass lane.
 */
std::int32_t moho::CMauiControl::GetRenderPass()
{
  return mRenderPass;
}
namespace
{
  /**
   * Controls are never destroyed from more than one thread at a time in this engine, matching every other MAUI
   * runtime-view lookup in this file.
   */
  std::map<const moho::CMauiControl*, bool>& CustomRenderEnabledMap()
  {
    static std::map<const moho::CMauiControl*, bool> map;
    return map;
  }
} // namespace

void moho::CMauiControl::SetCustomRender(
  const bool enabled
)
{
  if (GetCustomRender() != enabled) {
    UI_KeptBlocksStale();
  }
  if (enabled) {
    CustomRenderEnabledMap()[this] = true;
  } else {
    CustomRenderEnabledMap().erase(this);
  }
}

bool moho::CMauiControl::GetCustomRender() const
{
  const auto& map = CustomRenderEnabledMap();
  const auto it = map.find(this);
  return it != map.end() && it->second;
}

/**
 * Returns current frame-update-needed flag lane.
 */
bool moho::CMauiControl::NeedsFrameUpdate()
{
  return mNeedsFrameUpdate;
}

/**
 * Marks this control and its parent chain as invalidated.
 */
void moho::CMauiControl::Invalidate()
{
  CMauiControl* controlCursor = this;
  while (controlCursor != nullptr) {
    controlCursor->mInvalidated = true;
    controlCursor = controlCursor->mParent;
  }
}

/**
 * Reparents this control into a new parent-child intrusive list lane and
 * invalidates affected controls.
 */
void moho::CMauiControl::SetParent(
  CMauiControl* const newParent
)
{
  CMauiControl* const currentParent = mParent;
  if (newParent == currentParent) {
    return;
  }

  mInvalidated = true;
  if (currentParent != nullptr) {
    currentParent->Invalidate();
  }

  UI_FrameListStale(); // Added in our engine implementation (UiFrameList.h)
  ListUnlink();
  mParent = newParent;

  if (newParent != nullptr) {
    ListLinkBefore(&newParent->mChildrenList);
    Invalidate();
  }
  // Added in our engine implementation: out of a fading parent, a hidden control is no longer drawn by its fade.
  UI_OnReparented(this);
}

/**
 * Invokes script callback `OnInit` on this control object.
 */
void moho::CMauiControl::DoInit()
{
  (void)RunScript("OnInit");
}

/**
 * Marks this control invalid/invisible, detaches parent ownership, moves the control into the root-frame
 * deleted-control list, dispatches `OnDestroy`, and destroys all direct/indirect children.
 */
void moho::CMauiControl::Destroy()
{
  // Added in our engine implementation: the drag this control owns ends with it. Its callbacks would reach dead
  // controls, so none runs.
  if (sCurrentDraggerOwner.GetObjectPtr() == this) {
    UI_ClearCurrentDragger();
  }

  CMauiControl* const parentControl = mParent;

  mInvalidated = true;
  if (parentControl != nullptr) {
    parentControl->Invalidate();
  }

  CMauiFrame* const rootFrame = static_cast<CMauiFrame*>(mRootFrame);
  mInvisible = true;
  mParent = nullptr;
  UI_FrameListStale(); // Added in our engine implementation (UiFrameList.h)

  if (this != rootFrame) {
    ListLinkBefore(static_cast<CMauiControlListNode*>(&rootFrame->mDeletedControlList));
  }

  SetClip(false);
  (void)RunScript("OnDestroy");
  ClearChildren();
}

/**
 * Unlinks direct children one by one and dispatches virtual destroy on each.
 */
void moho::CMauiControl::ClearChildren()
{
  CMauiControlListNode* const sentinel = static_cast<CMauiControlListNode*>(&mChildrenList);

  while (sentinel->mNext != sentinel) {
    CMauiControlListNode* const childNode = sentinel->mNext;
    childNode->ListUnlink();
    if (CMauiControl* const childControl = ControlFromParentListNode(childNode); childControl != nullptr) {
      childControl->Destroy();
    }
  }
}

/**
 * Refreshes depth lanes for visible controls in this subtree and, when depth
 * changed or invalidated, rebuilds + depth-sorts the rendered-children lane.
 */
void moho::CMauiControl::Render()
{
  // Added in our engine implementation (ui_DepthDirty): it needs the layout cache, whose change hook queues the
  // controls; changes made while either was off were not queued, so every root reads all its controls once
  const bool depthDirty = ui_DepthDirty && ui_LayoutCache;
  if (!depthDirty && !gDepthClean.empty()) {
    gDepthClean.clear();
    gDepthQueue.clear();
  }
  if (mInvisible) {
    return;
  }

  // the shown controls kept from the last frames are the set the walk below refreshes (it skips hidden ones)
  bool depthChanged = false;
  const bool walkAll = UI_ShownListTakeWalk(this);
  if (const std::vector<CMauiControl*>* const shown = walkAll ? nullptr : UI_ShownList(this); shown != nullptr) {
    // Added in our engine implementation (ui_DepthDirty): while the shown list is the one the last full refresh read,
    // only the shown controls whose layout Lua changed since, and those whose layout can't be cached, are read again.
    DepthClean* const clean = depthDirty ? &gDepthClean[this] : nullptr;
    const std::uint64_t generation = UI_ShownListGeneration(this);
    const std::uint64_t epoch = gDepthEpoch;
    ++gDepthRefreshes;
    if (clean != nullptr && clean->clean && clean->shownGeneration == generation && clean->epoch == epoch) {
      thread_local std::vector<CMauiControl*> queued;
      queued.clear();
      TakeQueued(this, &queued);
      SCFA_PROFILE_COUNT("ui.depth.queued", queued.size());
      SCFA_PROFILE_COUNT("ui.depth.uncached", clean->uncached.size());
      // the shown controls whose layout can't be cached are read every frame, as the full walk reads them
      for (CMauiControl* const control : clean->uncached) {
        if (RefreshDepthLaneForControl(control)) {
          depthChanged = true;
        }
      }
      for (CMauiControl* const control : queued) {
        if (control->IsHidden()) {
          continue;
        }
        const std::uint64_t uncachedBefore = gLayoutUncachedReads;
        if (RefreshDepthLaneForControl(control)) {
          depthChanged = true;
        }
        if (
          gLayoutUncachedReads != uncachedBefore &&
          std::find(clean->uncached.begin(), clean->uncached.end(), control) == clean->uncached.end()
        ) {
          clean->uncached.push_back(control);
        }
      }
      if (ui_DepthDirtyVerify) {
        // the check: every shown control read as the full walk reads it; none may differ from the refresh above
        for (CMauiControl* const control : *shown) {
          if (control->IsHidden()) {
            continue;
          }
          if (const float depth = control->Layout(kLayoutDepth); depth != control->mDepth) {
            SCFA_PROFILE_COUNT("ui.depth.missed", 1);
            if (gDepthMissedWarnings < 20) {
              ++gDepthMissedWarnings;
              scfa::Warnf("ui_DepthDirtyVerify: a control's depth %f was kept as %f", depth, control->mDepth);
            }
          }
        }
      }
    } else {
      TakeQueued(this, nullptr);
      SCFA_PROFILE_COUNT("ui.depth.full", 1);
      if (clean != nullptr) {
        clean->uncached.clear();
      }
      for (CMauiControl* const control : *shown) {
        if (control->IsHidden()) {
          continue; // drawn while its hide transition runs: its depth stays, as the walk leaves a hidden control's
        }
        const std::uint64_t uncachedBefore = gLayoutUncachedReads;
        if (RefreshDepthLaneForControl(control)) {
          depthChanged = true;
        }
        if (clean != nullptr && gLayoutUncachedReads != uncachedBefore) {
          clean->uncached.push_back(control);
        }
      }
      if (clean != nullptr) {
        clean->clean = true;
        clean->shownGeneration = generation;
        clean->epoch = epoch; // a queue that filled up during the walk lost changes: the next refresh reads all again
      }
    }
  } else {
    if (depthDirty) {
      DepthClean& clean = gDepthClean[this];
      clean.clean = false;
      clean.uncached.clear();
      TakeQueued(this, nullptr);
    }
    depthChanged = RefreshDepthLaneForSubtree(this);
  }
  if (!depthChanged && !mInvalidated) {
    return;
  }

  SCFA_PROFILE_COUNT("ui.depth.rebuilds", 1); // FAF instrumentation
  RebuildRenderedChildrenLane(this);
  SortRenderedChildrenByDepth(mRenderedChildren);
  mInvalidated = false;
  UI_ShownListStale();
}

/**
 * Returns the next control in depth-first order, constrained to one root
 * subtree.
 */
moho::CMauiControl* moho::CMauiControl::DepthFirstSuccessor(
  CMauiControl* const subtreeRoot
)
{
  if (CMauiControl* const childControl = FirstChildControl(this); childControl != nullptr) {
    return childControl;
  }

  const CMauiControl* rootCursor = subtreeRoot;
  CMauiControl* traversalCursor = this;
  while (traversalCursor != nullptr && traversalCursor != rootCursor) {
    if (CMauiControl* const siblingControl = NextSiblingControl(traversalCursor); siblingControl != nullptr) {
      return siblingControl;
    }
    traversalCursor = traversalCursor->mParent;
  }

  return nullptr;
}

/**
 * Calls `OnHide(hidden)` and, when callback does not consume the event,
 * updates hidden-state lane and applies the same value to children.
 */
void moho::CMauiControl::SetHidden(
  const bool hidden
)
{
  if (OnHide(hidden)) {
    return;
  }

  // Added in our engine implementation: a hide transition starts while the subtree's own hidden flags still say
  // what was on screen, a show transition once they say it is back (UiTransition.h).
  const bool wasHidden = mIsHidden;
  if (hidden && !wasHidden && mTransitions != nullptr) {
    UI_OnHiddenChanged(this, true);
  }

  const bool wasClipActive = mClipChildren && !mIsHidden;
  if (mIsHidden != hidden) {
    UI_ShownListStale();
  }
  mIsHidden = hidden;
  UpdateVisibleClipCount(wasClipActive, mClipChildren && !mIsHidden);

  CMauiControlListNode* const sentinel = static_cast<CMauiControlListNode*>(&mChildrenList);
  for (CMauiControlListNode* childNode = mChildrenList.mNext; childNode != sentinel; childNode = childNode->mNext) {
    if (CMauiControl* const childControl = ControlFromParentListNode(childNode); childControl != nullptr) {
      // Added in our engine implementation: a child that keeps its own hidden state stays hidden here.
      if (hidden || !childControl->mKeepsHidden || !childControl->mHiddenByScript) {
        childControl->SetHidden(hidden);
      }
    }
  }

  if (!hidden && wasHidden && mTransitions != nullptr) {
    UI_OnHiddenChanged(this, false);
  }
}

/**
 * Added in our engine implementation: `Hide`, `Show` and `SetHidden` of a script. A control that keeps its own hidden
 * state remembers the call, and one shown while its parent is hidden appears together with the parent.
 */
void moho::CMauiControl::SetHiddenByScript(
  const bool hidden
)
{
  mHiddenByScript = hidden;
  if (!hidden && mKeepsHidden && mParent != nullptr && mParent->IsHidden()) {
    return;
  }
  SetHidden(hidden);
}

/**
 * Added in our engine implementation: whether a parent's Show leaves this control hidden when a script hid it.
 */
void moho::CMauiControl::SetKeepsHidden(
  const bool keeps
) noexcept
{
  if (keeps && !mKeepsHidden) {
    // Hidden under a shown parent is the control's own state; under a hidden one it is the last call's.
    mHiddenByScript = mIsHidden && (mHiddenByScript || mParent == nullptr || !mParent->IsHidden());
  }
  mKeepsHidden = keeps;
}

/**
 * Invokes `OnHide(self, hidden)` Lua callback and returns callback bool result.
 */
bool moho::CMauiControl::OnHide(
  const bool& hidden
)
{
  CScriptObject* const scriptObject = this;
  const WeakPtr<CScriptObject> weakGuard(scriptObject);

  LuaPlus::LuaObject callbackObject{};
  scriptObject->FindScript(&callbackObject, "OnHide");
  if (!callbackObject) {
    return false;
  }

  try {
    LuaPlus::LuaFunction<bool> callback(callbackObject);
    return callback(mLuaObj, hidden);
  } catch (const std::exception& exception) {
    LogOnHideCallbackException(weakGuard.GetObjectPtr(), exception);
  }

  return false;
}

/**
 * Converts axis enum to lexical token and forwards to `GetIsScrollable`.
 */
bool moho::CMauiControl::IsScrollable(
  const EMauiScrollAxis axis
)
{
  EMauiScrollAxis axisCopy = axis;
  scfa::RRef axisRef{};
  axisRef = scfa::MakeRRef<moho::EMauiScrollAxis>(&axisCopy);
  const fa::string axisLexical = axisRef.GetLexical();
  return GetIsScrollable(axisLexical.c_str());
}

/**
 * Invokes `IsScrollable(self, axisText)` callback and returns its bool result.
 */
bool moho::CMauiControl::GetIsScrollable(
  const char* const axisLexical
)
{
  CScriptObject* const scriptObject = this;
  const WeakPtr<CScriptObject> weakGuard(scriptObject);

  LuaPlus::LuaObject callbackObject{};
  scriptObject->FindScript(&callbackObject, "IsScrollable");
  if (!callbackObject) {
    return false;
  }

  try {
    LuaPlus::LuaFunction<bool> callback(callbackObject);
    return callback(mLuaObj, axisLexical != nullptr ? axisLexical : "");
  } catch (const std::exception& exception) {
    LogIsScrollableCallbackException(scriptObject, exception);
  } catch (...) {
    scriptObject->LogScriptWarning(scriptObject, "IsScrollable", "unknown exception");
  }

  return false;
}

/**
 * Default render lane for controls without concrete drawing logic.
 */
void moho::CMauiControl::DoRender(
  CD3DPrimBatcher* const primBatcher,
  const std::int32_t drawMask
)
{
  (void)primBatcher;
  (void)drawMask;
}

/**
 * Returns hidden-state lane for this control.
 */
bool moho::CMauiControl::IsHidden()
{
  return mIsHidden;
}

/**
 * Propagates minimized-state notifications to direct/indirect children.
 */
void moho::CMauiControl::OnMinimized(
  const bool minimized
)
{
  CMauiControlListNode* const sentinel = static_cast<CMauiControlListNode*>(&mChildrenList);
  for (CMauiControlListNode* childNode = mChildrenList.mNext; childNode != sentinel; childNode = childNode->mNext) {
    CMauiControl* const childControl = ControlFromParentListNode(childNode);
    if (childControl != nullptr) {
      childControl->OnMinimized(minimized);
    }
  }
}

/**
 * Sets hit-test disabled state and optionally applies it recursively to child
 * controls.
 */
void moho::CMauiControl::DisableHitTest(
  const bool disableHitTest,
  const bool applyChildren
)
{
  mDisableHitTest = disableHitTest;

  if (!applyChildren) {
    return;
  }

  CMauiControlListNode* const sentinel = static_cast<CMauiControlListNode*>(&mChildrenList);
  for (CMauiControlListNode* childNode = mChildrenList.mNext; childNode != sentinel; childNode = childNode->mNext) {
    CMauiControl* const childControl = ControlFromParentListNode(childNode);
    if (childControl != nullptr) {
      childControl->DisableHitTest(disableHitTest, true);
    }
  }
}

/**
 * Returns hit-test disabled state for this control.
 */
bool moho::CMauiControl::IsHitTestDisabled()
{
  return mDisableHitTest;
}

void moho::CMauiControl::SetDrawApart(
  const bool apart
) noexcept
{
  if (mDrawApart != apart) {
    mDrawApart = apart;
    LookChanged(); // it can't stay in a kept block
  }
}

void moho::CMauiControl::SetClip(
  const bool clipChildren
) noexcept
{
  if (mClipChildren == clipChildren) {
    return;
  }
  UI_KeptBlocksStale(); // kept quads are cut to it
  const bool wasClipActive = mClipChildren && !mIsHidden;
  mClipChildren = clipChildren;
  if (clipChildren) {
    ++gTotalClipControlCount;
  } else if (gTotalClipControlCount > 0u) {
    --gTotalClipControlCount;
  }
  UpdateVisibleClipCount(wasClipActive, mClipChildren && !mIsHidden);
}

bool moho::CMauiControl::GetClip() const noexcept
{
  return mClipChildren;
}

bool moho::CMauiControl::HasAnyClippedControl() noexcept
{
  return gClipControlCount > 0u || (UI_TransitionsRunning() && gTotalClipControlCount > 0u);
}

scfa::Rect2f moho::CMauiControl::GetBoundsRect()
{
  return scfa::Rect2f{
    Layout(kLayoutLeft),
    Layout(kLayoutTop),
    Layout(kLayoutRight),
    Layout(kLayoutBottom),
  };
}

namespace
{
  /**
   * OnDirty of a control's layout observer (upvalue 1: the control's Lua object): its copy of the values is stale.
   */
  int LayoutObserverDirty(
    lua_State* const L
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(L);
    if (state == nullptr) {
      return 0;
    }
    lua_pushvalue(L, lua_upvalueindex(1));
    const LuaPlus::LuaObject object(LuaPlus::LuaStackObject(state, lua_gettop(L)));
    lua_pop(L, 1);
    moho::CScriptObject** const slot = moho::SCR_ScriptObjectSlot(object);
    if (slot != nullptr && *slot != nullptr) {
      moho::CMauiControl* const control = static_cast<moho::CMauiControl*>(*slot);
      // Added in our engine implementation (ui_DepthDirty): its root's next depth refresh reads it again
      if (control->mLayoutValid && moho::ui_DepthDirty && moho::ui_LayoutCache) {
        if (gDepthQueue.size() >= kDepthQueueMax) {
          // every root reads all its controls again; the per-root states stay, as a refresh may be using one now
          gDepthQueue.clear();
          ++gDepthEpoch;
        } else {
          DepthQueued queued;
          queued.control.ResetFromObject(control);
          queued.queuedAt = gDepthRefreshes;
          gDepthQueue.push_back(std::move(queued));
        }
      }
      control->mLayoutValid = false;
      control->LookChanged();
      if (control->GetClip()) {
        moho::UI_KeptBlocksStale(); // its children's kept quads are cut to it
      }
    }
    return 0;
  }

  /**
   * The observer's function: calls the seven layout lazy vars (upvalues 1-7), so it depends on each of them.
   */
  int LayoutObserverRead(
    lua_State* const L
  )
  {
    for (int i = 1; i <= moho::CMauiControl::kLayoutFields; ++i) {
      lua_pushvalue(L, lua_upvalueindex(i));
      lua_call(L, 0, 1);
      lua_pop(L, 1);
    }
    lua_pushnumber(L, 0.0f);
    return 1;
  }
} // namespace

namespace moho
{
  bool ui_DepthDirty = true;

  TConVar<bool> gTConVar_ui_DepthDirty(
    "ui_DepthDirty",
    "Interface: 1 (default) reads again, each frame, the depth of only the shown controls whose layout Lua changed "
    "(and of those whose layout can't be kept), while the shown controls stay the same; 0 reads every shown "
    "control's depth each frame.",
    &ui_DepthDirty
  );

  bool ui_DepthDirtyVerify = false;

  TConVar<bool> gTConVar_ui_DepthDirtyVerify(
    "ui_DepthDirtyVerify",
    "Interface check, slower: 1 also reads every shown control's depth each frame while ui_DepthDirty reads only the "
    "changed ones, and warns (and counts ui.depth.missed) when one differs; 0 (default) doesn't.",
    &ui_DepthDirtyVerify
  );

  bool ui_LayoutCache = true;

  TConVar<bool> gTConVar_ui_LayoutCache(
    "ui_LayoutCache",
    "Interface: 1 (default) keeps each control's seven layout values and reads them from Lua again only after Lua "
    "has changed one of them; 0 reads them from Lua each time the engine needs one.",
    &ui_LayoutCache
  );
} // namespace moho

moho::CScriptLazyVar_float& moho::CMauiControl::LayoutVar(
  const LayoutField field
)
{
  switch (field) {
  case kLayoutLeft:
    return mLeftLV;
  case kLayoutTop:
    return mTopLV;
  case kLayoutRight:
    return mRightLV;
  case kLayoutBottom:
    return mBottomLV;
  case kLayoutWidth:
    return mWidthLV;
  case kLayoutHeight:
    return mHeightLV;
  default:
    return mDepthLV;
  }
}

lua_CFunction moho::UI_LayoutObserverHandler() noexcept
{
  return &LayoutObserverDirty;
}

/**
 * Makes the observer once (lazyvar.Create, SetFunction reading the seven, OnDirty clearing mLayoutValid) and
 * evaluates it, which subscribes it to the seven again. False when Lua refuses; the values are then read each time.
 */
bool moho::CMauiControl::WatchLayout()
{
  LuaPlus::LuaState* const state = mLeftLV.GetActiveState();
  if (state == nullptr || state->m_state == nullptr || mLayoutObserverFailed) {
    return false;
  }
  lua_State* const L = state->m_state;
  const int top = lua_gettop(L);
  // a default LuaObject has no state, and IsNil() is false for it
  if (mLayoutObserver.m_state == nullptr || mLayoutObserver.IsNil()) {
    const LuaPlus::LuaObject create = SCR_Import(state, "/lua/lazyvar.lua").GetByName("Create");
    create.PushStack(state);
    if (LuaCallProtected(L, 0, 1) != 0 || !lua_istable(L, -1)) {
      lua_settop(L, top);
      mLayoutObserverFailed = true;
      return false;
    }
    const int observer = lua_gettop(L);
    lua_pushstring(L, "SetFunction");
    lua_gettable(L, observer);
    lua_pushvalue(L, observer);
    for (int i = 0; i < kLayoutFields; ++i) {
      LayoutVar(static_cast<LayoutField>(i)).PushStack(state);
    }
    lua_pushcclosure(L, &LayoutObserverRead, kLayoutFields);
    if (LuaCallProtected(L, 2, 0) != 0) {
      lua_settop(L, top);
      mLayoutObserverFailed = true;
      return false;
    }
    lua_pushstring(L, "OnDirty");
    mLuaObj.PushStack(state);
    lua_pushcclosure(L, &LayoutObserverDirty, 1);
    lua_rawset(L, observer);
    mLayoutObserver = LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, observer));
    lua_settop(L, top);
  }
  mLayoutObserver.PushStack(state);
  const bool ok = LuaCallProtected(L, 0, 1) == 0;
  lua_settop(L, top);
  return ok;
}

float moho::CMauiControl::LayoutRead(
  const LayoutField field
)
{
  if (!ui_LayoutCache || mLayoutObserverFailed) {
    ++gLayoutUncachedReads;
    return CScriptLazyVar_float::GetValue(&LayoutVar(field));
  }
  if (!mLayoutValid) {
    // The observer first: it works the seven out and subscribes to them. A change while they are read below clears
    // mLayoutValid again through its OnDirty, so the next call reads afresh. A value that cannot be worked out (the
    // observer's call fails too) is read directly; a failed observer gets no OnDirty, so it is tried again after a
    // wait of reads that doubles with each failure. LuaPlus refusing turns the copy off here.
    constexpr std::uint16_t kLayoutRetryMax = 256;
    if (mLayoutRetryIn > 0) {
      --mLayoutRetryIn;
      ++gLayoutUncachedReads;
      return CScriptLazyVar_float::GetValue(&LayoutVar(field));
    }
    bool watched = false;
    try {
      watched = WatchLayout();
    } catch (...) {
      mLayoutObserverFailed = true;
    }
    mLayoutValid = watched;
    if (watched) {
      mLayoutRetryWait = 1;
    } else {
      mLayoutRetryIn = mLayoutRetryWait;
      mLayoutRetryWait =
        static_cast<std::uint16_t>((std::min)(mLayoutRetryWait * 2, static_cast<int>(kLayoutRetryMax)));
    }
    if (!watched) {
      ++gLayoutUncachedReads;
      // One of the seven cannot be worked out (a control nobody placed): only the one asked for is read, as without
      // the copy, so asking a control's depth never evaluates (and warns about) its edges.
      return CScriptLazyVar_float::GetValue(&LayoutVar(field));
    }
    for (int i = 0; i < kLayoutFields; ++i) {
      mLayout[i] = CScriptLazyVar_float::GetValue(&LayoutVar(static_cast<LayoutField>(i)));
    }
  }
  return mLayout[field];
}

bool moho::CMauiControl::ComputeEffectiveClipRect(
  scfa::Rect2f& outClip
)
{
  if (!HasAnyClippedControl()) {
    return false;
  }

  bool hasClip = false;
  for (CMauiControl* ancestor = mParent; ancestor != nullptr; ancestor = ancestor->mParent) {
    if (!ancestor->mClipChildren) {
      continue;
    }

    const scfa::Rect2f bounds = ancestor->GetBoundsRect();
    if (!hasClip) {
      outClip = bounds;
      hasClip = true;
    } else {
      outClip.x0 = (std::max)(outClip.x0, bounds.x0);
      outClip.z0 = (std::max)(outClip.z0, bounds.z0);
      outClip.x1 = (std::min)(outClip.x1, bounds.x1);
      outClip.z1 = (std::min)(outClip.z1, bounds.z1);
    }
  }
  return hasClip;
}

/**
 * Invokes script callback `ScrollLines(axisText, amount)`.
 */
void moho::CMauiControl::ScrollLines(
  const EMauiScrollAxis axis,
  const float amount
)
{
  EMauiScrollAxis axisCopy = axis;
  scfa::RRef axisRef{};
  axisRef = scfa::MakeRRef<moho::EMauiScrollAxis>(&axisCopy);
  const fa::string axisLexical = axisRef.GetLexical();
  RunScriptStringNum("ScrollLines", axisLexical.c_str(), amount);
}

/**
 * Invokes script callback `ScrollLines(axisText, amount)` for page-scroll
 * requests (binary callback name lane).
 */
void moho::CMauiControl::ScrollPages(
  const EMauiScrollAxis axis,
  const float amount
)
{
  EMauiScrollAxis axisCopy = axis;
  scfa::RRef axisRef{};
  axisRef = scfa::MakeRRef<moho::EMauiScrollAxis>(&axisCopy);
  const fa::string axisLexical = axisRef.GetLexical();
  RunScriptStringNum("ScrollLines", axisLexical.c_str(), amount);
}

/**
 * Invokes script callback `ScrollSetTop(axisText, amount)`.
 */
void moho::CMauiControl::ScrollSetTop(
  const EMauiScrollAxis axis,
  const float amount
)
{
  EMauiScrollAxis axisCopy = axis;
  scfa::RRef axisRef{};
  axisRef = scfa::MakeRRef<moho::EMauiScrollAxis>(&axisCopy);
  const fa::string axisLexical = axisRef.GetLexical();
  RunScriptStringNum("ScrollSetTop", axisLexical.c_str(), amount);
}

/**
 * Returns whether `(x,y)` lies inside the control bounds.
 */
bool moho::CMauiControl::HitTest(
  const float x,
  const float y
)
{
  const bool insideOwn =
    x >= Layout(kLayoutLeft) && Layout(kLayoutRight) > x && y >= Layout(kLayoutTop) && Layout(kLayoutBottom) > y;
  if (!insideOwn) {
    return false;
  }

  if (gClipControlCount > 0u) {
    scfa::Rect2f clip{};
    if (ComputeEffectiveClipRect(clip)) {
      return x >= clip.x0 && clip.x1 > x && y >= clip.z0 && clip.z1 > y;
    }
  }
  return true;
}

namespace moho
{
  /**
   * Added in our engine implementation: the control under the mouse from the top of the root's depth-sorted render
   * list, which stops at the first hit instead of visiting every control (the launcher has some 10,000).
   */
  int ui_FastHitTest = 1;

  TConVar<int> gTConVar_ui_FastHitTest(
    "ui_FastHitTest",
    "Interface: 1 (default) finds the control under the mouse from the top of the frame's depth-sorted list, stopping "
    "at the first one hit; 0 visits every control; 2 does both and logs when they differ.",
    &ui_FastHitTest
  );
} // namespace moho

namespace moho
{
  int ui_ShownList = 1;

  TConVar<int> gTConVar_ui_ShownList(
    "ui_ShownList",
    "Interface: 1 (default) keeps each frame's shown controls in draw order between frames, so the depth refresh and "
    "the draw passes visit what is on screen; 0 visits every control each time.",
    &ui_ShownList
  );

  namespace
  {
    struct PassList
    {
      std::uint64_t generation = 0;
      std::vector<CMauiControl*> controls;
    };
    struct ShownList
    {
      std::uint64_t generation = 0;
      std::vector<CMauiControl*> controls;
      std::array<PassList, 3> passes; // of the draw passes 1, 4 and 8
    };
    std::uint64_t gShownGeneration = 1;
    std::unordered_map<const CMauiControl*, ShownList> gShownLists;
    std::vector<const CMauiControl*> gShownWalkRoots; // roots with a control made since their last depth refresh
  } // namespace

  void UI_ShownListStale() noexcept
  {
    ++gShownGeneration;
  }

  std::uint64_t UI_ShownListChanges() noexcept
  {
    return gShownGeneration;
  }

  void UI_ShownListControlAdded(
    const CMauiControl* const root
  ) noexcept
  {
    if (std::find(gShownWalkRoots.begin(), gShownWalkRoots.end(), root) == gShownWalkRoots.end()) {
      gShownWalkRoots.push_back(root);
    }
  }

  std::uint64_t UI_ShownListGeneration(
    const CMauiControl* const root
  ) noexcept
  {
    const auto found = gShownLists.find(root);
    return found != gShownLists.end() ? found->second.generation : 0u;
  }

  bool UI_ShownListTakeWalk(
    const CMauiControl* const root
  ) noexcept
  {
    const auto at = std::find(gShownWalkRoots.begin(), gShownWalkRoots.end(), root);
    if (at == gShownWalkRoots.end()) {
      return false;
    }
    gShownWalkRoots.erase(at);
    return true;
  }

  const std::vector<CMauiControl*>* UI_ShownList(
    CMauiControl* const root
  )
  {
    if (ui_ShownList == 0 || root == nullptr || root->mInvalidated) {
      return nullptr;
    }
    CMauiControl* const* const begin = root->mRenderedChildren.begin();
    CMauiControl* const* const end = root->mRenderedChildren.end();
    if (begin == nullptr || begin == end) {
      return nullptr;
    }
    ShownList& list = gShownLists[root];
    if (list.generation != gShownGeneration) {
      list.generation = gShownGeneration;
      list.controls.clear();
      for (CMauiControl* const* cursor = begin; cursor != end; ++cursor) {
        // a control drawn while its hide transition runs is hidden already, and still on screen
        if (*cursor != nullptr && (!(*cursor)->IsHidden() || (*cursor)->mLeaving)) {
          list.controls.push_back(*cursor);
        }
      }
      SCFA_PROFILE_COUNT("ui.shownlist.rebuilds", 1);
    }
    return &list.controls;
  }

  bool ui_PassLists = true;

  TConVar<bool> gTConVar_ui_PassLists(
    "ui_PassLists",
    "Interface: 1 (default, with ui_ShownList) keeps the shown controls of each draw pass, so a pass visits only its "
    "own; 0 walks all of them in each of the three passes. The same pixels.",
    &ui_PassLists
  );

  const std::vector<CMauiControl*>* UI_ShownListOfPass(
    CMauiControl* const root,
    const std::int32_t drawMask
  )
  {
    const std::vector<CMauiControl*>* const shown = UI_ShownList(root);
    if (shown == nullptr || !ui_PassLists || (drawMask != 1 && drawMask != 4 && drawMask != 8)) {
      return shown;
    }
    ShownList& list = gShownLists[root];
    PassList& pass = list.passes[drawMask == 1 ? 0u : drawMask == 4 ? 1u : 2u];
    if (pass.generation != list.generation) {
      pass.generation = list.generation;
      pass.controls.clear();
      std::copy_if(shown->begin(), shown->end(), std::back_inserter(pass.controls), [drawMask](CMauiControl* const c) {
        return (c->GetRenderPass() & drawMask) != 0;
      });
    }
    return &pass.controls;
  }
} // namespace moho

namespace
{
  /**
   * The fast hit test, or false when the root's list can't stand for its tree (not a frame, or changed since it
   * was last sorted: it may then hold a destroyed control). Ties keep the first in depth-first order, as the walk.
   */
  [[nodiscard]] bool TopmostFromRenderedList(
    moho::CMauiControl* const root,
    const float x,
    const float y,
    moho::CMauiControl*& found
  )
  {
    found = nullptr;
    if (root->mParent != nullptr || root->mInvalidated) {
      return false;
    }
    moho::CMauiControl* const* const begin = root->mRenderedChildren.begin();
    moho::CMauiControl* const* const end = root->mRenderedChildren.end();
    if (begin == nullptr || begin == end) {
      return false;
    }
    std::uint32_t visited = 0U;
    for (moho::CMauiControl* const* cursor = end; cursor != begin;) {
      moho::CMauiControl* const control = *--cursor;
      ++visited;
      if (found != nullptr && control->mDepth < found->mDepth) {
        break; // below the hit's depth: an earlier equal-depth entry can no longer come
      }
      // the walk's strict '>' from minus infinity never picks a depth that is NaN or minus infinity
      if (
        !(control->mDepth > scfa::nInf) || control->IsHidden() || control->IsHitTestDisabled() ||
        !moho::UI_HitsOnScreen(control, x, y)
      ) {
        continue;
      }
      if (found == nullptr || control->mDepth >= found->mDepth) {
        found = control; // equal depth: the earlier one in the list wins, as the walk's strict '>' keeps it
      }
    }
    SCFA_PROFILE_COUNT("ui.hittest.fastvisits", visited);
    return true;
  }
} // namespace

/**
 * Scans one control subtree and returns topmost depth-matching visible control
 * under `(x,y)`.
 */
moho::CMauiControl* moho::CMauiControl::GetTopmostControl(
  CMauiControl* const root,
  const float x,
  const float y
)
{
  const scfa::gal::CpuProfileScope profileHitTest("UiHitTest"); // FAF instrumentation
  CMauiControl* fast = nullptr;
  const bool fastValid = ui_FastHitTest != 0 && root != nullptr && TopmostFromRenderedList(root, x, y, fast);
  if (fastValid && ui_FastHitTest == 1) {
    return fast;
  }
  std::uint32_t visited = 0U;
  CMauiControl* topmostControl = nullptr;
  float topmostDepth = scfa::nInf;
  for (CMauiControl* controlCursor = root; controlCursor != nullptr;
       controlCursor = controlCursor->DepthFirstSuccessor(root)) {
    ++visited;
    if (controlCursor->IsHidden() || controlCursor->IsHitTestDisabled() || !UI_HitsOnScreen(controlCursor, x, y)) {
      continue;
    }

    const float controlDepth = controlCursor->mDepth;
    if (controlDepth > topmostDepth) {
      topmostControl = controlCursor;
      topmostDepth = controlDepth;
    }
  }

  SCFA_PROFILE_COUNT("ui.hittest.visits", visited);
  if (fastValid && fast != topmostControl) {
    static int mismatches = 0;
    if (++mismatches <= 20) {
      scfa::Warnf(
        "ui_FastHitTest: at %.0f,%.0f the list found %s (depth %.1f), the walk %s (depth %.1f)",
        x,
        y,
        fast != nullptr ? fast->mDebugName.c_str() : "nothing",
        fast != nullptr ? fast->mDepth : 0.0f,
        topmostControl != nullptr ? topmostControl->mDebugName.c_str() : "nothing",
        topmostControl != nullptr ? topmostControl->mDepth : 0.0f
      );
    }
  }
  return topmostControl;
}

/**
 * Dispatches one event to this control and then walks parent controls until
 * one handler returns true.
 */
void moho::CMauiControl::PostEvent(
  const SMauiEventData& eventData
)
{
  // The parent is read before the handler runs, and dispatched to after it, so
  // every control on this walk must outlive the script the handler invokes.
  // Nothing reachable from a dispatch may be freed until it unwinds: control
  // deletes are deferred by CMauiFrame::PurgeDeleted, frame deletes by
  // CUIManager's retired-frame list. Both key off MAUI_EventDispatchInProgress.
  CMauiControl* parentControl = mParent;
  // Added in our engine implementation (UiPlacement.h): each control gets the point in its own layout
  const auto handle = [&eventData](CMauiControl* const control) {
    if (!UI_HasPlacements() && UI_PixelsPerUnit() == 1.0f) {
      return control->HandleEvent(eventData);
    }
    const UiEventPlacement placement(control);
    return control->HandleEvent(UI_EventInLayout(control, eventData));
  };
  if (handle(this)) {
    return;
  }

  while (parentControl != nullptr) {
    CMauiControl* const controlCursor = parentControl;
    parentControl = parentControl->mParent;
    if (handle(controlCursor)) {
      break;
    }
  }
}

/**
 * Builds one Lua event payload object and invokes `HandleEvent(self,event)`.
 */
bool moho::CMauiControl::HandleEvent(
  const SMauiEventData& eventData
)
{
  LuaPlus::LuaState* const activeState = mLuaObj.GetActiveState();
  LuaPlus::LuaObject eventObject{};
  (void)CreateLuaEventObject(const_cast<SMauiEventData*>(&eventData), &eventObject, activeState);
  return RunScriptBool("HandleEvent", eventObject);
}

/**
 * Invokes script callback `OnFrame(deltaSeconds)` on this control object.
 */
void moho::CMauiControl::Frame(
  const float deltaSeconds
)
{
  RunScriptNum("OnFrame", deltaSeconds);
}

/**
 * Invokes `OnLoseKeyboardFocus` callback on this control script object.
 */
void moho::CMauiControl::LosingKeyboardFocus()
{
  (void)RunScript("OnLoseKeyboardFocus");
}

/**
 * Invokes `OnKeyboardFocusChange` callback on this control script object.
 */
void moho::CMauiControl::OnKeyboardFocusChange()
{
  (void)RunScript("OnKeyboardFocusChange");
}

/**
 * Routes one focus-acquire request through global MAUI focus owner lane.
 */
void moho::CMauiControl::AcquireKeyboardFocus(
  const bool blocksKeyDown
)
{
  MAUI_SetKeyboardFocus(this, blocksKeyDown);
}

/**
 * Clears global focus owner when this control currently owns focus.
 */
void moho::CMauiControl::AbandonKeyboardFocus()
{
  if (Maui_CurrentFocusControl.GetObjectPtr() == this) {
    MAUI_SetKeyboardFocus(nullptr, true);
  }
}

/**
 * Calls script callback `GetScrollValues(axisLexical)` and returns `{minRange,maxRange,minVisible,maxVisible}` numeric
 * lanes when all four results are provided.
 */
moho::SMauiScrollValues moho::CMauiControl::GetScrollValues(
  const EMauiScrollAxis axis
)
{
  SMauiScrollValues values{};
  CScriptObject* const scriptObject = this;
  LuaPlus::LuaState* const activeState = mLuaObj.GetActiveState();
  if (scriptObject == nullptr || activeState == nullptr || activeState->m_state == nullptr) {
    return values;
  }

  EMauiScrollAxis axisCopy = axis;
  scfa::RRef axisRef{};
  axisRef = scfa::MakeRRef<moho::EMauiScrollAxis>(&axisCopy);
  const auto axisLexical = axisRef.GetLexical();

  LuaPlus::LuaObject axisArg{};
  axisArg.AssignString(activeState, axisLexical.c_str());

  LuaPlus::LuaObject arg2{};
  LuaPlus::LuaObject arg3{};
  LuaPlus::LuaObject arg4{};
  LuaPlus::LuaObject arg5{};
  scfa::core::FastVector<LuaPlus::LuaObject> results{};
  scriptObject->RunScriptMultiRet("GetScrollValues", results, axisArg, arg2, arg3, arg4, arg5);

  const auto resultCount = results.size();
  if (resultCount == 4) {
    values.mMinRange = static_cast<float>(results[0].ToNumber());
    values.mMaxRange = static_cast<float>(results[1].ToNumber());
    values.mMinVisible = static_cast<float>(results[2].ToNumber());
    values.mMaxVisible = static_cast<float>(results[3].ToNumber());
  } else {
    scfa::Warnf(kGetScrollValuesResultWarning);
  }

  return values;
}

/**
 * Calls one Lua function with this control and each direct child control.
 */
void moho::CMauiControl::ApplyFunction(
  const LuaPlus::LuaObject& functionObject
)
{
  LuaPlus::LuaFunction<void> callback(functionObject);
  callback(mLuaObj);

  CMauiControlListNode* const sentinel = static_cast<CMauiControlListNode*>(&mChildrenList);
  for (CMauiControlListNode* childNode = mChildrenList.mNext; childNode != sentinel; childNode = childNode->mNext) {
    CMauiControl* const childControl = ControlFromParentListNode(childNode);
    if (childControl != nullptr) {
      callback(childControl->mLuaObj);
    }
  }
}

/**
 * Returns one copied debug-name string from the control runtime lane.
 */
fa::string moho::CMauiControl::GetDebugName()
{
  return mDebugName;
}

/**
 * Copies one debug-name string into the control debug-name lane.
 */
void moho::CMauiControl::SetDebugName(
  fa::string debugName
)
{
  mDebugName = debugName;
}

/**
 * Logs debug identity/state and resolved layout lazy-vars for this control.
 */
void moho::CMauiControl::Dump()
{
  scfa::Logf("--");

  const char* parentName = "no parent control";
  fa::string parentNameStorage{};
  if (mParent != nullptr) {
    parentNameStorage = mParent->GetDebugName();
    parentName = parentNameStorage.c_str();
  }

  scfa::Logf("CMauiControl name is %s, parent is %s", mDebugName.c_str(), parentName);

  const char* const frameUpdateLabel = mNeedsFrameUpdate ? "true" : "false";
  const char* const hiddenLabel = mIsHidden ? "true" : "false";
  const char* const disabledHitTestLabel = mDisableHitTest ? "true" : "false";
  scfa::Logf(
    "Hit test disabled = %s Hidden = %s Frame Update = %s Render Pass = %d Alpha = %.3f",
    disabledHitTestLabel,
    hiddenLabel,
    frameUpdateLabel,
    mRenderPass,
    mAlpha
  );

  if (!mIsHidden) {
    const float depth = CScriptLazyVar_float::GetValue(&mDepthLV);
    const float height = CScriptLazyVar_float::GetValue(&mHeightLV);
    const float width = CScriptLazyVar_float::GetValue(&mWidthLV);
    const float bottom = CScriptLazyVar_float::GetValue(&mBottomLV);
    const float top = CScriptLazyVar_float::GetValue(&mTopLV);
    const float right = CScriptLazyVar_float::GetValue(&mRightLV);
    const float left = CScriptLazyVar_float::GetValue(&mLeftLV);
    scfa::Logf(
      "Left edge = %f Right edge = %.3f Top edge = %.3f Bottom edge = %.3f Width = %.3f Height = %.3f Depth = %.3f",
      left,
      right,
      top,
      bottom,
      width,
      height,
      depth
    );
  }
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_GetInputCaptureL`.
 */
int moho::cfunc_GetInputCapture(
  lua_State* const luaContext
)
{
  return cfunc_GetInputCaptureL(ResolveBindingState(luaContext));
}

/**
 * Publishes the global `GetInputCapture()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_GetInputCapture_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetInputCapture",
    &moho::cfunc_GetInputCapture,
    nullptr,
    "<global>",
    kGetInputCaptureHelpText
  );
  return &binder;
}

/**
 * Returns the top control on the global input-capture stack, or `nil` when
 * no capture exists.
 */
int moho::cfunc_GetInputCaptureL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 0, kGetInputCaptureHelpText);

  if (CMauiControl* const control = ResolveTopInputCaptureControl()) {
    control->mLuaObj.PushStack(state);
  } else {
    lua_pushnil(state->m_state);
    (void)lua_gettop(state->m_state);
  }
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `func_AddInputCaptureL`.
 */
int moho::func_AddInputCapture(
  lua_State* const luaContext
)
{
  return func_AddInputCaptureL(ResolveBindingState(luaContext));
}

/**
 * Publishes the global `AddInputCapture(control)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_AddInputCapture_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "AddInputCapture",
    &moho::func_AddInputCapture,
    nullptr,
    "<global>",
    kAddInputCaptureHelpText
  );
  return &binder;
}

/**
 * Reads one control arg and pushes it onto the global input-capture stack.
 */
int moho::func_AddInputCaptureL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kAddInputCaptureHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);
  AddInputCaptureControl(control);
  return 0;
}

/**
 * Removes the first matching control from the back of the global
 * input-capture stack.
 */
void moho::func_RemoveInputCapture(
  CMauiControl* const control
)
{
  if (control == nullptr) {
    return;
  }

  CompactInputCaptureStack();

  const std::size_t count = sInputCapture.size();
  if (sInputCapture.begin() == nullptr || count == 0) {
    return;
  }

  for (std::size_t i = count; i > 0; --i) {
    const std::size_t index = i - 1u;
    if (sInputCapture.begin()[index].GetObjectPtr() == control) {
      RemoveInputCaptureAt(index);
      return;
    }
  }
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_RemoveInputCaptureL`.
 */
int moho::cfunc_RemoveInputCapture(
  lua_State* const luaContext
)
{
  return cfunc_RemoveInputCaptureL(ResolveBindingState(luaContext));
}

/**
 * Publishes the global `RemoveInputCapture(control)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_RemoveInputCapture_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "RemoveInputCapture",
    &moho::cfunc_RemoveInputCapture,
    nullptr,
    "<global>",
    kRemoveInputCaptureHelpText
  );
  return &binder;
}

/**
 * Reads one control arg and removes it from the global input-capture stack.
 */
int moho::cfunc_RemoveInputCaptureL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kRemoveInputCaptureHelpText);

  LuaPlus::LuaObject controlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiControl* const control = SCR_FromLua_CMauiControl(controlObject, state);
  func_RemoveInputCapture(control);
  return 0;
}
