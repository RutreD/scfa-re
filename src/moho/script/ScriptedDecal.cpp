// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/lua/ScrLuaUserData.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/script/ScriptedDecal.h"
#include "moho/lua/CScrLuaObjectFactory.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <typeinfo>

#include "lua/LuaRuntimeTypes.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaClassBinder.h"
#include "moho/lua/SCR_FromLua.h"
#include "moho/math/Vector3f.h"
#include "moho/mesh/Mesh.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/render/camera/CameraImpl.h"
#include "moho/render/CWldTerrainDecal.h"
#include "moho/render/RCamManager.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/script/CScriptEvent.h"
#include "moho/script/ScriptedDecalPlacement.h"
#include "moho/terrain/splat/CWldSplat.h"
#include "moho/math/Vector2.h"
#include "moho/ui/UiPlacement.h"

using namespace moho;

/**
 * Added in our engine implementation: helpers shared with the file these
 * functions came from.
 */
namespace
{
  constexpr const char* kDestroyedGameObjectError = "Game object has been discarded";
  constexpr const char* kExpectedGameObjectError = "A game object is required. (Did you use '.' where ':' belongs?)";
  constexpr const char* kIncorrectGameObjectTypeError =
    "Wrong type of game object.  (Did you call it using '.' instead of ':'?)";
} // namespace

namespace moho
{
  template <>
  class CScrLuaMetatableFactory<ScriptedDecal> final : public CScrLuaObjectFactory
  {
  public:
    CScrLuaMetatableFactory();

    [[nodiscard]] static CScrLuaMetatableFactory& Instance();

  protected:
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    static CScrLuaMetatableFactory sInstance;
  };
} // namespace moho

namespace
{
  constexpr const char* kScriptedDecalLuaClassName = "ScriptedDecal";

  constexpr const char* kScriptedDecalSetTextureName = "SetTexture";
  constexpr const char* kScriptedDecalSetTextureHelpText = "Set the texture and add it to the decal manager";
  constexpr const char* kScriptedDecalSetScaleName = "SetScale";
  constexpr const char* kScriptedDecalSetScaleHelpText = "Scale the text";
  constexpr const char* kScriptedDecalSetPositionByScreenName = "SetPositionByScreen";
  constexpr const char* kScriptedDecalSetPositionByScreenHelpText =
    "Set the position based on screen space mouse coords";
  constexpr const char* kScriptedDecalSetPositionName = "SetPosition";
  constexpr const char* kScriptedDecalSetPositionHelpText = "Set the position based on wolrd coords";
  constexpr const char* kScriptedDecalSetOrientationName = "SetOrientation";
  constexpr const char* kScriptedDecalSetOrientationHelpText =
    "Set the heading in radians about +y; the decal stays centred on its position";
  constexpr const char* kScriptedDecalDestroyName = "Destroy";
  constexpr const char* kScriptedDecalDestroyHelpText = "Kill it";
  constexpr const char* kScriptedDecalCreateDecalName = "_c_CreateDecal";
  constexpr const char* kScriptedDecalCreateDecalHelpText = "Create a decal in the user layer";

  [[nodiscard]] scfa::RRef MakeScriptedDecalRef(
    ScriptedDecal* object
  )
  {
    scfa::RRef ref{};
    ref.mObj = object;
    ref.mType = scfa::RTypeOf<ScriptedDecal>();
    return ref;
  }

} // namespace

CScrLuaMetatableFactory<ScriptedDecal> CScrLuaMetatableFactory<ScriptedDecal>::sInstance{};

CScrLuaMetatableFactory<ScriptedDecal>::CScrLuaMetatableFactory()
  : CScrLuaObjectFactory(CScrLuaObjectFactory::AllocateFactoryObjectIndex())
{}

CScrLuaMetatableFactory<ScriptedDecal>& CScrLuaMetatableFactory<ScriptedDecal>::Instance()
{
  return sInstance;
}

LuaPlus::LuaObject CScrLuaMetatableFactory<ScriptedDecal>::Create(
  LuaPlus::LuaState* const state
)
{
  return SCR_CreateSimpleMetatable(state);
}

scfa::RType* ScriptedDecal::sType = nullptr;

