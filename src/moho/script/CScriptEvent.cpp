// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/lua/ScrLuaUserData.h"
#include "CScriptEvent.h"

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <new>
#include <string>
#include <typeinfo>

#include "scfa/core/utils/Global.h"
#include "moho/ai/CAimManipulator.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiBrain.h"
#include "moho/ai/CAiNavigatorImpl.h"
#include "moho/ai/CAiPersonality.h"
#include "moho/animation/CAniActor.h"
#include "moho/ai/CBuilderArmManipulator.h"
#include "moho/animation/CSlaveManipulator.h"
#include "moho/animation/CThrustManipulator.h"
#include "moho/animation/CSlideManipulator.h"
#include "moho/animation/CAnimationManipulator.h"
#include "moho/animation/IAniManipulator.h"
#include "moho/audio/HSound.h"
#include "moho/collision/CCollisionManipulator.h"
#include "moho/debug/CPathDebugger.h"
#include "moho/effects/rendering/IEffect.h"
#include "moho/entity/Entity.h"
#include "moho/entity/MotorFallDown.h"
#include "moho/entity/Prop.h"
#include "moho/entity/UserEntity.h"
#include "moho/projectile/Projectile.h"
#include "moho/render/CDecalHandle.h"
#include "moho/render/camera/CameraImpl.h"
#include "moho/misc/StatItem.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/script/CUnitScriptTask.h"
#include "moho/script/ScriptedDecal.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/CPlatoon.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"
#include "moho/unit/core/UserUnit.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/reflection/Reflection.h"

using namespace moho;

namespace moho
{
  extern bool lua_FastBindings; // CScriptObject.cpp
} // namespace moho

namespace
{

  /**
   * Materializes the startup `CScriptEventTypeInfo` object and pre-registers
   * reflected metadata for `typeid(CScriptEvent)`.
   */
  [[nodiscard]] scfa::RType* PreRegisterCScriptEventTypeInfo()
  {
    static moho::CScriptEventTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(CScriptEvent), &sInstance);
    return &sInstance;
  }

  scfa::RType* CachedCBoneEntityManipulatorType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CBoneEntityManipulator");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CBoneEntityManipulator");
    }
    return cached;
  }

  scfa::RType* CachedCBuilderArmManipulatorType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CBuilderArmManipulator");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CBuilderArmManipulator");
    }
    return cached;
  }

  scfa::RType* CachedCSlaveManipulatorType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CSlaveManipulator");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CSlaveManipulator");
    }
    return cached;
  }

  scfa::RType* CachedCThrustManipulatorType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CThrustManipulator");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CThrustManipulator");
    }
    return cached;
  }

  scfa::RType* CachedCSlideManipulatorType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CSlideManipulator");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CSlideManipulator");
    }
    return cached;
  }

  scfa::RType* CachedCUnitCommandType()
  {
    return CUnitCommand::StaticGetClass();
  }

  scfa::RType* CachedCDamageType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CDamage");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CDamage");
    }
    return cached;
  }

  scfa::RType* CachedCMauiBorderType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CMauiBorder");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CMauiBorder");
    }
    return cached;
  }

  scfa::RType* CachedCMauiMeshType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CMauiMesh");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CMauiMesh");
    }
    return cached;
  }

  scfa::RType* CachedCDiscoveryServiceType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CDiscoveryService");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CDiscoveryService");
    }
    return cached;
  }

  scfa::RType* CachedCollisionBeamEntityType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CollisionBeamEntity");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CollisionBeamEntity");
    }
    return cached;
  }

  scfa::RType* CachedCMatchLobbyType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CLobby");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CLobby");
    }
    return cached;
  }

  scfa::RType* CachedCUIWorldViewType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CUIWorldView");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CUIWorldView");
    }
    return cached;
  }

  scfa::RType* CachedCUIWorldMeshType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CUIWorldMesh");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CUIWorldMesh");
    }
    return cached;
  }

  scfa::RType* CachedCMauiHistogramType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CMauiHistogram");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CMauiHistogram");
    }
    return cached;
  }

  scfa::RType* CachedCUIMapPreviewType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CUIMapPreview");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CUIMapPreview");
    }
    return cached;
  }

  scfa::RType* CachedCMauiCursorType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CMauiCursor");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CMauiCursor");
    }
    return cached;
  }

  scfa::RType* CachedCMauiItemListType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CMauiItemList");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CMauiItemList");
    }
    return cached;
  }

  scfa::RType* CachedCMauiMovieType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CMauiMovie");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CMauiMovie");
    }
    return cached;
  }

  scfa::RType* CachedCMauiScrollbarType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CMauiScrollbar");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CMauiScrollbar");
    }
    return cached;
  }

  scfa::RType* CachedCMauiTextType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CMauiText");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CMauiText");
    }
    return cached;
  }

  scfa::RType* CachedCMauiControlType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CMauiControl");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CMauiControl");
    }
    return cached;
  }

  scfa::RType* CachedCMauiEditType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CMauiEdit");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CMauiEdit");
    }
    return cached;
  }

  scfa::RType* CachedCMauiBitmapType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CMauiBitmap");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CMauiBitmap");
    }
    return cached;
  }

  scfa::RType* CachedCMauiFrameType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CMauiFrame");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CMauiFrame");
    }
    return cached;
  }

  scfa::RType* CachedCMauiLuaDraggerType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("CMauiLuaDragger");
    }
    if (!cached) {
      cached = scfa::REF_FindTypeNamed("Moho::CMauiLuaDragger");
    }
    return cached;
  }

  constexpr const char* kExpectedGameObjectError = "A game object is required. (Did you use '.' where ':' belongs?)";
  constexpr const char* kDestroyedGameObjectError = "Game object has been discarded";
  constexpr const char* kIncorrectGameObjectTypeError =
    "Wrong type of game object.  (Did you call it using '.' instead of ':'?)";

  [[nodiscard]]
  scfa::RRef CreateScriptEventRefOwned()
  {
    scfa::RRef out{};
    auto* const event = static_cast<CScriptEvent*>(::operator new(sizeof(CScriptEvent)));
    new (event) CScriptEvent();
    out = scfa::MakeRRef<moho::CScriptEvent>(event);
    return out;
  }

  void DeleteScriptEventOwned(
    void* object
  )
  {
    delete static_cast<CScriptEvent*>(object);
  }

  [[nodiscard]]
  scfa::RRef ConstructScriptEventRefInPlace(
    void* objectStorage
  )
  {
    auto* const event = static_cast<CScriptEvent*>(objectStorage);
    if (event) {
      new (event) CScriptEvent();
    }
    scfa::RRef out{};
    out = scfa::MakeRRef<moho::CScriptEvent>(event);
    return out;
  }

  void DestroyScriptEventInPlace(
    void* object
  )
  {
    auto* const event = static_cast<CScriptEvent*>(object);
    if (event) {
      event->~CScriptEvent();
    }
  }

  /**
   * Assigns `newRefFunc_` and `ctorRefFunc_` callback lanes on one RType.
   */
  scfa::RType* ConfigureScriptEventRefCreateCallbacks(
    scfa::RType* const typeInfo
  )
  {
    typeInfo->newRefFunc_ = &CreateScriptEventRefOwned;
    typeInfo->ctorRefFunc_ = &ConstructScriptEventRefInPlace;
    return typeInfo;
  }

  /**
   * Assigns `deleteFunc_` and `dtrFunc_` callback lanes on one RType.
   */
  scfa::RType* ConfigureScriptEventRefDestroyCallbacks(
    scfa::RType* const typeInfo
  )
  {
    typeInfo->deleteFunc_ = &DeleteScriptEventOwned;
    typeInfo->dtrFunc_ = &DestroyScriptEventInPlace;
    return typeInfo;
  }

  /**
   * Assigns all reflection object-lifecycle callback lanes on one RType.
   */
  scfa::RType* ConfigureScriptEventRefCallbacks(
    scfa::RType* const typeInfo
  )
  {
    (void)ConfigureScriptEventRefCreateCallbacks(typeInfo);
    (void)ConfigureScriptEventRefDestroyCallbacks(typeInfo);
    return typeInfo;
  }

} // namespace

