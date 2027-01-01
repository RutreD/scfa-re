// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiPrivate.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/sim/PlannedFactoryProxy.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"
#include "moho/ui/GriffUndo.h"
#include "moho/ui/UserQueueReorder.h"
#include <utility>

namespace
{
  /**
   * Added in our engine implementation (`ui_FactoryPreOrders`): a planned factory's build order dropped back on its own
   * cell is a click on the planned factory, which selects it (with shift, adds or removes it).
   */
  [[nodiscard]] bool SelectPlannedFactoryOnOwnOrderClick(
    moho::CWldSession& session,
    const moho::CmdId commandId,
    const moho::math::Vector3f& surfacePoint,
    const moho::SMauiEventData& eventData
  )
  {
    if (!moho::IsFactoryPreOrdersEnabled() || !moho::IsValidVector3f(surfacePoint)) {
      return false;
    }
    moho::PlannedUnitProxy* const proxy =
      moho::PlannedFactoryManager::Get().FindByBuildCommand(static_cast<std::int32_t>(commandId));
    if (proxy == nullptr || proxy->mBlueprint == nullptr || proxy->mUserUnit == nullptr) {
      return false;
    }
    const moho::SFootprint& footprint = proxy->mBlueprint->mFootprint;
    const moho::math::Vector3f plannedAt{proxy->mPosition.x, proxy->mPosition.y, proxy->mPosition.z};
    if (!(footprint.ToCellPos(surfacePoint) == footprint.ToCellPos(plannedAt))) {
      return false;
    }
    moho::PlannedFactoryManager::SelectByClick(
      session, *proxy, (std::to_underlying(eventData.mModifiers) & moho::MEM_Shift) != 0u
    );
    return true;
  }
} // namespace

namespace
{
  constexpr const char* kCMauiLuaDraggerDestroyHelpText = "Dragger:Destroy() -- destroy this dragger";
  constexpr const char* kPostDraggerHelpText =
    "PostDragger(originFrame, keycode, dragger, [owner])\n"
    "Make 'dragger' the active dragger from a particular frame. You can pass nil to cancel the current dragger. "
    "The drag ends without a callback when the control 'owner' is destroyed.";
  constexpr const char* kPostDraggerInvalidKeyError = "Key not valid. It has to be LBUTTON, RBUTTON or MBUTTON";
} // namespace

/**
 * Runs the `CScriptObject` base constructor, installs both vtables (the script-object one and the
 * `IMauiDragger` one).
 */
moho::CMauiLuaDragger::CMauiLuaDragger(
  const LuaPlus::LuaObject& luaObject
)
  : CScriptObject()
  , IMauiDragger()
{
  SetLuaObject(luaObject);
}
namespace
{

  constexpr std::int32_t kMauiLButtonCode = 301;
  constexpr std::int32_t kMauiRButtonCode = 302;
  constexpr std::int32_t kMauiMButtonCode = 304;
} // namespace

scfa::RType* moho::CMauiLuaDragger::sType = nullptr;

/**
 * Returns the cached reflection descriptor for `CMauiLuaDragger`, resolving it
 * via RTTI on first use.
 */
scfa::RType* moho::CMauiLuaDragger::StaticGetClass()
{
  if (!sType) {
    sType = scfa::LookupRType(typeid(CMauiLuaDragger));
  }
  return sType;
}

scfa::RType* moho::CMauiLuaDragger::GetClass() const
{
  return StaticGetClass();
}

/**
 * Packs `{this, GetClass()}` as a reflection reference handle.
 */
scfa::RRef moho::CMauiLuaDragger::GetDerivedObjectRef()
{
  return scfa::MakeSelfRef(this);
}

/**
 * Invokes the script callback `OnMove(self, x, y)` with the pointer position
 * carried by the event.
 */
void moho::CMauiLuaDragger::DragMove(
  const SMauiEventData* const eventData
)
{
  RunScriptNum2("OnMove", eventData->mMousePos.x, eventData->mMousePos.y);
}

/**
 * Invokes the script callback `OnRelease(self, x, y)`. This is the callback `lua/maui/button.lua` installs to run
 * `Button:OnClick`, so the whole front-end click path terminates here.
 */
void moho::CMauiLuaDragger::DragRelease(
  const SMauiEventData* const eventData
)
{
  RunScriptNum2("OnRelease", eventData->mMousePos.x, eventData->mMousePos.y);
}

/**
 * Invokes the script callback `OnCancel(self)` when a different dragger
 * replaces this one as the active dragger.
 */
void moho::CMauiLuaDragger::OnCurrentDraggerReplaced()
{
  (void)RunScript("OnCancel");
}
namespace
{