/**
 * Initializes one scripted decal from the active world session and the
 * supplied Lua object payload.
 */
ScriptedDecal::ScriptedDecal(
  CWldSession* const session,
  LuaPlus::LuaObject luaObject
)
  : CScriptObject()
  , mDecal{}
  , mDynamicTexture{}
  , mDecalManager(session->mWldMap->mTerrainRes->GetDecalManager())
  , mWorldCamera(CAM_GetManager()->GetCamera("WorldCamera"))
  , mScale{1.0f, 1.0f, 1.0f} // `mWorldPosition` is zeroed below because `SetScale` reads it
                             // before any `SetPosition` supplies one - FAF's cursor decals are built as
                             // SetTexture/SetScale and only positioned on the next frame. Zeroing it
                             // keeps that first frame's decal at the map origin instead of at whatever
                             // the allocator left behind.
  , mWorldPosition{}
  , mHeading(0.0f)
{
  SetLuaObject(luaObject);
}

/**
 * Hands this decal's terrain decal back to the manager. The weak lane's own
 * unlink.
 */
ScriptedDecal::~ScriptedDecal()
{
  if (CWldTerrainDecal* const decal = mDecal.GetObjectPtr(); decal != nullptr) {
    mDecalManager->DestroyDecal(decal);
  }
}

scfa::RType* ScriptedDecal::GetClass() const
{
  return scfa::RTypeOf<ScriptedDecal>();
}

scfa::RRef ScriptedDecal::GetDerivedObjectRef()
{
  return MakeScriptedDecalRef(this);
}

/**
 * Unwraps Lua callback state and forwards to `cfunc__c_CreateDecalL`.
 */
int moho::cfunc__c_CreateDecal(
  lua_State* const luaContext
)
{
  return cfunc__c_CreateDecalL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `_c_CreateDecal`.
 */
moho::CScrLuaInitForm* moho::func__c_CreateDecal_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kScriptedDecalCreateDecalName,
    &moho::cfunc__c_CreateDecal,
    nullptr,
    "<global>",
    kScriptedDecalCreateDecalHelpText
  );
  return &binder;
}

/**
 * Creates one scripted decal from the active world session and returns its
 * Lua object, or nil when no session is active.
 */
int moho::cfunc__c_CreateDecalL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kScriptedDecalCreateDecalHelpText);

  if (CWldSession* const session = WLD_GetActiveSession(); session != nullptr) {
    const LuaPlus::LuaObject decalObject(LuaPlus::LuaStackObject(state, 1));
    ScriptedDecal* const decal = new ScriptedDecal(session, decalObject);
    decal->mLuaObj.PushStack(state);
    return 1;
  }

  lua_pushnil(rawState);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Stores one world-space position, places the decal quad's corner so it is centred on that point at the current
 * heading, and republishes the terrain decal's transform. A NaN position is dropped without touching any lane.
 */
void ScriptedDecal::SetPosition(
  const moho::math::Vector3f& worldPosition
)
{
  if (!IsValidVector3f(worldPosition)) {
    return;
  }

  if (mDecalManager != nullptr) {
    mDecalManager->MarkPendingChanges();
  }

  mWorldPosition = worldPosition;
  const ScriptedDecalCorner corner =
    ScriptedDecalCornerForCentre(worldPosition.x, worldPosition.z, mScale.x, mScale.z, mHeading);

  // Skipping is the only divergence, and it only covers the case the original
  // crashed in.
  if (CWldTerrainDecal* const decal = mDecal.GetObjectPtr(); decal != nullptr) {
    decal->mPosition = moho::math::Vector3f{corner.x, worldPosition.y, corner.z};
    decal->Update();
  }
}

/**
 * Projects one screen-space point onto the terrain through the world camera
 * and applies the resulting world-space position.
 */
void ScriptedDecal::SetPositionByScreen(
  const moho::math::Vector2f& screenPoint
)
{
  SetPosition(mWorldCamera->CameraScreenToSurface(screenPoint));
}

/**
 * Resizes this decal and the terrain decal it owns, then reapplies the current
 * position so the quad stays centred on it.
 */