namespace moho
{
  scfa::RType* CScriptEvent::sType = nullptr;
}

CScriptEvent::CScriptEvent() {}

CScriptEvent::CScriptEvent(
  const LuaPlus::LuaObject& scriptFactory
)
  : CTaskEvent()
  , CScriptObject(scriptFactory, LuaPlus::LuaObject{}, LuaPlus::LuaObject{}, LuaPlus::LuaObject{})
{}

CScriptEvent::~CScriptEvent() {}

scfa::RType* CScriptEvent::GetClass() const
{
  return scfa::RTypeOf<CScriptEvent>();
}

/**
 * Lazily resolves the distinct event descriptor rather than its script-object base.
 */
scfa::RType* CScriptEvent::StaticGetClass()
{
  return scfa::RTypeOf<CScriptEvent>();
}

scfa::RRef CScriptEvent::GetDerivedObjectRef()
{
  scfa::RRef out{};
  out = scfa::MakeRRef<moho::CScriptEvent>(this);
  return out;
}

void CScriptEvent::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  scfa::RRef ownerRef{};

  scfa::RType* const taskEventType = scfa::RTypeOf<CTaskEvent>();
  archive->Read(taskEventType, static_cast<CTaskEvent*>(this), ownerRef);

  scfa::RType* scriptObjectType = CScriptObject::sType;
  if (!scriptObjectType) {
    scriptObjectType = scfa::LookupRType(typeid(CScriptObject));
    CScriptObject::sType = scriptObjectType;
  }
  archive->Read(scriptObjectType, static_cast<CScriptObject*>(this), ownerRef);
}