  [[nodiscard]] std::int32_t NormalizePostDraggerKeycode(
    const std::int32_t keyCode
  ) noexcept
  {
    if (keyCode == kMauiLButtonCode) {
      return kPostDraggerLeftButton;
    }
    if (keyCode == kMauiRButtonCode) {
      return kPostDraggerRightButton;
    }
    if (keyCode == kMauiMButtonCode) {
      return kPostDraggerMiddleButton;
    }
    return keyCode;
  }

  [[nodiscard]] bool IsValidPostDraggerKeycode(
    const std::int32_t keyCode
  ) noexcept
  {
    return keyCode == kPostDraggerLeftButton || keyCode == kPostDraggerMiddleButton ||
      keyCode == kPostDraggerRightButton;
  }

  [[nodiscard]] scfa::RType* CachedCMauiLuaDraggerType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CMauiLuaDragger");
      if (!cached) {
        cached = scfa::REF_FindTypeNamed("Moho::CMauiLuaDragger");
      }
    }
    return cached;
  }

  /**
   * Resolves one optional `CMauiLuaDragger` from Lua object payload; raises Lua errors for non-game-object or
   * incorrect-type payloads and returns null for destroyed objects.
   */
  [[nodiscard]] moho::CMauiLuaDragger* ResolveCMauiLuaDraggerOptionalOrError(
    const LuaPlus::LuaObject& object,
    LuaPlus::LuaState* const state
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

    scfa::RType* const draggerType = CachedCMauiLuaDraggerType();
    if (draggerType == nullptr) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
      return nullptr;
    }

    const scfa::RRef sourceRef = moho::SCR_MakeScriptObjectRef(scriptObject);
    const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, draggerType);
    if (!upcast.mObj) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
      return nullptr;
    }

    return static_cast<moho::CMauiLuaDragger*>(upcast.mObj);
  }
} // namespace

/**
 * Draggers that only care about the release edge (`SelectionDragger`) inherit
 * this.
 */
void moho::IMauiDragger::DragMove(
  const moho::SMauiEventData* const /*eventData*/
)
{}

/**
 * Destroys the dragger.
 */
void moho::IMauiDragger::DragRelease(
  const moho::SMauiEventData* const /*eventData*/
)
{
  delete this;
}

/**
 * Destroys the dragger. A dragger displaced as the current one is dropped on
 * the spot unless it overrides this; the body is again `delete this`.
 */
void moho::IMauiDragger::OnCurrentDraggerReplaced()
{
  delete this;
}

/**
 * Binds the dragger to the session/camera/dragged-command triple, acquires a counted reference on the session's UI
 * command graph (`allowCreate = true`) and then tells the UI Lua layer the drag has started.
 */
moho::UICommandDragger::UICommandDragger(
  moho::CWldSession* const session,
  moho::CameraImpl* const camera,
  const moho::CmdId commandId
)
  : mSession(session)
  , mCam(camera)
  , mCommandId(commandId)
  , mGraph(session->GetCommandGraph(true))
{
  func_OnCommandDragBegin(mSession->mState);
}

/**
 * Unprojects the event's screen mouse position through the bound camera into a world-surface point, then forwards it to
 * `func_ProcessCommandDrag` along with the dragged command's graph/id, `released = false`.
 */
void moho::UICommandDragger::DragMove(
  const moho::SMauiEventData* const eventData
)
{
  const moho::math::Vector2f mousePos(eventData->mMousePos.x, eventData->mMousePos.y);
  const moho::math::Vector3f surfacePoint = mCam->CameraScreenToSurface(mousePos);
  moho::ProcessCommandDrag(surfacePoint, *mGraph, mCommandId, false);
}

/**
 * Unprojects the event's screen mouse position the same way `DragMove` does, forwards it to `func_ProcessCommandDrag`
 * with `released = true`, notifies the UI Lua layer via `func_OnCommandDragEnd`.
 */
void moho::UICommandDragger::DragRelease(
  const moho::SMauiEventData* const eventData
)
{
  const moho::math::Vector2f mousePos(eventData->mMousePos.x, eventData->mMousePos.y);

  // Added in our engine implementation (`ui_QueueReorder`): Alt held when the order is dropped on
  // another order node reorders the queue instead of moving the order
  // (moho/ui/UserQueueReorder.h). The drag preview goes back to the order's own position, as when
  // a drag is cancelled.
  const bool altHeld = (std::to_underlying(eventData->mModifiers) & moho::MEM_Alt) != 0u;
  if (
    altHeld &&
    moho::QUEUE_DropCommandOnNode(*mSession, *mGraph, mCam->CameraGetView(), mousePos.x, mousePos.y, mCommandId)
  ) {
    moho::ReanchorCommandGraphDrawNode(*mGraph, mCommandId);
  } else {
    const moho::math::Vector3f surfacePoint = mCam->CameraScreenToSurface(mousePos);
    if (SelectPlannedFactoryOnOwnOrderClick(*mSession, mCommandId, surfacePoint, *eventData)) {
      moho::ReanchorCommandGraphDrawNode(*mGraph, mCommandId);
    } else {
      moho::ProcessCommandDrag(surfacePoint, *mGraph, mCommandId, true);
      // Added in our engine implementation (issue #480): Griff's undo of an earlier drag of this waypoint ends.
      if (moho::griff::undo::gAimed != nullptr) {
        moho::griff::undo::gAimed(mCommandId);
      }
    }
  }
  func_OnCommandDragEnd(const_cast<moho::SMauiEventData*>(eventData), mCommandId, mSession->mState);
  delete this;
}