void ScriptedDecal::SetScale(
  const moho::math::Vector3f& scale
)
{
  mScale = scale;

  // Same missing null test as `SetPosition` above,.
  if (CWldTerrainDecal* const decal = mDecal.GetObjectPtr(); decal != nullptr) {
    decal->mScale = scale;
    decal->Update();
  }

  SetPosition(mWorldPosition);
}

/**
 * Loads one texture by path and rebuilds this decal's terrain decal around it. The previous decal is handed back to the
 * manager.
 */
void ScriptedDecal::SetTexture(
  const char* const texturePath
)
{
  if (CWldTerrainDecal* const previousDecal = mDecal.GetObjectPtr(); previousDecal != nullptr) {
    mDecalManager->DestroyDecal(previousDecal);
  }

  ID3DDeviceResources::TextureResourceHandle loadedTexture;
  D3D_GetDevice()->GetResources()->GetTexture(loadedTexture, texturePath, 0, true);
  mDynamicTexture = loadedTexture;

  if (!mDynamicTexture) {
    return;
  }

  CWldTerrainDecal* const decal = mDecalManager->LoadDecal(nullptr);
  mDecal.Set(decal);

  decal->mFidelity = 0;
  decal->mType = WldTerrainDecalType_WaterAlbedo;
  decal->SetName(texturePath, 0);
  decal->mNearCutoff = 0.0f;
  decal->mCutoffLOD = std::numeric_limits<float>::max();
  decal->mEntry.UpdateDissolveCutoff(std::numeric_limits<float>::max());
  decal->EnableFlatOptimization(false);
  // Added in our engine implementation: the replacement decal keeps the heading
  // `SetOrientation` gave the previous one (0 when it was never called).
  decal->mOrientation = moho::math::Vector3f{0.0f, mHeading, 0.0f};
  mDecalManager->AddSplat(decal);
}

/**
 * Added in our engine implementation. Stores the heading, hands it to the terrain decal as its yaw and places the quad
 * again so it turns about the current centre.
 */
void ScriptedDecal::SetOrientation(
  const float heading
)
{
  if (!std::isfinite(heading)) {
    return;
  }

  mHeading = heading;
  if (CWldTerrainDecal* const decal = mDecal.GetObjectPtr(); decal != nullptr) {
    decal->mOrientation = moho::math::Vector3f{0.0f, heading, 0.0f};
  }

  SetPosition(mWorldPosition);
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_ScriptedDecalSetTextureL`.
 */
int moho::cfunc_ScriptedDecalSetTexture(
  lua_State* const luaContext
)
{
  return cfunc_ScriptedDecalSetTextureL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `ScriptedDecal:SetTexture(path)` Lua binder.
 */
CScrLuaInitForm* moho::func_ScriptedDecalSetTexture_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kScriptedDecalSetTextureName,
    &moho::cfunc_ScriptedDecalSetTexture,
    &CScrLuaMetatableFactory<ScriptedDecal>::Instance(),
    kScriptedDecalLuaClassName,
    kScriptedDecalSetTextureHelpText
  );
  return &binder;
}

/**
 * Validates one scripted decal plus one texture-path string, then applies the texture.
 */
int moho::cfunc_ScriptedDecalSetTextureL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kScriptedDecalSetTextureHelpText);

  const LuaPlus::LuaObject decalObject(LuaPlus::LuaStackObject(state, 1));
  ScriptedDecal* const decal = SCR_FromLua_ScriptedDecal(decalObject, state);

  const char* const texturePath = lua_tostring(rawState, 2);
  if (texturePath == nullptr) {
    LuaPlus::LuaStackObject textureArg(state, 2);
    LuaPlus::LuaStackObject::TypeError(&textureArg, "string");
    return 0;
  }

  decal->SetTexture(texturePath);
  return 0;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_ScriptedDecalSetScaleL`.
 */
int moho::cfunc_ScriptedDecalSetScale(
  lua_State* const luaContext
)
{
  return cfunc_ScriptedDecalSetScaleL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `ScriptedDecal:SetScale(scaleVec3)` Lua binder.
 */
CScrLuaInitForm* moho::func_ScriptedDecalSetScale_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kScriptedDecalSetScaleName,
    &moho::cfunc_ScriptedDecalSetScale,
    &CScrLuaMetatableFactory<ScriptedDecal>::Instance(),
    kScriptedDecalLuaClassName,
    kScriptedDecalSetScaleHelpText
  );
  return &binder;
}