void CScriptEvent::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  scfa::RRef ownerRef{};

  scfa::RType* const taskEventType = scfa::RTypeOf<CTaskEvent>();
  archive->Write(taskEventType, static_cast<const CTaskEvent*>(this), ownerRef);

  scfa::RType* scriptObjectType = CScriptObject::sType;
  if (!scriptObjectType) {
    scriptObjectType = scfa::LookupRType(typeid(CScriptObject));
    CScriptObject::sType = scriptObjectType;
  }
  archive->Write(scriptObjectType, static_cast<const CScriptObject*>(this), ownerRef);
}

CScriptObject* moho::SCR_GetScriptObjectFromLuaObject(
  const LuaPlus::LuaObject& object
)
{
  CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(object);
  if (!scriptObjectSlot) {
    return nullptr;
  }

  return *scriptObjectSlot;
}

CScriptObject** moho::SCR_FromLua_CScriptObject(
  const LuaPlus::LuaObject& object
)
{
  return moho::SCR_ScriptObjectSlot(object);
}

/**
 * Converts one Lua `_c_object` payload to `CScriptEvent*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CScriptEvent* moho::SCR_FromLua_CScriptEvent(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<CScriptEvent>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CScriptEvent*>(upcast.mObj);
}

Unit* moho::SCR_FromLua_Unit(
  const LuaPlus::LuaObject& object
)
{
  LuaPlus::LuaState* const activeState = object.GetActiveState();
  CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(object);
  if (!scriptObjectSlot) {
    luaL_error(activeState ? activeState->GetActiveCState() : nullptr, kExpectedGameObjectError);
    return nullptr;
  }

  CScriptObject* const scriptObject = *scriptObjectSlot;
  if (!scriptObject) {
    luaL_error(activeState ? activeState->GetActiveCState() : nullptr, kDestroyedGameObjectError);
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<Unit>());
  if (!upcast.mObj) {
    luaL_error(activeState ? activeState->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<Unit*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CUnitScriptTask*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CUnitScriptTask* moho::SCR_FromLua_CUnitScriptTask(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<CUnitScriptTask>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CUnitScriptTask*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `UnitWeapon*` and raises Lua errors
 * for missing, destroyed, or type-mismatched game objects.
 */
UnitWeapon* moho::SCR_FromLua_UnitWeapon(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<UnitWeapon>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSleep): a script call on a weapon may change what its
    // aim manipulator does.
    if (auto* const weapon = static_cast<UnitWeapon*>(upcast.mObj); weapon != nullptr && weapon->mUnit != nullptr) {
      POSE_WakeActor(weapon->mUnit->AniActor);
    }
#endif
    return static_cast<UnitWeapon*>(upcast.mObj);
  }
}

/**
 * Converts one Lua `_c_object` payload to `UnitWeapon*`; raises Lua errors for missing payload or wrong runtime type,
 * and returns nullptr for destroyed game objects.
 */
UnitWeapon* moho::SCR_FromLua_UnitWeaponOpt(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
)
{
  CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(object);
  if (!scriptObjectSlot) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kExpectedGameObjectError);
    return nullptr;
  }

  CScriptObject* const scriptObject = *scriptObjectSlot;
  if (!scriptObject) {
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<UnitWeapon>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<UnitWeapon*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CAimManipulator*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CAimManipulator* moho::SCR_FromLua_CAimManipulator(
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<CAimManipulator>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSleep): a script call on a manipulator may change what
    // its pose step does.
    if (auto* const manipulator = static_cast<CAimManipulator*>(upcast.mObj); manipulator != nullptr) {
      POSE_WakeActor(static_cast<IAniManipulator*>(manipulator)->mOwnerActor);
    }
#endif
    return static_cast<CAimManipulator*>(upcast.mObj);
  }
}

/**
 * Converts one Lua `_c_object` payload to `CBoneEntityManipulator*` and raises
 * Lua errors for missing, destroyed, or type-mismatched game objects.
 */
CBoneEntityManipulator* moho::SCR_FromLua_CBoneEntityManipulator(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RType* const manipulatorType = CachedCBoneEntityManipulatorType();
  const scfa::RRef upcast = manipulatorType ? scfa::REF_UpcastPtr(sourceRef, manipulatorType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSleep): a script call on a manipulator may change what
    // its pose step does.
    if (auto* const manipulator = static_cast<CBoneEntityManipulator*>(upcast.mObj); manipulator != nullptr) {
      POSE_WakeActor(static_cast<IAniManipulator*>(manipulator)->mOwnerActor);
    }
#endif
    return static_cast<CBoneEntityManipulator*>(upcast.mObj);
  }
}

/**
 * Converts one Lua `_c_object` payload to `CBuilderArmManipulator*` and
 * raises Lua errors for missing, destroyed, or type-mismatched game objects.
 */