/**
 * Drops the drag preview this dragger's command left on its `mMapAB0` draw node - `moho::ReanchorCommandGraphDrawNode`
 * re-anchors that node to the command's own real position.
 */
void moho::UICommandDragger::OnCurrentDraggerReplaced()
{
  moho::ReanchorCommandGraphDrawNode(*mGraph, mCommandId);
  delete this;
}

moho::CmdId moho::UI_DraggedCommandId()
{
  const auto* const dragger = dynamic_cast<const UICommandDragger*>(func_GetCurrentDragger());
  return dragger != nullptr ? dragger->mCommandId : -1;
}

/**
 * Returns the keycode lane associated with the current dragger.
 */
static std::int32_t func_GetCurrentDraggerKeycode()
{
  return sCurrentDraggerKeycode;
}

/**
 * Imports `/lua/ui/game/commandgraph.lua` and invokes `OnCommandDragBegin()` on the active UI Lua state. Invocation:
 * sole caller is `moho::UICommandDragger::UICommandDragger`, which tail-calls it with `mSession->mState`.
 */
static void func_OnCommandDragBegin(
  LuaPlus::LuaState* const state
)
{
  (void)InvokeUiLuaCallback(
    state, "/lua/ui/game/commandgraph.lua", "OnCommandDragBegin", [](LuaPlus::LuaFunction<void>& callbackFunction) {
    callbackFunction();
  }
  );
}

/**
 * Builds one Maui-event Lua payload and invokes `/lua/ui/game/commandgraph.lua:OnCommandDragEnd(event, cmdId)`. The
 * second argument is the dragged command's id.
 */
void func_OnCommandDragEnd(
  moho::SMauiEventData* const eventData,
  const std::int32_t commandId,
  LuaPlus::LuaState* const state
)
{
  LuaPlus::LuaObject eventObject{};
  (void)moho::CreateLuaEventObject(eventData, &eventObject, state);

  (void)InvokeUiLuaCallback(
    state,
    "/lua/ui/game/commandgraph.lua",
    "OnCommandDragEnd",
    [&eventObject, commandId](LuaPlus::LuaFunction<void>& callbackFunction) {
    callbackFunction(eventObject, commandId);
  }
  );
}

/**
 * EVT_MOUSE_EVENTS is the thirteen mouse rows, all bound to
 * OnMouseMove, in the order that macro lists them.
 */