/**
 * Reads one scale vector, updates runtime decal scale lanes, and reapplies position.
 */
int moho::cfunc_ScriptedDecalSetScaleL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kScriptedDecalSetScaleHelpText);

  const LuaPlus::LuaObject decalObject(LuaPlus::LuaStackObject(state, 1));
  ScriptedDecal* const decal = SCR_FromLua_ScriptedDecal(decalObject, state);

  const LuaPlus::LuaObject scaleObject(LuaPlus::LuaStackObject(state, 2));
  const moho::math::Vector3f scale = SCR_FromLuaCopy<moho::math::Vector3f>(scaleObject);
  decal->SetScale(scale);
  return 0;
}

/**
 * Unwraps Lua callback context and forwards to
 * `cfunc_ScriptedDecalSetPositionByScreenL`.
 */
int moho::cfunc_ScriptedDecalSetPositionByScreen(
  lua_State* const luaContext
)
{
  return cfunc_ScriptedDecalSetPositionByScreenL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `ScriptedDecal:SetPositionByScreen(screenPoint)` Lua binder.
 */
CScrLuaInitForm* moho::func_ScriptedDecalSetPositionByScreen_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kScriptedDecalSetPositionByScreenName,
    &moho::cfunc_ScriptedDecalSetPositionByScreen,
    &CScrLuaMetatableFactory<ScriptedDecal>::Instance(),
    kScriptedDecalLuaClassName,
    kScriptedDecalSetPositionByScreenHelpText
  );
  return &binder;
}

/**
 * Converts one screen-space point via world camera projection and applies it.
 */
int moho::cfunc_ScriptedDecalSetPositionByScreenL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kScriptedDecalSetPositionByScreenHelpText);

  const LuaPlus::LuaObject decalObject(LuaPlus::LuaStackObject(state, 1));
  ScriptedDecal* const decal = SCR_FromLua_ScriptedDecal(decalObject, state);

  const LuaPlus::LuaObject screenPointObject(LuaPlus::LuaStackObject(state, 2));
  const moho::math::Vector2f screenPoint = SCR_FromLuaCopy<moho::math::Vector2f>(screenPointObject);
  // Changed in our engine implementation (issue #1113): Lua's points are in units of the interface.
  const float pixels = moho::UI_PixelsPerUnit();
  decal->SetPositionByScreen(moho::math::Vector2f(screenPoint.x * pixels, screenPoint.y * pixels));
  return 0;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_ScriptedDecalSetPositionL`.
 */
int moho::cfunc_ScriptedDecalSetPosition(
  lua_State* const luaContext
)
{
  return cfunc_ScriptedDecalSetPositionL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `ScriptedDecal:SetPosition(worldPoint)` Lua binder.
 */
CScrLuaInitForm* moho::func_ScriptedDecalSetPosition_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kScriptedDecalSetPositionName,
    &moho::cfunc_ScriptedDecalSetPosition,
    &CScrLuaMetatableFactory<ScriptedDecal>::Instance(),
    kScriptedDecalLuaClassName,
    kScriptedDecalSetPositionHelpText
  );
  return &binder;
}

/**
 * Reads one world-space vector argument and applies it via `ScriptedDecal::SetPosition`.
 */
int moho::cfunc_ScriptedDecalSetPositionL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kScriptedDecalSetPositionHelpText);

  const LuaPlus::LuaObject decalObject(LuaPlus::LuaStackObject(state, 1));
  ScriptedDecal* const decal = SCR_FromLua_ScriptedDecal(decalObject, state);

  const LuaPlus::LuaObject worldPointObject(LuaPlus::LuaStackObject(state, 2));
  const moho::math::Vector3f worldPoint = SCR_FromLuaCopy<moho::math::Vector3f>(worldPointObject);
  decal->SetPosition(worldPoint);
  return 0;
}

/**
 * Added in our engine implementation.
 *
 * Unwraps Lua callback context and forwards to `cfunc_ScriptedDecalSetOrientationL`.
 */
int moho::cfunc_ScriptedDecalSetOrientation(
  lua_State* const luaContext
)
{
  return cfunc_ScriptedDecalSetOrientationL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Added in our engine implementation.
 *
 * Publishes the `ScriptedDecal:SetOrientation(heading)` Lua binder.
 */
CScrLuaInitForm* moho::func_ScriptedDecalSetOrientation_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kScriptedDecalSetOrientationName,
    &moho::cfunc_ScriptedDecalSetOrientation,
    &CScrLuaMetatableFactory<ScriptedDecal>::Instance(),
    kScriptedDecalLuaClassName,
    kScriptedDecalSetOrientationHelpText
  );
  return &binder;
}

/**
 * Added in our engine implementation.
 *
 * Reads one heading in radians and applies it via `ScriptedDecal::SetOrientation`.
 */
int moho::cfunc_ScriptedDecalSetOrientationL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kScriptedDecalSetOrientationHelpText);

  const LuaPlus::LuaObject decalObject(LuaPlus::LuaStackObject(state, 1));
  ScriptedDecal* const decal = SCR_FromLua_ScriptedDecal(decalObject, state);

  lua_State* const rawState = state->m_state;
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject headingArg(state, 2);
    LuaPlus::LuaStackObject::TypeError(&headingArg, "number");
    return 0;
  }

  decal->SetOrientation(static_cast<float>(lua_tonumber(rawState, 2)));
  return 0;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_ScriptedDecalDestroyL`.
 */