CBuilderArmManipulator* moho::SCR_FromLua_CBuilderArmManipulator(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RType* const builderArmType = CachedCBuilderArmManipulatorType();
  const scfa::RRef upcast = builderArmType ? scfa::REF_UpcastPtr(sourceRef, builderArmType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSleep): a script call on a manipulator may change what
    // its pose step does.
    if (auto* const manipulator = static_cast<CBuilderArmManipulator*>(upcast.mObj); manipulator != nullptr) {
      POSE_WakeActor(static_cast<IAniManipulator*>(manipulator)->mOwnerActor);
    }
#endif
    return static_cast<CBuilderArmManipulator*>(upcast.mObj);
  }
}

/**
 * Converts one Lua `_c_object` payload to `CCollisionManipulator*` and raises
 * Lua errors for missing, destroyed, or type-mismatched game objects.
 */
CCollisionManipulator* moho::SCR_FromLua_CCollisionManipulator(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<CCollisionManipulator>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSleep): a script call on a manipulator may change what
    // its pose step does.
    if (auto* const manipulator = static_cast<CCollisionManipulator*>(upcast.mObj); manipulator != nullptr) {
      POSE_WakeActor(static_cast<IAniManipulator*>(manipulator)->mOwnerActor);
    }
#endif
    return static_cast<CCollisionManipulator*>(upcast.mObj);
  }
}

/**
 * Converts one Lua `_c_object` payload to `IAniManipulator*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
IAniManipulator* moho::SCR_FromLua_IAniManipulator(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<IAniManipulator>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSleep): a script call on a manipulator may change what
    // its pose step does.
    if (auto* const manipulator = static_cast<IAniManipulator*>(upcast.mObj); manipulator != nullptr) {
      POSE_WakeActor(static_cast<IAniManipulator*>(manipulator)->mOwnerActor);
    }
#endif
    return static_cast<IAniManipulator*>(upcast.mObj);
  }
}

/**
 * Converts one Lua `_c_object` payload to `IAniManipulator*`; raises Lua errors for missing payload or wrong runtime
 * type, and returns nullptr for destroyed game objects.
 */
IAniManipulator* moho::SCR_FromLua_IAniManipulatorOpt(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
)
{
  CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(object);
  if (!scriptObjectSlot) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kExpectedGameObjectError);
    return nullptr;
  }

  CScriptObject* const scriptObject = *scriptObjectSlot;
  if (!scriptObject) {
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<IAniManipulator>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSleep): a script call on a manipulator may change what
    // its pose step does.
    if (auto* const manipulator = static_cast<IAniManipulator*>(upcast.mObj); manipulator != nullptr) {
      POSE_WakeActor(static_cast<IAniManipulator*>(manipulator)->mOwnerActor);
    }
#endif
    return static_cast<IAniManipulator*>(upcast.mObj);
  }
}

/**
 * Converts one Lua `_c_object` payload to `IEffect*` and raises Lua errors
 * for missing, destroyed, or type-mismatched game objects.
 */
IEffect* moho::SCR_FromLua_IEffect(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, moho::IEffect::StaticGetClass());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<IEffect*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `IEffect*`; raises Lua errors for missing payload or wrong runtime type, and
 * returns nullptr for destroyed game objects.
 */
IEffect* moho::SCR_FromLua_IEffectOpt(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
)
{
  CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(object);
  if (!scriptObjectSlot) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kExpectedGameObjectError);
    return nullptr;
  }

  CScriptObject* const scriptObject = *scriptObjectSlot;
  if (!scriptObject) {
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, moho::IEffect::StaticGetClass());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<IEffect*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CDecalHandle*`; raises Lua errors for missing payload or wrong runtime type,
 * and returns nullptr for destroyed game objects.
 */
CDecalHandle* moho::SCR_FromLua_CDecalHandleOpt(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
)
{
  CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(object);
  if (!scriptObjectSlot) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kExpectedGameObjectError);
    return nullptr;
  }

  CScriptObject* const scriptObject = *scriptObjectSlot;
  if (!scriptObject) {
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<CDecalHandle>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CDecalHandle*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CAnimationManipulator*` and raises
 * Lua errors for missing, destroyed, or type-mismatched game objects.
 */
CAnimationManipulator* moho::SCR_FromLua_CAnimationManipulator(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RRef upcast =
    scfa::REF_UpcastPtr(sourceRef, scfa::CachedLookup<CAnimationManipulator>(CAnimationManipulator::sType));
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSleep): a script call on a manipulator may change what
    // its pose step does.
    if (auto* const manipulator = static_cast<CAnimationManipulator*>(upcast.mObj); manipulator != nullptr) {
      POSE_WakeActor(static_cast<IAniManipulator*>(manipulator)->mOwnerActor);
    }
#endif
    return static_cast<CAnimationManipulator*>(upcast.mObj);
  }
}