BEGIN_EVENT_TABLE(
  moho::CMauiEventMapper,
  ShellEvtHandler
)
EVT_MOUSE_EVENTS(
  moho::CMauiEventMapper::OnMouseMove
)
EVT_KEY_UP(
  moho::CMauiEventMapper::OnKeyUp
)
EVT_KEY_DOWN(
  moho::CMauiEventMapper::OnKeyDown
)
EVT_CHAR(
  moho::CMauiEventMapper::OnChar
)
END_EVENT_TABLE()

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_PostDraggerL`.
 */
int moho::cfunc_PostDragger(
  lua_State* const luaContext
)
{
  return cfunc_PostDraggerL(ResolveBindingState(luaContext));
}

/**
 * Publishes the global `PostDragger(originFrame, keycode, dragger)` Lua
 * binder.
 */
moho::CScrLuaInitForm* moho::func_PostDragger_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "PostDragger", &moho::cfunc_PostDragger, nullptr, "<global>", kPostDraggerHelpText
  );
  return &binder;
}

/**
 * Initializes one `SMauiEventData` lane to the default unknown-event state
 * used by dragger posting paths.
 */
static moho::SMauiEventData* func_InitUnknownMauiEventData(
  moho::SMauiEventData* const eventData
) noexcept
{
  eventData->mEventType = moho::MET_Unknown;
  eventData->mMousePos.x = -1.0f;
  eventData->mMousePos.y = -1.0f;
  eventData->mWheelRotation = 0;
  eventData->mWheelData = 0;
  eventData->mKeyCode = 0;
  eventData->mRawKeyCode = 0;
  eventData->mModifiers = moho::MEM_None;
  eventData->mSource = nullptr;
  return eventData;
}

/**
 * Reads `(originFrame, keycode, dragger)` from Lua, normalizes mouse-button
 * key lanes, and posts one dragger activation payload.
 */
int moho::cfunc_PostDraggerL(
  LuaPlus::LuaState* const state
)
{
  // Changed in our engine implementation: the fourth argument, the control that owns the drag.
  const int argumentCount = lua_gettop(state->m_state);
  if (argumentCount != 3 && argumentCount != 4) {
    moho::SCR_ExpectExactArgs(state, 3, kPostDraggerHelpText);
  }

  CMauiFrame* originFrame = nullptr;
  if (lua_type(state->m_state, 1) != LUA_TNIL) {
    LuaPlus::LuaObject frameObject(LuaPlus::LuaStackObject(state, 1));
    originFrame = SCR_FromLua_CMauiFrame(frameObject, state);
  }

  std::int32_t keyCode = 0;
  if (lua_type(state->m_state, 2) == LUA_TNUMBER) {
    LuaPlus::LuaStackObject keyCodeArg(state, 2);
    if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&keyCodeArg, "integer");
    }
    keyCode = static_cast<std::int32_t>(lua_tonumber(state->m_state, 2));
  } else if (lua_isstring(state->m_state, 2) != 0) {
    LuaPlus::LuaStackObject keyCodeArg(state, 2);
    const char* keyCodeName = lua_tostring(state->m_state, 2);
    if (keyCodeName == nullptr) {
      LuaPlus::LuaStackObject::TypeError(&keyCodeArg, "string");
      keyCodeName = "";
    }

    EMauiKeyCode keyCodeEnum{};
    scfa::RRef keyCodeEnumRef = scfa::MakeRRef<moho::EMauiKeyCode>(&keyCodeEnum);
    SCR_GetEnum(state, keyCodeName, keyCodeEnumRef);
    keyCode = std::to_underlying(keyCodeEnum);
  }

  keyCode = NormalizePostDraggerKeycode(keyCode);
  if (!IsValidPostDraggerKeycode(keyCode)) {
    LuaPlus::LuaState::Error(state, kPostDraggerInvalidKeyError);
  }

  IMauiDragger* dragger = nullptr;
  if (lua_type(state->m_state, 3) != LUA_TNIL) {
    LuaPlus::LuaObject draggerObject(LuaPlus::LuaStackObject(state, 3));
    CMauiLuaDragger* const luaDragger = SCR_FromLua_CMauiLuaDragger(draggerObject, state);
    dragger = static_cast<IMauiDragger*>(luaDragger);
  }

  SMauiEventData eventData{};
  (void)func_InitUnknownMauiEventData(&eventData);
  eventData.mKeyCode = keyCode;

  CMauiControl* owner = nullptr;
  if (argumentCount == 4 && lua_type(state->m_state, 4) != LUA_TNIL) {
    LuaPlus::LuaObject ownerObject(LuaPlus::LuaStackObject(state, 4));
    owner = SCR_FromLua_CMauiControl(ownerObject, state);
  }

  func_PostDragger(originFrame, dragger, &eventData);
  sCurrentDraggerOwner.ResetFromObject(func_GetCurrentDragger() != nullptr ? owner : nullptr);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiLuaDraggerDestroyL`.
 */
int moho::cfunc_CMauiLuaDraggerDestroy(
  lua_State* const luaContext
)
{
  return cfunc_CMauiLuaDraggerDestroyL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiLuaDragger:Destroy()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiLuaDraggerDestroy_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "Destroy",
    &moho::cfunc_CMauiLuaDraggerDestroy,
    &moho::CScrLuaMetatableFactory<moho::CMauiLuaDragger>::Instance(),
    "CMauiLuaDragger",
    kCMauiLuaDraggerDestroyHelpText
  );
  return &binder;
}

/**
 * Resolves one optional `CMauiLuaDragger` and executes scalar deleting
 * destructor semantics when present.
 */
int moho::cfunc_CMauiLuaDraggerDestroyL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiLuaDraggerDestroyHelpText);

  LuaPlus::LuaObject draggerObject(LuaPlus::LuaStackObject(state, 1));
  CMauiLuaDragger* const dragger = ResolveCMauiLuaDraggerOptionalOrError(draggerObject, state);
  delete dragger;

  return 1;
}

void moho::UI_ClearCurrentDragger()
{
  if (func_GetCurrentDraggerKeycode() != 0) {
    sCurrentDraggerKeycode = 0;
  }
  sCurrentDragger.UnlinkFromOwnerChain();
  sCurrentDraggerKeycode = 0;
  sCurrentDraggerOwner.ResetFromObject(nullptr);
}