int moho::cfunc_ScriptedDecalDestroy(
  lua_State* const luaContext
)
{
  return cfunc_ScriptedDecalDestroyL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `ScriptedDecal:Destroy()` Lua binder.
 */
CScrLuaInitForm* moho::func_ScriptedDecalDestroy_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kScriptedDecalDestroyName,
    &moho::cfunc_ScriptedDecalDestroy,
    &CScrLuaMetatableFactory<ScriptedDecal>::Instance(),
    kScriptedDecalLuaClassName,
    kScriptedDecalDestroyHelpText
  );
  return &binder;
}

/**
 * Resolves one scripted decal object and destroys it through virtual delete lane.
 */
int moho::cfunc_ScriptedDecalDestroyL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kScriptedDecalDestroyHelpText);

  const LuaPlus::LuaObject decalObject(LuaPlus::LuaStackObject(state, 1));
  ScriptedDecal* const decal = SCR_FromLua_ScriptedDecal(decalObject, state);
  if (decal != nullptr) {
    delete decal;
  }

  return 0;
}

namespace
{
  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  CScrLuaInitForm* register_moho_userDecal_methods_ClassBinder()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_UserLuaInitSet(),
      "moho.userDecal_methods",
      &CScrLuaMetatableFactory<ScriptedDecal>::Instance(),
      kScriptedDecalLuaClassName,
      ""
    );
    return &binder;
  }

  struct ScriptedDecalLuaFuncDefBootstrap
  {
    ScriptedDecalLuaFuncDefBootstrap()
    {
      (void)::moho::func__c_CreateDecal_LuaFuncDef();
      (void)register_moho_userDecal_methods_ClassBinder();
      (void)::moho::func_ScriptedDecalSetTexture_LuaFuncDef();
      (void)::moho::func_ScriptedDecalSetScale_LuaFuncDef();
      (void)::moho::func_ScriptedDecalSetPositionByScreen_LuaFuncDef();
      (void)::moho::func_ScriptedDecalSetPosition_LuaFuncDef();
      // Added in our engine implementation.
      (void)::moho::func_ScriptedDecalSetOrientation_LuaFuncDef();
      (void)::moho::func_ScriptedDecalDestroy_LuaFuncDef();
    }
  };

  const ScriptedDecalLuaFuncDefBootstrap gScriptedDecalLuaFuncDefBootstrap{};
} // namespace

/**
 * Converts one Lua `_c_object` payload to `ScriptedDecal*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
ScriptedDecal* moho::SCR_FromLua_ScriptedDecal(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* state
)
{
  CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(object);
  if (!scriptObjectSlot) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kExpectedGameObjectError);
    return nullptr;
  }

  CScriptObject* const scriptObject = *scriptObjectSlot;
  if (!scriptObject) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kDestroyedGameObjectError);
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<ScriptedDecal>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<ScriptedDecal*>(upcast.mObj);
}