/**
 * Converts one Lua `_c_object` payload to `CSlaveManipulator*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CSlaveManipulator* moho::SCR_FromLua_CSlaveManipulator(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RType* const manipulatorType = CachedCSlaveManipulatorType();
  const scfa::RRef upcast = manipulatorType ? scfa::REF_UpcastPtr(sourceRef, manipulatorType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSleep): a script call on a manipulator may change what
    // its pose step does.
    if (auto* const manipulator = static_cast<CSlaveManipulator*>(upcast.mObj); manipulator != nullptr) {
      POSE_WakeActor(static_cast<IAniManipulator*>(manipulator)->mOwnerActor);
    }
#endif
    return static_cast<CSlaveManipulator*>(upcast.mObj);
  }
}

/**
 * Converts one Lua `_c_object` payload to `CThrustManipulator*` and raises
 * Lua errors for missing, destroyed, or type-mismatched game objects.
 */
CThrustManipulator* moho::SCR_FromLua_CThrustManipulator(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RType* const manipulatorType = CachedCThrustManipulatorType();
  const scfa::RRef upcast = manipulatorType ? scfa::REF_UpcastPtr(sourceRef, manipulatorType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSleep): a script call on a manipulator may change what
    // its pose step does.
    if (auto* const manipulator = static_cast<CThrustManipulator*>(upcast.mObj); manipulator != nullptr) {
      POSE_WakeActor(static_cast<IAniManipulator*>(manipulator)->mOwnerActor);
    }
#endif
    return static_cast<CThrustManipulator*>(upcast.mObj);
  }
}

/**
 * Converts one Lua `_c_object` payload to `CSlideManipulator*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CSlideManipulator* moho::SCR_FromLua_CSlideManipulator(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RType* const slideType = CachedCSlideManipulatorType();
  const scfa::RRef upcast = slideType ? scfa::REF_UpcastPtr(sourceRef, slideType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSleep): a script call on a manipulator may change what
    // its pose step does.
    if (auto* const manipulator = static_cast<CSlideManipulator*>(upcast.mObj); manipulator != nullptr) {
      POSE_WakeActor(static_cast<IAniManipulator*>(manipulator)->mOwnerActor);
    }
#endif
    return static_cast<CSlideManipulator*>(upcast.mObj);
  }
}

/**
 * Converts one Lua `_c_object` payload to `CollisionBeamEntity*` and raises
 * Lua errors for missing, destroyed, or type-mismatched game objects.
 */
CollisionBeamEntity* moho::SCR_FromLua_CollisionBeamEntity(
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
  const scfa::RType* const collisionBeamType = CachedCollisionBeamEntityType();
  const scfa::RRef upcast = collisionBeamType ? scfa::REF_UpcastPtr(sourceRef, collisionBeamType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CollisionBeamEntity*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `MotorFallDown*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
MotorFallDown* moho::SCR_FromLua_MotorFallDown(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<MotorFallDown>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<MotorFallDown*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CUnitCommand*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CUnitCommand* moho::SCR_FromLua_CUnitCommand(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, CachedCUnitCommandType());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CUnitCommand*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `HSound*`; raises Lua errors for missing payload or wrong runtime type, and
 * returns nullptr for destroyed game objects.
 */
HSound* moho::SCR_FromLua_HSoundOpt(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
)
{
  CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(object);
  if (!scriptObjectSlot) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kExpectedGameObjectError);
    return nullptr;
  }

  CScriptObject* const scriptObject = *scriptObjectSlot;
  if (!scriptObject) {
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<HSound>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<HSound*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `HSound*` and raises Lua errors for
 * missing, destroyed, or type-mismatched game objects.
 */
HSound* moho::SCR_FromLua_HSound(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<HSound>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<HSound*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CDamage*` and raises Lua errors
 * for missing, destroyed, or type-mismatched game objects.
 */
CDamage* moho::SCR_FromLua_CDamage(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RType* const damageType = CachedCDamageType();
  const scfa::RRef upcast = damageType ? scfa::REF_UpcastPtr(sourceRef, damageType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CDamage*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CPathDebugger*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CPathDebugger* moho::SCR_FromLua_CPathDebugger(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<CPathDebugger>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CPathDebugger*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `UserEntity*` and raises Lua errors
 * for missing, destroyed, or type-mismatched game objects.
 */
UserEntity* moho::SCR_FromLua_UserEntity(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<UserEntity>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<UserEntity*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `UserUnit*` and raises Lua errors
 * for missing, destroyed, or type-mismatched game objects.
 */
UserUnit* moho::SCR_FromLua_UserUnit(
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<UserUnit>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<UserUnit*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CAiBrain*` and raises Lua errors
 * for missing, destroyed, or type-mismatched game objects.
 */
CAiBrain* moho::SCR_FromLua_CAiBrain(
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<CAiBrain>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CAiBrain*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CAiAttackerImpl*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CAiAttackerImpl* moho::SCR_FromLua_CAiAttackerImpl(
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<CAiAttackerImpl>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CAiAttackerImpl*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CAiPersonality*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CAiPersonality* moho::SCR_FromLua_CAiPersonality(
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<CAiPersonality>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CAiPersonality*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CAiNavigatorImpl*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CAiNavigatorImpl* moho::SCR_FromLua_CAiNavigatorImpl(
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<CAiNavigatorImpl>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CAiNavigatorImpl*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CPlatoon*`; raises Lua errors for missing payload or wrong runtime type, and
 * returns nullptr for destroyed game objects.
 */
CPlatoon* moho::SCR_FromLua_CPlatoonOpt(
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
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<CPlatoon>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CPlatoon*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CPlatoon*` and raises Lua errors
 * for missing, destroyed, or type-mismatched game objects.
 */
CPlatoon* moho::SCR_FromLua_CPlatoon(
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<CPlatoon>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CPlatoon*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMauiBorder*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CMauiBorder* moho::SCR_FromLua_CMauiBorder(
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
  const scfa::RType* const mauiBorderType = CachedCMauiBorderType();
  const scfa::RRef upcast = mauiBorderType ? scfa::REF_UpcastPtr(sourceRef, mauiBorderType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMauiBorder*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMauiMesh*` and raises Lua errors
 * for missing, destroyed, or type-mismatched game objects.
 */
CMauiMesh* moho::SCR_FromLua_CMauiMesh(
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
  const scfa::RType* const mauiMeshType = CachedCMauiMeshType();
  const scfa::RRef upcast = mauiMeshType ? scfa::REF_UpcastPtr(sourceRef, mauiMeshType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMauiMesh*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CDiscoveryService*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CDiscoveryService* moho::SCR_FromLua_CDiscoveryService(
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
  const scfa::RType* const discoveryServiceType = CachedCDiscoveryServiceType();
  const scfa::RRef upcast = discoveryServiceType ? scfa::REF_UpcastPtr(sourceRef, discoveryServiceType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CDiscoveryService*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CDiscoveryService*`; raises Lua errors for missing payload or wrong runtime
 * type, and returns nullptr for destroyed game objects.
 */
CDiscoveryService* moho::SCR_FromLua_CDiscoveryServiceOpt(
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
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RType* const discoveryServiceType = CachedCDiscoveryServiceType();
  const scfa::RRef upcast = discoveryServiceType ? scfa::REF_UpcastPtr(sourceRef, discoveryServiceType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CDiscoveryService*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMatchLobby*`; raises Lua errors for missing payload or wrong runtime type,
 * and returns nullptr for destroyed game objects.
 */
CMatchLobby* moho::SCR_FromLua_CMatchLobbyOpt(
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
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RType* const lobbyType = CachedCMatchLobbyType();
  const scfa::RRef upcast = lobbyType ? scfa::REF_UpcastPtr(sourceRef, lobbyType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMatchLobby*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMatchLobby*` and raises Lua errors
 * for missing, destroyed, or type-mismatched game objects.
 */
CMatchLobby* moho::SCR_FromLua_CMatchLobby(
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
  const scfa::RType* const lobbyType = CachedCMatchLobbyType();
  const scfa::RRef upcast = lobbyType ? scfa::REF_UpcastPtr(sourceRef, lobbyType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMatchLobby*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CameraImpl*` and raises Lua errors
 * for missing, destroyed, or type-mismatched game objects.
 */
CameraImpl* moho::SCR_FromLua_CameraImpl(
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<CameraImpl>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CameraImpl*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CUIWorldView*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CUIWorldView* moho::SCR_FromLua_CUIWorldView(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* state
)
{
  LuaPlus::LuaState* activeState = state;
  if (!activeState) {
    activeState = object.GetActiveState();
  }

  CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(object);
  if (!scriptObjectSlot) {
    luaL_error(activeState ? activeState->GetActiveCState() : nullptr, kExpectedGameObjectError);
    return nullptr;
  }

  CScriptObject* const scriptObject = *scriptObjectSlot;
  if (!scriptObject) {
    luaL_error(activeState ? activeState->GetActiveCState() : nullptr, kDestroyedGameObjectError);
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RType* const worldViewType = CachedCUIWorldViewType();
  const scfa::RRef upcast = worldViewType ? scfa::REF_UpcastPtr(sourceRef, worldViewType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(activeState ? activeState->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CUIWorldView*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CUIWorldMesh*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CUIWorldMesh* moho::SCR_FromLua_CUIWorldMesh(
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
  const scfa::RType* const worldMeshType = CachedCUIWorldMeshType();
  const scfa::RRef upcast = worldMeshType ? scfa::REF_UpcastPtr(sourceRef, worldMeshType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CUIWorldMesh*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMauiHistogram*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CMauiHistogram* moho::SCR_FromLua_CMauiHistogram(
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
  const scfa::RType* const histogramType = CachedCMauiHistogramType();
  const scfa::RRef upcast = histogramType ? scfa::REF_UpcastPtr(sourceRef, histogramType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMauiHistogram*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CUIMapPreview*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CUIMapPreview* moho::SCR_FromLua_CUIMapPreview(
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
  const scfa::RType* const mapPreviewType = CachedCUIMapPreviewType();
  const scfa::RRef upcast = mapPreviewType ? scfa::REF_UpcastPtr(sourceRef, mapPreviewType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CUIMapPreview*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMauiCursor*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CMauiCursor* moho::SCR_FromLua_CMauiCursor(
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
  const scfa::RType* const mauiCursorType = CachedCMauiCursorType();
  const scfa::RRef upcast = mauiCursorType ? scfa::REF_UpcastPtr(sourceRef, mauiCursorType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMauiCursor*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMauiItemList*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CMauiItemList* moho::SCR_FromLua_CMauiItemList(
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, CachedCMauiItemListType());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMauiItemList*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMauiMovie*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CMauiMovie* moho::SCR_FromLua_CMauiMovie(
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
  const scfa::RType* const mauiMovieType = CachedCMauiMovieType();
  const scfa::RRef upcast = mauiMovieType ? scfa::REF_UpcastPtr(sourceRef, mauiMovieType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMauiMovie*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMauiScrollbar*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CMauiScrollbar* moho::SCR_FromLua_CMauiScrollbar(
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
  const scfa::RType* const scrollbarType = CachedCMauiScrollbarType();
  const scfa::RRef upcast = scrollbarType ? scfa::REF_UpcastPtr(sourceRef, scrollbarType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMauiScrollbar*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMauiText*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CMauiText* moho::SCR_FromLua_CMauiText(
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
  const scfa::RType* const mauiTextType = CachedCMauiTextType();
  const scfa::RRef upcast = mauiTextType ? scfa::REF_UpcastPtr(sourceRef, mauiTextType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMauiText*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMauiControl*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CMauiControl* moho::SCR_FromLua_CMauiControl(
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
  const scfa::RType* const mauiControlType = CachedCMauiControlType();
  const scfa::RRef upcast = mauiControlType ? scfa::REF_UpcastPtr(sourceRef, mauiControlType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMauiControl*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMauiEdit*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CMauiEdit* moho::SCR_FromLua_CMauiEdit(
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
  const scfa::RType* const mauiEditType = CachedCMauiEditType();
  const scfa::RRef upcast = mauiEditType ? scfa::REF_UpcastPtr(sourceRef, mauiEditType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMauiEdit*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMauiBitmap*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CMauiBitmap* moho::SCR_FromLua_CMauiBitmap(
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
  const scfa::RType* const mauiBitmapType = CachedCMauiBitmapType();
  const scfa::RRef upcast = mauiBitmapType ? scfa::REF_UpcastPtr(sourceRef, mauiBitmapType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMauiBitmap*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMauiFrame*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CMauiFrame* moho::SCR_FromLua_CMauiFrame(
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
  const scfa::RType* const frameType = CachedCMauiFrameType();
  const scfa::RRef upcast = frameType ? scfa::REF_UpcastPtr(sourceRef, frameType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMauiFrame*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `CMauiLuaDragger*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
CMauiLuaDragger* moho::SCR_FromLua_CMauiLuaDragger(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RType* const draggerType = CachedCMauiLuaDraggerType();
  const scfa::RRef upcast = draggerType ? scfa::REF_UpcastPtr(sourceRef, draggerType) : scfa::RRef{};
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<CMauiLuaDragger*>(upcast.mObj);
}

Entity* moho::SCR_FromLua_Entity(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* state
)
{
  LuaPlus::LuaState* activeState = state;
  if (!activeState) {
    activeState = object.GetActiveState();
  }

  CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(object);
  if (!scriptObjectSlot) {
    luaL_error(activeState ? activeState->GetActiveCState() : nullptr, kExpectedGameObjectError);
    return nullptr;
  }

  CScriptObject* const scriptObject = *scriptObjectSlot;
  if (!scriptObject) {
    luaL_error(activeState ? activeState->GetActiveCState() : nullptr, kDestroyedGameObjectError);
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<Entity>());
  if (!upcast.mObj) {
    luaL_error(activeState ? activeState->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<Entity*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `Entity*`; raises Lua errors for missing payload or wrong runtime type, and
 * returns nullptr for destroyed game objects.
 */
Entity* moho::SCR_FromLua_EntityOpt(
  const LuaPlus::LuaObject& object
)
{
  LuaPlus::LuaState* const activeState = object.GetActiveState();

  CScriptObject** const scriptObjectSlot = moho::SCR_ScriptObjectSlot(object);
  if (!scriptObjectSlot) {
    luaL_error(activeState ? activeState->GetActiveCState() : nullptr, kExpectedGameObjectError);
    return nullptr;
  }

  CScriptObject* const scriptObject = *scriptObjectSlot;
  if (!scriptObject) {
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<Entity>());
  if (!upcast.mObj) {
    luaL_error(activeState ? activeState->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<Entity*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `ReconBlip*` and raises Lua
 * errors for missing, destroyed, or type-mismatched game objects.
 */
ReconBlip* moho::SCR_FromLua_ReconBlip(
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<ReconBlip>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<ReconBlip*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `Entity*` without raising Lua
 * errors; returns nullptr for missing, destroyed, or type-mismatched values.
 */
Entity* moho::SCR_FromLuaNoError_Entity(
  const LuaPlus::LuaObject& object
)
{
  CScriptObject* const scriptObject = SCR_GetScriptObjectFromLuaObject(object);
  if (!scriptObject) {
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<Entity>());
  if (!upcast.mObj) {
    return nullptr;
  }

  return static_cast<Entity*>(upcast.mObj);
}

Projectile* moho::SCR_FromLua_Projectile(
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<Projectile>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<Projectile*>(upcast.mObj);
}

/**
 * Converts one Lua `_c_object` payload to `Projectile*`; raises Lua errors for missing payload or wrong runtime type,
 * and returns nullptr for destroyed game objects.
 */
Projectile* moho::SCR_FromLua_ProjectileOpt(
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
    return nullptr;
  }

  const scfa::RRef sourceRef = SCR_MakeScriptObjectRef(scriptObject);
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<Projectile>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<Projectile*>(upcast.mObj);
}

Prop* moho::SCR_FromLua_Prop(
  const LuaPlus::LuaObject& object,
  LuaPlus::LuaState* const state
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
  const scfa::RRef upcast = scfa::REF_UpcastPtr(sourceRef, scfa::RTypeOf<Prop>());
  if (!upcast.mObj) {
    luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
    return nullptr;
  }

  return static_cast<Prop*>(upcast.mObj);
}

scfa::RRef moho::SCR_MakeScriptObjectRef(
  CScriptObject* object
)
{
  // Added in our engine implementation (lua_FastBindings): each thread keeps the reflected type of the classes it met
  // and where the script object is in them, by the address of their type_info. A class never gets another type.
  if (object != nullptr && lua_FastBindings) {
    struct SKnownClass
    {
      const std::type_info* info;
      scfa::RType* type;
      std::int32_t baseOffset;
    };
    constexpr std::size_t kClasses = 128u;
    thread_local SKnownClass classes[kClasses]{};
    const std::type_info& info = typeid(*object);
    const auto address = reinterpret_cast<std::uintptr_t>(&info);
    SKnownClass& known = classes[((address >> 3) ^ (address >> 10)) % kClasses];
    if (known.info != &info) {
      scfa::RType* const type = scfa::MakeRRef<moho::CScriptObject>(object).mType;
      std::int32_t baseOffset = 0;
      (void)type->IsDerivedFrom(scfa::RTypeOf<CScriptObject>(), &baseOffset);
      known = {&info, type, baseOffset};
    }
    return scfa::RRef{scfa::CompleteObject(object, known.baseOffset), known.type};
  }
  return scfa::MakeRRef<moho::CScriptObject>(object);
}

CScriptEvent* moho::SCR_UpCastScriptEventUnsafe(
  const scfa::RRef& source
)
{
  const scfa::RRef upcast = scfa::REF_UpcastPtr(source, scfa::RTypeOf<CScriptEvent>());
  return static_cast<CScriptEvent*>(upcast.mObj);
}

CScriptEvent* moho::SCR_GetScriptEventFromLuaObject(
  const LuaPlus::LuaObject& object
)
{
  CScriptObject* const scriptObject = SCR_GetScriptObjectFromLuaObject(object);
  if (!scriptObject) {
    return nullptr;
  }

  const scfa::RRef ref = SCR_MakeScriptObjectRef(scriptObject);
  return SCR_UpCastScriptEventUnsafe(ref);
}

/**
 * Pre-registers `CScriptEvent` reflected type descriptor.
 */
void moho::register_CScriptEventTypeInfo()
{
  (void)PreRegisterCScriptEventTypeInfo();
}

void CScriptEventTypeInfo::AddBase_CScriptObject(
  scfa::RType* const typeInfo
)
{
  scfa::RType* const scriptObjectType = scfa::RTypeOf<CScriptObject>();
  scfa::AddReflectedBaseType(typeInfo, scriptObjectType, scfa::BaseSubobjectOffset<CScriptEvent, CScriptObject>());
}

void CScriptEventTypeInfo::AddBase_CTaskEvent(
  scfa::RType* const typeInfo
)
{
  scfa::AddReflectedBase<CTaskEvent>(typeInfo);
}

CScriptEventTypeInfo::~CScriptEventTypeInfo() = default;

const char* CScriptEventTypeInfo::GetName() const
{
  return "CScriptEvent";
}

void CScriptEventTypeInfo::Init()
{
  size_ = sizeof(CScriptEvent);
  (void)ConfigureScriptEventRefCallbacks(this);
  scfa::RType::Init();
  AddBase_CScriptObject(this);
  AddBase_CTaskEvent(this);
  Finish();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CScriptEventTypeInfo_4715db,
  moho::register_CScriptEventTypeInfo
)

SCFA_PREREGISTER_INIT(
  PreRegisterCScriptEventTypeInfo_4715db,
  PreRegisterCScriptEventTypeInfo
)

namespace moho
{
  struct CScriptEventSerializer : scfa::SerSaveLoadHelper<CScriptEvent>
  {};
} // namespace moho

namespace
{
  moho::CScriptEventSerializer gCScriptEventSerializer;
} // namespace
