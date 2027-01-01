// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/ReconBlip.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/console/CConCommand.h"
#include <utility>
#if SCFA_SERVER_MODE
#include "remote/UnderlayPaths.h"
#endif

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/SerializationError.h"
#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/ai/IAiReconDB.h"
#include "moho/entity/EntityDb.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/math/Vector3f.h"
#include "moho/misc/Stats.h"
#include "moho/resource/RScmResource.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/render/camera/VTransform.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CRandomStream.h"
#include "moho/sim/EAllianceTypeInfo.h"
#include "moho/sim/Sim.h"
#include "moho/sim/UnitUpdateFill.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/SSTIArmyConstantData.h"
#include "moho/sim/STIMap.h"
#include "moho/unit/core/Unit.h"

#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace moho
{
  int cfunc_ReconBlipGetBlueprint(lua_State* luaState);
  int cfunc_ReconBlipGetBlueprintL(LuaPlus::LuaState* state);
  int cfunc_ReconBlipGetSource(lua_State* luaState);
  int cfunc_ReconBlipGetSourceL(LuaPlus::LuaState* state);
  int cfunc_ReconBlipIsSeenEver(lua_State* luaState);
  int cfunc_ReconBlipIsSeenEverL(LuaPlus::LuaState* state);
  int cfunc_ReconBlipIsSeenNow(lua_State* luaState);
  int cfunc_ReconBlipIsSeenNowL(LuaPlus::LuaState* state);
  int cfunc_ReconBlipIsMaybeDead(lua_State* luaState);
  int cfunc_ReconBlipIsMaybeDeadL(LuaPlus::LuaState* state);
  int cfunc_ReconBlipIsOnOmni(lua_State* luaState);
  int cfunc_ReconBlipIsOnOmniL(LuaPlus::LuaState* state);
  int cfunc_ReconBlipIsOnSonar(lua_State* luaState);
  int cfunc_ReconBlipIsOnSonarL(LuaPlus::LuaState* state);
  int cfunc_ReconBlipIsOnRadar(lua_State* luaState);
  int cfunc_ReconBlipIsOnRadarL(LuaPlus::LuaState* state);
  int cfunc_ReconBlipIsKnownFake(lua_State* luaState);
  int cfunc_ReconBlipIsKnownFakeL(LuaPlus::LuaState* state);
  CScrLuaInitForm* func_ReconBlipGetBlueprint_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipGetSource_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipIsSeenEver_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipIsSeenNow_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipIsMaybeDead_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipIsOnOmni_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipIsOnSonar_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipIsOnRadar_LuaFuncDef();
  CScrLuaInitForm* func_ReconBlipIsKnownFake_LuaFuncDef();
} // namespace moho

namespace
{
  constexpr const char* kReconBlipLuaClassName = "ReconBlip";
  constexpr const char* kReconBlipGetBlueprintName = "GetBlueprint";
  constexpr const char* kReconBlipGetBlueprintHelpText = "blueprint = ReconBlip:GetBlueprint()";
  constexpr const char* kReconBlipGetSourceName = "GetSource";
  constexpr const char* kReconBlipGetSourceHelpText = "unit = ReconBlip:GetSource()";
  constexpr const char* kReconBlipIsSeenEverName = "IsSeenEver";
  constexpr const char* kReconBlipIsSeenEverHelpText = "bool = ReconBlip:IsSeenEver()";
  constexpr const char* kReconBlipIsSeenNowName = "IsSeenNow";
  constexpr const char* kReconBlipIsSeenNowHelpText = "bool = ReconBlip:IsSeenNow()";
  constexpr const char* kReconBlipIsMaybeDeadName = "IsMaybeDead";
  constexpr const char* kReconBlipIsMaybeDeadHelpText = "bool = ReconBlip:IsMaybeDead()";
  constexpr const char* kReconBlipIsOnOmniName = "IsOnOmni";
  constexpr const char* kReconBlipIsOnOmniHelpText = "bool = ReconBlip:IsOnOmni()";
  constexpr const char* kReconBlipIsOnSonarName = "IsOnSonar";
  constexpr const char* kReconBlipIsOnSonarHelpText = "bool = ReconBlip:IsOnSonar()";
  constexpr const char* kReconBlipIsOnRadarName = "IsOnRadar";
  constexpr const char* kReconBlipIsOnRadarHelpText = "bool = ReconBlip:IsOnRadar()";
  constexpr const char* kReconBlipIsKnownFakeName = "IsKnownFake";
  constexpr const char* kReconBlipIsKnownFakeHelpText = "bool = ReconBlip:IsKnownFake()";

  constexpr std::uint32_t kUnitCollisionBucketFlags = 0x100u;
  constexpr std::uint32_t kReconEntityFamilyPrefix = 0x300u;

  int PushReconFlagFromLuaState(
    LuaPlus::LuaState* const state,
    const char* const helpText,
    const std::uint32_t flagMask
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, helpText);

    const LuaPlus::LuaObject blipObject(LuaPlus::LuaStackObject(state, 1));
    ReconBlip* const blip = SCR_FromLua_ReconBlip(blipObject, state);

    const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 2));
    CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);
    const std::int32_t armyIndex = army->mConstDat.mArmyIndex;
    const std::uint32_t reconFlags = blip->mReconDat[armyIndex].mReconFlags;
    lua_pushboolean(rawState, (reconFlags & flagMask) != 0u ? 1 : 0);
    (void)lua_gettop(rawState);
    return 1;
  }

  [[nodiscard]] EntId ReserveReconBlipId(
    Sim* const sim,
    Unit* const sourceUnit
  )
  {
    if (!sim || !sim->mEntityDB) {
      return static_cast<EntId>(0);
    }

    const std::uint32_t sourceArmyId =
      (sourceUnit && sourceUnit->ArmyRef && sourceUnit->ArmyRef->mConstDat.mArmyIndex >= 0)
      ? static_cast<std::uint32_t>(sourceUnit->ArmyRef->mConstDat.mArmyIndex)
      : 0u;
    const std::uint32_t requestBits = (sourceArmyId | kReconEntityFamilyPrefix) << 20u;
    return static_cast<EntId>(sim->mEntityDB->DoReserveId(requestBits));
  }

  [[nodiscard]] moho::math::Vector3f ComputeJamOffset(
    Unit* const sourceUnit,
    Sim* const sim
  )
  {
    if (!sourceUnit || !sim || !sim->mRngState) {
      return {};
    }

    const auto* const blueprint = static_cast<const RUnitBlueprint*>(sourceUnit->BluePrint);
    if (!blueprint) {
      return {};
    }

    auto& rng = *sim->mRngState;
    const std::uint32_t minRadius = blueprint->Intel.JamRadius.min;
    const std::uint32_t maxRadius = blueprint->Intel.JamRadius.max;
    const std::uint32_t range = maxRadius - minRadius;
    const std::uint32_t radiusWord = rng.twister.NextUInt32();
    const std::uint32_t radiusStep =
      static_cast<std::uint32_t>((static_cast<std::uint64_t>(range) * radiusWord) >> 32u);
    const float radius = static_cast<float>(static_cast<std::int32_t>(minRadius + radiusStep));

    // The first gaussian draw lands in z, the second in x -- MSVC evaluated the
    // `Vector3f(FRandGaussian(), 0, FRandGaussian())` arguments right to left.
    const float zGaussian = rng.FRandGaussian();
    const float xGaussian = rng.FRandGaussian();
    const moho::math::Vector3f spread{xGaussian, 0.0f, zGaussian};

    const float randomScale = CMersenneTwister::ToUnitFloat(rng.twister.NextUInt32()) * radius;

    // `NormalizeVectorInto` -- zero only at length 0, not the 1e-6 tolerance of
    // `moho::math::Vector3f::Normalize`.
    moho::math::Vector3f direction{};
    (void)NormalizeVectorInto(&direction, spread);
    return {direction.x * randomScale, direction.y * randomScale, direction.z * randomScale};
  }

} // namespace

scfa::RType* SPerArmyReconInfo::sType = nullptr;
scfa::RType* ReconBlip::sType = nullptr;
scfa::RType* ReconBlip::sPointerType = nullptr;

namespace
{
  /**
   * Constructs the `RPointerType<ReconBlip>` descriptor once and preregisters
   * it under the `ReconBlip*` type-info key.
   */
  scfa::RType* PreregisterReconBlipPointerType()
  {
    static scfa::RPointerType<moho::ReconBlip> sDescriptor;
    scfa::PreRegisterRType(typeid(moho::ReconBlip*), &sDescriptor);
    return &sDescriptor;
  }
} // namespace

scfa::RType* ReconBlip::StaticGetClass()
{
  if (!sType) {
    sType = scfa::LookupRType(typeid(ReconBlip));
  }
  return sType;
}

/**
 * On first call, pre-registers the static `RPointerType<ReconBlip>` descriptor. After that, lazily caches the
 * `LookupRType(typeid(ReconBlip*))` result in `sPointerType` and returns it.
 */
scfa::RType* ReconBlip::GetPointerType()
{
  static const bool sOnceInit = (PreregisterReconBlipPointerType(), true);
  (void)sOnceInit;

  if (!sPointerType) {
    sPointerType = scfa::LookupRType(typeid(ReconBlip*));
  }
  return sPointerType;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_ReconBlipGetBlueprintL`.
 */
int moho::cfunc_ReconBlipGetBlueprint(
  lua_State* const luaContext
)
{
  return cfunc_ReconBlipGetBlueprintL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads one blip object and pushes its blueprint Lua object.
 */
int moho::cfunc_ReconBlipGetBlueprintL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kReconBlipGetBlueprintHelpText);

  const LuaPlus::LuaObject blipObject(LuaPlus::LuaStackObject(state, 1));
  ReconBlip* const blip = SCR_FromLua_ReconBlip(blipObject, state);
  LuaPlus::LuaObject luaBlueprint = blip->GetBlueprint()->GetLuaBlueprint(state);
  luaBlueprint.PushStack(state);
  return 1;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_ReconBlipGetSourceL`.
 */
int moho::cfunc_ReconBlipGetSource(
  lua_State* const luaContext
)
{
  return cfunc_ReconBlipGetSourceL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads one blip object and pushes its source unit, or `nil` when detached.
 */
int moho::cfunc_ReconBlipGetSourceL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kReconBlipGetSourceHelpText);

  const LuaPlus::LuaObject blipObject(LuaPlus::LuaStackObject(state, 1));
  ReconBlip* const blip = SCR_FromLua_ReconBlip(blipObject, state);
  if (Unit* const sourceUnit = blip->GetCreator(); sourceUnit != nullptr) {
    sourceUnit->mLuaObj.PushStack(state);
  } else {
    lua_pushnil(rawState);
    (void)lua_gettop(rawState);
  }
  return 1;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_ReconBlipIsSeenEverL`.
 */
int moho::cfunc_ReconBlipIsSeenEver(
  lua_State* const luaContext
)
{
  return cfunc_ReconBlipIsSeenEverL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Returns `RECON_LOSEver` flag state for `(blip, army)` pair.
 */
int moho::cfunc_ReconBlipIsSeenEverL(
  LuaPlus::LuaState* const state
)
{
  return PushReconFlagFromLuaState(state, kReconBlipIsSeenEverHelpText, static_cast<std::uint32_t>(RECON_LOSEver));
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_ReconBlipIsSeenNowL`.
 */
int moho::cfunc_ReconBlipIsSeenNow(
  lua_State* const luaContext
)
{
  return cfunc_ReconBlipIsSeenNowL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Returns `RECON_LOSNow` flag state for `(blip, army)` pair.
 */
int moho::cfunc_ReconBlipIsSeenNowL(
  LuaPlus::LuaState* const state
)
{
  return PushReconFlagFromLuaState(state, kReconBlipIsSeenNowHelpText, static_cast<std::uint32_t>(RECON_LOSNow));
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_ReconBlipIsMaybeDeadL`.
 */
int moho::cfunc_ReconBlipIsMaybeDead(
  lua_State* const luaContext
)
{
  return cfunc_ReconBlipIsMaybeDeadL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Returns `RECON_MaybeDead` flag state for `(blip, army)` pair.
 */
int moho::cfunc_ReconBlipIsMaybeDeadL(
  LuaPlus::LuaState* const state
)
{
  return PushReconFlagFromLuaState(state, kReconBlipIsMaybeDeadHelpText, static_cast<std::uint32_t>(RECON_MaybeDead));
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_ReconBlipIsOnOmniL`.
 */
int moho::cfunc_ReconBlipIsOnOmni(
  lua_State* const luaContext
)
{
  return cfunc_ReconBlipIsOnOmniL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Returns `RECON_Omni` flag state for `(blip, army)` pair.
 */
int moho::cfunc_ReconBlipIsOnOmniL(
  LuaPlus::LuaState* const state
)
{
  return PushReconFlagFromLuaState(state, kReconBlipIsOnOmniHelpText, static_cast<std::uint32_t>(RECON_Omni));
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_ReconBlipIsOnSonarL`.
 */
int moho::cfunc_ReconBlipIsOnSonar(
  lua_State* const luaContext
)
{
  return cfunc_ReconBlipIsOnSonarL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Returns `RECON_Sonar` flag state for `(blip, army)` pair.
 */
int moho::cfunc_ReconBlipIsOnSonarL(
  LuaPlus::LuaState* const state
)
{
  return PushReconFlagFromLuaState(state, kReconBlipIsOnSonarHelpText, static_cast<std::uint32_t>(RECON_Sonar));
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_ReconBlipIsOnRadarL`.
 */
int moho::cfunc_ReconBlipIsOnRadar(
  lua_State* const luaContext
)
{
  return cfunc_ReconBlipIsOnRadarL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Returns `RECON_Radar` flag state for `(blip, army)` pair.
 */
int moho::cfunc_ReconBlipIsOnRadarL(
  LuaPlus::LuaState* const state
)
{
  return PushReconFlagFromLuaState(state, kReconBlipIsOnRadarHelpText, static_cast<std::uint32_t>(RECON_Radar));
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_ReconBlipIsKnownFakeL`.
 */
int moho::cfunc_ReconBlipIsKnownFake(
  lua_State* const luaContext
)
{
  return cfunc_ReconBlipIsKnownFakeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Returns `RECON_KnownFake` flag state for `(blip, army)` pair.
 */
int moho::cfunc_ReconBlipIsKnownFakeL(
  LuaPlus::LuaState* const state
)
{
  return PushReconFlagFromLuaState(state, kReconBlipIsKnownFakeHelpText, static_cast<std::uint32_t>(RECON_KnownFake));
}

/**
 * Publishes `ReconBlip:GetBlueprint()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_ReconBlipGetBlueprint_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kReconBlipGetBlueprintName,
    &moho::cfunc_ReconBlipGetBlueprint,
    &CScrLuaMetatableFactory<ReconBlip>::Instance(),
    kReconBlipLuaClassName,
    kReconBlipGetBlueprintHelpText
  );
  return &binder;
}

/**
 * Publishes `ReconBlip:GetSource()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_ReconBlipGetSource_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kReconBlipGetSourceName,
    &moho::cfunc_ReconBlipGetSource,
    &CScrLuaMetatableFactory<ReconBlip>::Instance(),
    kReconBlipLuaClassName,
    kReconBlipGetSourceHelpText
  );
  return &binder;
}

/**
 * Publishes `ReconBlip:IsSeenEver()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_ReconBlipIsSeenEver_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kReconBlipIsSeenEverName,
    &moho::cfunc_ReconBlipIsSeenEver,
    &CScrLuaMetatableFactory<ReconBlip>::Instance(),
    kReconBlipLuaClassName,
    kReconBlipIsSeenEverHelpText
  );
  return &binder;
}

/**
 * Publishes `ReconBlip:IsSeenNow()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_ReconBlipIsSeenNow_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kReconBlipIsSeenNowName,
    &moho::cfunc_ReconBlipIsSeenNow,
    &CScrLuaMetatableFactory<ReconBlip>::Instance(),
    kReconBlipLuaClassName,
    kReconBlipIsSeenNowHelpText
  );
  return &binder;
}

/**
 * Publishes `ReconBlip:IsMaybeDead()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_ReconBlipIsMaybeDead_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kReconBlipIsMaybeDeadName,
    &moho::cfunc_ReconBlipIsMaybeDead,
    &CScrLuaMetatableFactory<ReconBlip>::Instance(),
    kReconBlipLuaClassName,
    kReconBlipIsMaybeDeadHelpText
  );
  return &binder;
}

/**
 * Publishes `ReconBlip:IsOnOmni()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_ReconBlipIsOnOmni_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kReconBlipIsOnOmniName,
    &moho::cfunc_ReconBlipIsOnOmni,
    &CScrLuaMetatableFactory<ReconBlip>::Instance(),
    kReconBlipLuaClassName,
    kReconBlipIsOnOmniHelpText
  );
  return &binder;
}

/**
 * Publishes `ReconBlip:IsOnSonar()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_ReconBlipIsOnSonar_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kReconBlipIsOnSonarName,
    &moho::cfunc_ReconBlipIsOnSonar,
    &CScrLuaMetatableFactory<ReconBlip>::Instance(),
    kReconBlipLuaClassName,
    kReconBlipIsOnSonarHelpText
  );
  return &binder;
}

/**
 * Publishes `ReconBlip:IsOnRadar()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_ReconBlipIsOnRadar_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kReconBlipIsOnRadarName,
    &moho::cfunc_ReconBlipIsOnRadar,
    &CScrLuaMetatableFactory<ReconBlip>::Instance(),
    kReconBlipLuaClassName,
    kReconBlipIsOnRadarHelpText
  );
  return &binder;
}

/**
 * Publishes `ReconBlip:IsKnownFake()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_ReconBlipIsKnownFake_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kReconBlipIsKnownFakeName,
    &moho::cfunc_ReconBlipIsKnownFake,
    &CScrLuaMetatableFactory<ReconBlip>::Instance(),
    kReconBlipLuaClassName,
    kReconBlipIsKnownFakeHelpText
  );
  return &binder;
}

/**
 * Constructs serializer-load baseline state for `ReconBlip`.
 */
#pragma clang diagnostic push
// Every initialiser is empty, zero or reads the source unit, so the order changes nothing.
#pragma clang diagnostic ignored "-Wreorder-ctor"
ReconBlip::ReconBlip(
  Sim* const sim
)
  : // archive, so nothing registers in the entity DB here.
  Entity(sim, kUnitCollisionBucketFlags)
  , mCreator{}
  , mDeleteWhenStale(0u)
  , mJamOffset{}
  , mUnitConstDat{}
  , mUnitVarDat{}
  , mReconDat{}
{}
#pragma clang diagnostic pop

void SPerArmyReconInfo::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int version
)
{
  if (version < 1) {
    throw scfa::SerializationError("unrecognized version");
  }

  archive->ReadUInt(&mReconFlags);
  {
    bool value{};
    archive->ReadBool(&value);
    mNeedsFlush = static_cast<decltype(mNeedsFlush)>(value);
  }
  // Its mesh, health and fraction still hold what the blip last published, and the blip keeps showing them until
  // its unit is seen again: an exact archive keeps them, so a restored game shows the same blips (see
  // MemberSerialize).
  if (mNeedsFlush == 0u && !gSimExactArchive.load(std::memory_order_relaxed)) {
    return;
  }

  const scfa::RRef ownerRef{};
  archive->ReadPointer(&mStiMesh, &ownerRef);
  archive->ReadPointerShared(&mMesh, &ownerRef);
  archive->ReadPointerShared(&mPriorPose, &ownerRef);
  archive->ReadPointerShared(&mPose, &ownerRef);
  // An exact archive (multiplayer saves, replay keyframes) keeps mMaxHealth in the second slot, so a restored game
  // shows what the saved one showed.
  archive->ReadFloat(&mHealth);
  archive->ReadFloat(gSimExactArchive.load(std::memory_order_relaxed) ? &mMaxHealth : &mHealth);
  archive->ReadFloat(&mFractionComplete);
  {
    bool value{};
    archive->ReadBool(&value);
    mMaybeDead = static_cast<decltype(mMaybeDead)>(value);
  }
}

void SPerArmyReconInfo::MemberSerialize(
  scfa::WriteArchive* const archive,
  const int version
)
{
  if (version < 1) {
    throw scfa::SerializationError("unrecognized version");
  }

  archive->WriteUInt(mReconFlags);
  archive->WriteBool(mNeedsFlush != 0u);
  if (mNeedsFlush == 0u && !gSimExactArchive.load(std::memory_order_relaxed)) {
    return;
  }

  const scfa::RRef ownerRef{};
  archive->WritePointer(mStiMesh, scfa::TrackedPointerState::Unowned, ownerRef);
  archive->WritePointer(mMesh.get(), scfa::TrackedPointerState::Shared, ownerRef);
  archive->WritePointer(mPriorPose.get(), scfa::TrackedPointerState::Shared, ownerRef);
  archive->WritePointer(mPose.get(), scfa::TrackedPointerState::Shared, ownerRef);
  archive->WriteFloat(mHealth);
  archive->WriteFloat(gSimExactArchive.load(std::memory_order_relaxed) ? mMaxHealth : mHealth);
  archive->WriteFloat(mFractionComplete);
  archive->WriteBool(mMaybeDead != 0u);
}

/**
 * Constructs a recon blip from `unit`, allocates a 0x3xx-family entity id,
 * initializes per-army recon state storage, and performs an initial refresh.
 */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wreorder-ctor"
ReconBlip::ReconBlip(
  Unit* const sourceUnit,
  Sim* const sim,
  const bool fake
)
  : // blueprint-less `Entity(Sim*, EntId, int)`, NOT the blueprint overload. A blip
    // therefore reaches StandardInit's RevertCollisionShape with no blueprint and gets no collision primitive, and it
    // never becomes a script object of the unit's class.
  Entity(sim, ReserveReconBlipId(sim, sourceUnit), kUnitCollisionBucketFlags)
  , mCreator{}
  , mDeleteWhenStale(static_cast<std::uint8_t>((sourceUnit && sourceUnit->IsMobile()) ? 1u : 0u))
  , mJamOffset{}
  , mUnitConstDat{}
  , mUnitVarDat{}
  , mReconDat{}
{

  mCreator.ResetFromObject(sourceUnit);

  // `CreateLuaObject(SCR_Import(sim->mLuaState, "/lua/sim/Blip.lua").Blip, ...)`.
  // A blip's script object is a `Blip`, whatever unit it stands for.
  {
    const LuaPlus::LuaObject arg1{};
    const LuaPlus::LuaObject arg2{};
    const LuaPlus::LuaObject arg3{};
    const LuaPlus::LuaObject blipModule = SCR_Import(sim->mLuaState, "/lua/sim/Blip.lua");
    const LuaPlus::LuaObject blipClass = blipModule.GetByName("Blip");
    CreateLuaObject(blipClass, arg1, arg2, arg3);
  }

  mQueueRelinkBlocked = 1u;

  // When the source unit has an animation actor, the blip shares its poses --
  // prior pose first, then the current pose -- for both real and jammer blips.
  if (sourceUnit && sourceUnit->AniActor && POSE_HoldClientHandles(*sourceUnit->AniActor)) {
    mUnitVarDat.mPriorSharedPose = sourceUnit->AniActor->GetPriorPoseShared();
    mUnitVarDat.mSharedPose = sourceUnit->AniActor->GetPoseShared();
  }

  if (fake) {
    mJamOffset = ComputeJamOffset(sourceUnit, sim);
  } else {
    mJamOffset = {};
    if (sourceUnit) {
#if SCFA_ARCH_64BIT
      NoteEntityColdChanged(); // sim_SyncEntityDelta
#endif
      mVarDat.mScmResource = sourceUnit->mVarDat.mScmResource;
      mVarDat.mMeshBlueprint = sourceUnit->mVarDat.mMeshBlueprint;
    }
  }

  if (sourceUnit) {
    BluePrint = const_cast<REntityBlueprint*>(static_cast<const REntityBlueprint*>(sourceUnit->GetBlueprint()));
    mVarDat.mLayerMask = sourceUnit->mVarDat.mLayerMask;
  }
  mUnitConstDat.mFake = static_cast<std::uint8_t>(fake ? 1u : 0u);
#if SCFA_ARCH_64BIT
  mFakeHot = mUnitConstDat.mFake; // sim_BlipHotFlags
#endif

  const std::size_t armyCount = (sim && sim->mArmiesList.begin())
    ? static_cast<std::size_t>(sim->mArmiesList.end() - sim->mArmiesList.begin())
    : 0u;
  const SPerArmyReconInfo defaultReconInfo{};
  // `resize(n, val)` grows through `insert(end(), n, val)` -> `_Insert_n`, not through `reserve()` -- its own
  // uninit-copy pair is the one this call site reaches.
  mReconDat.resize(armyCount, defaultReconInfo);
  Refresh();
}
#pragma clang diagnostic pop

/**
 * Destroys recon-blip-owned per-army state lanes, tears down unit variable/ constant payload ownership and unlinks
 * creator weak-reference storage before base destruction (`InstanceCounter<ReconBlip>`'s -1 among it).
 */
ReconBlip::~ReconBlip()
{
  // `mReconDat` is the last-declared member, so MSVC emits its
  // `fa::vector<SPerArmyReconInfo>::~vector()` as the first teardown step of
  // this epilogue. Nothing to write.
  mUnitVarDat.~SSTIUnitVariableData();
  ::new (&mUnitVarDat) SSTIUnitVariableData{};

  mUnitConstDat.mStatsRoot.reset();
  mCreator.UnlinkFromOwnerChain();
}

/**
 * Reads serializer construct args (`Sim*`), allocates one `ReconBlip`, and
 * returns it as an unowned construct result.
 */
void ReconBlip::MemberConstruct(
  scfa::ReadArchive& archive,
  const int,
  const scfa::RRef&,
  scfa::SerConstructResult& result
)
{
  Sim* sim = nullptr;
  const scfa::RRef owner{};
  archive.ReadPointer(&sim, &owner);
  result.SetUnowned(scfa::MakeRRef(new ReconBlip(sim)), 0u);
}

/**
 * Returns one typed reflection reference for this recon blip instance.
 */
scfa::RRef ReconBlip::GetDerivedObjectRef()
{
  return scfa::MakeSelfRef(this);
}

ReconBlip* ReconBlip::IsReconBlip()
{
  return this;
}

const RUnitBlueprint* ReconBlip::GetBlueprint() const
{
  return static_cast<const RUnitBlueprint*>(BluePrint);
}

/**
 * Resolves one blip target point: source-unit target point plus jam offset
 * when linked, otherwise root-bone position with blueprint collision-y offset.
 */
moho::math::Vector3f ReconBlip::GetTargetPoint(
  const std::int32_t targetPoint
)
{
  if (Unit* const sourceUnit = mCreator.GetObjectPtr(); sourceUnit != nullptr) {
    const moho::math::Vector3f sourceTargetPoint = sourceUnit->GetTargetPoint(targetPoint);
    return {
      sourceTargetPoint.x + mJamOffset.x,
      sourceTargetPoint.y + mJamOffset.y,
      sourceTargetPoint.z + mJamOffset.z,
    };
  }

  const RUnitBlueprint* const blueprint = GetBlueprint();
  const float blueprintLift = blueprint ? (blueprint->mCollisionOffsetY + blueprint->mSizeY * 0.5f) : 0.0f;
  const VTransform rootTransform = GetBoneWorldTransform(-1);
  return {
    rootTransform.pos_.x,
    rootTransform.pos_.y + blueprintLift,
    rootTransform.pos_.z,
  };
}

/**
 * Selects one above-water target-point lane by delegating to source unit
 * when linked, otherwise by comparing blip elevation against water level.
 */
bool ReconBlip::PickTargetPointAboveWater(
  std::int32_t& outTargetPoint
) const
{
  if (Unit* const sourceUnit = GetSourceUnit(); sourceUnit != nullptr) {
    return sourceUnit->PickTargetPointAboveWater(outTargetPoint);
  }

  outTargetPoint = -1;
  const STIMap* const mapData = SimulationRef->mMapData;
  const moho::math::Vector3f position = GetCurrentPosition();
  const float waterElevation =
    mapData->GetWaterElevationAt(position.x, position.z); // Added in our engine implementation: per position
  return position.y > waterElevation;
}

/**
 * Selects one below-water target-point lane by delegating to source unit
 * when linked, otherwise by comparing blip elevation against water level.
 */
bool ReconBlip::PickTargetPointBelowWater(
  std::int32_t& outTargetPoint
) const
{
  if (Unit* const sourceUnit = GetSourceUnit(); sourceUnit != nullptr) {
    return sourceUnit->PickTargetPointBelowWater(outTargetPoint);
  }

  outTargetPoint = -1;
  const STIMap* const mapData = SimulationRef->mMapData;
  const moho::math::Vector3f position = GetCurrentPosition();
  const float waterElevation =
    mapData->GetWaterElevationAt(position.x, position.z); // Added in our engine implementation: per position
  // `comiss y,water` / `jbe` -> true, so an unordered (NaN) height reads as
  // below water.
  return !(position.y > waterElevation);
}

/**
 * Refreshes cached transform/visual words from the linked source unit.
 */
void ReconBlip::Refresh()
{
  Unit* const sourceUnit = GetSourceUnit();
  if (!sourceUnit || sourceUnit->DestroyQueued()) {
    return;
  }

  VTransform pending = sourceUnit->mPendingTransform;
  pending.pos_.x += mJamOffset.x;
  pending.pos_.y += mJamOffset.y;
  pending.pos_.z += mJamOffset.z;
  SetPendingTransform(pending, sourceUnit->mPendingVelocityScale);

  const VTransform& sourceTransform = sourceUnit->GetTransform();
  mVarDat.mCurTransform.orient_ = sourceTransform.orient_;
  mVarDat.mCurTransform.pos_ = {
    sourceTransform.pos_.x + mJamOffset.x, sourceTransform.pos_.y + mJamOffset.y, sourceTransform.pos_.z + mJamOffset.z
  };
  mVarDat.mCurImpactValue = sourceUnit->mVarDat.mCurImpactValue;
  SetCurrentLayer(sourceUnit->mVarDat.mLayerMask);

  // Copy the source unit's strategic-underlay icon onto the blip.
  SetStrategicUnderlay(sourceUnit->GetStrategicUnderlay());
#if SCFA_SERVER_MODE
  // sim_BlipHotFlags: the copy does nothing without paths; asked first, the two ids (a line each) are not read.
#if SCFA_ARCH_64BIT
  const bool copyPath = !sim_BlipHotFlags || scfa::remote::HasUnderlayPaths();
#else
  const bool copyPath = true;
#endif
  if (copyPath) {
    scfa::remote::CopyUnderlayPath(static_cast<std::uint32_t>(sourceUnit->id_), static_cast<std::uint32_t>(id_));
  }
#endif

  // The blip mirrors the source unit's sync payload: `mIsBusy`
  // (which the UI reads back as "attached and hidden"), and
  // `mAttributes.mReclaimable` / `mAttributes.mCapturable`.
#if SCFA_ARCH_64BIT
  // sim_BlipBusyHint: the attachment (a line of its own) is read only when the unit's hint byte, in a line this
  // refresh reads anyway, says it may have a target; every attach sets the bit and only a target seen empty clears it.
  const bool mayBeAttached = !sim_BlipBusyHint || !sim_TaskTickHint ||
    (std::atomic_ref<std::uint8_t>(sourceUnit->mShootersHint).load(std::memory_order_relaxed) &
     Entity::kHintAttached) != 0u;
  const bool sourceBusy = mayBeAttached && sourceUnit->mAttachInfo.HasAttachTarget();
#else
  const bool sourceBusy = sourceUnit->mAttachInfo.HasAttachTarget();
#endif
#if SCFA_ARCH_64BIT
  // sim_HotHints: the unit's reclaimable/capturable flags from its hint byte while valid (the writable attribute
  // accessor clears it); refreshes of other armies may run at once, so the byte is accessed atomically.
  std::uint8_t attrFlags = std::atomic_ref<std::uint8_t>(sourceUnit->mAttrFlagsHint).load(std::memory_order_relaxed);
  if (!sim_HotHints || (attrFlags & 1u) == 0u) {
    const UnitAttributes& attributes = std::as_const(*sourceUnit).GetAttributes();
    attrFlags =
      static_cast<std::uint8_t>(1u | (attributes.mReclaimable ? 2u : 0u) | (attributes.mCapturable ? 4u : 0u));
    if (sim_HotHints) {
      std::atomic_ref<std::uint8_t>(sourceUnit->mAttrFlagsHint).store(attrFlags, std::memory_order_relaxed);
    }
  }
  const bool sourceReclaimable = (attrFlags & 2u) != 0u;
  const bool sourceCapturable = (attrFlags & 4u) != 0u;
#else
  const UnitAttributes& sourceAttributes = std::as_const(*sourceUnit).GetAttributes();
  const bool sourceReclaimable = sourceAttributes.mReclaimable;
  const bool sourceCapturable = sourceAttributes.mCapturable;
#endif
#if SCFA_ARCH_64BIT
  // sim_BlipRefreshShadow: the three values below are rewritten only when one changed (the same bytes either way).
  const std::uint8_t shadow = static_cast<std::uint8_t>(
    1u | (sourceBusy ? 2u : 0u) | (sourceReclaimable ? 4u : 0u) | (sourceCapturable ? 8u : 0u)
  );
  const bool writeCopies = !sim_BlipRefreshShadow || mRefreshShadow != shadow;
  mRefreshShadow = sim_BlipRefreshShadow ? shadow : 0u;
  if (writeCopies) {
    RefreshUnitDataCopies(sourceBusy, sourceReclaimable, sourceCapturable);
  }
#else
  RefreshUnitDataCopies(sourceBusy, sourceReclaimable, sourceCapturable);
#endif
  mVarDat.mIsBeingBuilt = sourceUnit->IsBeingBuilt() ? 1u : 0u;
}

void ReconBlip::RefreshUnitDataCopies(
  const bool sourceBusy,
  const bool sourceReclaimable,
  const bool sourceCapturable
)
{
  mUnitVarDat.mIsBusy = sourceBusy;
#if SCFA_ARCH_64BIT
  // sim_SyncUnitDelta: the flags are part of the whole record only; a change sends one.
  if (
    mUnitVarDat.mAttributes.mReclaimable != sourceReclaimable || mUnitVarDat.mAttributes.mCapturable != sourceCapturable
  ) {
    mSyncColdSent = 0u;
  }
#endif
  mUnitVarDat.mAttributes.mReclaimable = sourceReclaimable;
  mUnitVarDat.mAttributes.mCapturable = sourceCapturable;
}

#if SCFA_ARCH_64BIT
bool moho::sim_BlipRefreshShadow = true;
moho::TConVar<bool> gTConVar_sim_BlipRefreshShadow(
  "sim_BlipRefreshShadow",
  "64-bit: a recon blip's refresh rewrites its busy, reclaimable and capturable copies only when one changed (same "
  "sim).",
  &moho::sim_BlipRefreshShadow
);
#endif

#if SCFA_ARCH_64BIT
bool moho::sim_BlipBusyHint = true;
moho::TConVar<bool> gTConVar_sim_BlipBusyHint(
  "sim_BlipBusyHint",
  "64-bit, with sim_TaskTickHint: a recon blip's per-step refresh reads its unit's attachment only when the unit's "
  "hint says it may be attached (same sim).",
  &moho::sim_BlipBusyHint
);

bool moho::sim_BlipHotFlags = true;
moho::TConVar<bool> gTConVar_sim_BlipHotFlags(
  "sim_BlipHotFlags",
  "64-bit: a recon blip keeps its fake flag and whether it holds its unit's name as it is now beside its source link, "
  "so the recon checks read no further line for them; and the per-step refresh skips the server's underlay path copy "
  "(two ids) when there are no paths (same sim).",
  &moho::sim_BlipHotFlags
);
#endif

bool moho::sim_BlipRefreshPrefetch = true;
moho::TConVar<bool> gTConVar_sim_BlipRefreshPrefetch(
  "sim_BlipRefreshPrefetch",
  "The per-step refresh of the recon blips asks for the next blips' and their units' lines while the current one is "
  "refreshed (same sim).",
  &moho::sim_BlipRefreshPrefetch
);

ReconBlip::ERefreshReach ReconBlip::RefreshReach() const
{
  const Unit* const sourceUnit = GetSourceUnit();
  if (sourceUnit == nullptr || sourceUnit->DestroyQueued()) {
    return ERefreshReach::Nothing;
  }
  if (mVarDat.mLayerMask != sourceUnit->mVarDat.mLayerMask) {
    return ERefreshReach::Script;
  }
  if (ListIsSingleton() || mVarDat.mUnderlayTexture.get() != sourceUnit->mVarDat.mUnderlayTexture.get()) {
    return ERefreshReach::Shared;
  }
#if SCFA_SERVER_MODE
  if (scfa::remote::HasUnderlayPaths()) {
    return ERefreshReach::Shared;
  }
#endif
  return ERefreshReach::Own;
}

void ReconBlip::SetReconFlags(
  const std::int32_t armyIndex,
  const std::uint32_t flags
) noexcept
{
  SPerArmyReconInfo* const record = GetPerArmyReconInfo(armyIndex);
  if (record == nullptr) {
    return;
  }
  [[maybe_unused]] const bool changed = record->mReconFlags != flags; // read by the 64-bit build only
  record->mReconFlags = flags;
#if SCFA_ARCH_64BIT
  if (changed) {
    ClearReconSynced(armyIndex); // sim_ReconRefreshSkip: other fields of the record are written for these flags
  }
  if (armyIndex < 32) {
    const std::uint32_t bit = 1u << armyIndex;
    std::atomic_ref known(mKnownByArmies);
    if (flags != 0u) {
      known.fetch_or(bit, std::memory_order_relaxed);
    } else {
      known.fetch_and(~bit, std::memory_order_relaxed);
    }
  }
#endif
}

void ReconBlip::RebuildKnownByArmies() noexcept
{
#if SCFA_ARCH_64BIT
  mFakeHot = mUnitConstDat.mFake; // sim_BlipHotFlags: the loaded flag
  mNameCurrent = 0u;
  mKnownByArmies = 0u;
  mReconSynced = 0u;
  mSumValid = 0u;
  mAllyDeltaSync = {};
  mPoseMay = ~0u; // sim_BlipPoseHint: the loaded records may hold poses
  const std::ptrdiff_t count = mReconDat.end() - mReconDat.begin();
  for (std::ptrdiff_t army = 0; army < count && army < 32; ++army) {
    if (mReconDat.begin()[army].mReconFlags != 0u) {
      mKnownByArmies |= 1u << army;
    }
  }
#endif
}

/**
 * Destroys this blip once no army still tracks it and source retention rules
 * are no longer satisfied.
 */
void ReconBlip::DestroyIfUnused()
{
  Unit* const sourceUnit = GetSourceUnit();
  // `IsDead()`, not the `DestroyQueued()` that `Refresh` asks.
  if (sourceUnit && !sourceUnit->IsDead() && !IsFake()) {
    return;
  }

  for (const SPerArmyReconInfo& perArmy : mReconDat) {
    if (perArmy.mNeedsFlush != 0u) {
      return;
    }
  }

  if (sourceUnit) {
    for (ReconBlip** it = sourceUnit->mReconBlips.begin(); it != sourceUnit->mReconBlips.end();) {
      if (*it == this) {
#if SCFA_ARCH_64BIT
        mNameCurrent = 0u; // sim_BlipHotFlags: out of the list, it would miss the unit's next name
#endif
        it = sourceUnit->mReconBlips.erase(it);
      } else {
        ++it;
      }
    }
  }

  Destroy();
}

Unit* ReconBlip::GetSourceUnit() const noexcept
{
  return GetCreator();
}

/**
 * Returns the linked source-unit pointer from `mCreator` or null when this
 * blip is detached.
 */
Unit* ReconBlip::GetCreator() const noexcept
{
  return mCreator.GetObjectPtr();
}

/**
 * Returns one army-local recon bitmask by direct army-index lane lookup.
 */
EReconFlags ReconBlip::GetFlags(
  const std::int32_t armyIndex
) const
{
  return static_cast<EReconFlags>(static_cast<std::int32_t>(mReconDat[armyIndex].mReconFlags));
}

/**
 * Returns one army-local recon bitmask by owning army object.
 */
EReconFlags ReconBlip::GetFlags(
  CArmyImpl* const army
) const
{
  return GetFlags(army->mConstDat.mArmyIndex);
}

bool ReconBlip::IsFake() const noexcept
{
#if SCFA_ARCH_64BIT
  return (sim_BlipHotFlags ? mFakeHot : mUnitConstDat.mFake) != 0u;
#else
  return mUnitConstDat.mFake != 0u;
#endif
}

void ReconBlip::PrefetchRefresh() const noexcept
{
  __builtin_prefetch(&mCreator);
  __builtin_prefetch(&mJamOffset);
}

void ReconBlip::PrefetchRefreshSource() const noexcept
{
  if (const Unit* const sourceUnit = mCreator.GetObjectPtr(); sourceUnit != nullptr) {
    __builtin_prefetch(&sourceUnit->DestroyQueuedFlag);
    __builtin_prefetch(&sourceUnit->mPendingTransform);
    __builtin_prefetch(&sourceUnit->mVarDat.mCurTransform);
    __builtin_prefetch(&sourceUnit->mVarDat.mCurImpactValue);
  }
  __builtin_prefetch(&mPendingTransform, 1);
}

/**
 * Packs `mUnitConstDat` + entity identity fields into a `SCreateUnitParams`
 * and appends it to `syncData->mNewUnits`, then marks `mInterfaceCreated = 1`.
 */
void ReconBlip::CreateInterface(
  SSyncData* const syncData
)
{
  SCreateUnitParams createParams{};
  createParams.mEntityId = id_;
  createParams.mBlueprint = BluePrint;
  createParams.mTickCreated = mTickCreated;
  createParams.mConstDat.mBuildStateTag = mUnitConstDat.mBuildStateTag;
  createParams.mConstDat.mStatsRoot = mUnitConstDat.mStatsRoot;
  createParams.mConstDat.mFake = mUnitConstDat.mFake;
  (void)QueueCreateUnitParams(syncData, createParams);
  mInterfaceCreated = 1u;
#if SCFA_ARCH_64BIT
  mSyncColdSent = 0u; // sim_SyncUnitDelta: a new client unit gets a whole record first
  mAllyDeltaSync = {};
#endif
}

bool moho::IsAlliedBlipArmy(
  const bool blipIsFake,
  const IArmy* const creatorArmy,
  const IArmy* const focusArmy
) noexcept
{
  if (blipIsFake || creatorArmy == nullptr || focusArmy == nullptr || creatorArmy == focusArmy) {
    return false;
  }

  return creatorArmy->GetAllianceWith(focusArmy) == ALLIANCE_Ally;
}

bool moho::IsAlliedBlip(
  const ReconBlip& blip,
  const Unit* const creator,
  const std::int32_t focusArmy
) noexcept
{
  if (creator == nullptr || focusArmy < 0 || blip.SimulationRef == nullptr) {
    return false;
  }

  const fa::vector<CArmyImpl*>& armies = blip.SimulationRef->mArmiesList;
  if (static_cast<std::size_t>(focusArmy) >= armies.size()) {
    return false;
  }

  return IsAlliedBlipArmy(blip.IsFake(), creator->ArmyRef, armies[static_cast<std::size_t>(focusArmy)]);
}

std::optional<SAlliedBlipOverrides> moho::AlliedBlipOverrides(
  const ReconBlip& blip,
  const Unit* const creator,
  const std::int32_t focusArmy
)
{
  if (!IsAlliedBlip(blip, creator, focusArmy)) {
    return std::nullopt;
  }

  return SAlliedBlipOverrides{
    static_cast<const Entity*>(creator)->mVarDat.mIntelAttributes,
    creator->mUnitVarDat.mScriptbits,
    creator->GetAttributes().toggleCapsMask
  };
}

void moho::ApplyAlliedBlipUnitOverrides(
  SSTIUnitVariableData& data,
  const std::uint32_t scriptbits,
  const std::uint32_t toggleCapsMask
) noexcept
{
  data.mScriptbits = scriptbits;
  data.mAttributes.toggleCapsMask = toggleCapsMask;
}

void moho::ApplyAlliedBlipUnitOverrides(
  SSTIUnitVariableData& data,
  const std::optional<SAlliedBlipOverrides>& allied
) noexcept
{
  if (allied.has_value()) {
    ApplyAlliedBlipUnitOverrides(data, allied->mScriptbits, allied->mToggleCapsMask);
  }
}

#if SCFA_ARCH_64BIT // sim_SyncUnitDelta
bool moho::UpdateAlliedBlipDeltaSync(
  const std::optional<SAlliedBlipOverrides>& allied,
  SAllyDeltaSyncState& state,
  std::uint8_t& syncColdSent
) noexcept
{
  if (allied.has_value()) {
    if (state.mActive == 0u || state.mToggleCaps != allied->mToggleCapsMask) {
      syncColdSent = 0u;
      state.mToggleCaps = allied->mToggleCapsMask;
      state.mActive = 1u;
      return true;
    }
    return false;
  }
  if (state.mActive != 0u) {
    state = {};
    syncColdSent = 0u;
    return true;
  }
  return false;
}
#endif

/**
 * Publishes this recon blip's variable state into the sync packet: 1. When the creator unit is alive, copies its Vision
 * range into this blip's 2. Queues a `{ id_, mUnitVarDat }` record onto `SSyncData::mUnitUpdates` 3.
 */
void ReconBlip::SyncInterface(
  SSyncData* const syncData
)
{
  const std::int32_t focusArmy = SimulationRef->mSyncFilter.focusArmy;
  SPerArmyReconInfo& reconInfo = mReconDat[static_cast<std::size_t>(focusArmy)];

  Unit* const creator = mCreator.GetObjectPtr();
  if (creator != nullptr) {
    const std::uint32_t creatorVisionRange =
      static_cast<Entity*>(creator)->mVarDat.mIntelAttributes.GetRange(ENTATTR_Vision);
#if SCFA_ARCH_64BIT
    NoteEntityColdChanged(); // sim_SyncEntityDelta
#endif
    mVarDat.mIntelAttributes.SetIntelRadius(ENTATTR_Vision, static_cast<int>(creatorVisionRange));
  }

  SSTIUnitVariableData& varData = mUnitVarDat;
  const bool creatorAlive = creator != nullptr;
  const std::int32_t creatorStunTicks =
    creatorAlive ? static_cast<std::int32_t>(creator->mUnitVarDat.mStunTicks != 0) : 0;

  const std::optional<SAlliedBlipOverrides> allied = AlliedBlipOverrides(*this, creator, focusArmy);
#if SCFA_ARCH_64BIT
  if (syncData != nullptr) {
    (void)UpdateAlliedBlipDeltaSync(allied, mAllyDeltaSync, mSyncColdSent);
  }

  // sim_SyncUnitDelta: nothing the short record leaves out has changed since the last whole one.
  if (syncData != nullptr && mSyncColdSent != 0u && !varData.mDidRefresh && SyncUnitDeltaForPacket()) {
    SUnitHotUpdateEntry& hot = syncData->mUnitHotUpdates.emplace_back();
    hot.mEntityId = id_;
    hot.mReconFlags = static_cast<std::int32_t>(reconInfo.mReconFlags);
    hot.mData.CaptureFrom(varData);
    hot.mData.mSharedPose = reconInfo.mPose;
    hot.mData.mPriorSharedPose = reconInfo.mPriorPose;
    if (creatorAlive) {
      hot.mData.mStunTicks = creatorStunTicks;
    }
    if (allied.has_value()) {
      hot.mData.mScriptbits = allied->mScriptbits;
    }
    CheckSyncUnitDelta(id_, varData, false);
  } else {
    if (syncData != nullptr && SyncUnitDeltaForPacket()) {
      mSyncColdSent = 1u;
      CheckSyncUnitDelta(id_, varData, true);
    }
    QueueBlipWholeUnitRecord(syncData, varData, reconInfo, creatorAlive, creatorStunTicks, allied);
  }
#else
  QueueBlipWholeUnitRecord(syncData, varData, reconInfo, creatorAlive, creatorStunTicks, allied);
#endif

  SyncInterfaceTail(syncData, creator, reconInfo, allied);
}

void ReconBlip::QueueBlipWholeUnitRecord(
  SSyncData* const syncData,
  SSTIUnitVariableData& varData,
  SPerArmyReconInfo& reconInfo,
  const bool creatorAlive,
  const std::int32_t creatorStunTicks,
  const std::optional<SAlliedBlipOverrides>& allied
)
{
  // sim_ParallelSync finishes the copy, and these overrides, on workers after the walk.
  SUnitUpdateOverrides overrides{};
  overrides.mPriorPose = &reconInfo.mPriorPose;
  overrides.mPose = &reconInfo.mPose;
  overrides.mHasStunTicks = creatorAlive;
  overrides.mStunTicks = creatorStunTicks;
  overrides.mHasAllyOverrides = allied.has_value();
  if (allied.has_value()) {
    overrides.mScriptbits = allied->mScriptbits;
    overrides.mToggleCapsMask = allied->mToggleCapsMask;
  }

  SUnitVariableUpdateEntry* entry = QueueUnitVariableUpdateDeferred(syncData, id_, varData, overrides);
  if (entry == nullptr) {
    entry = QueueUnitVariableUpdate(syncData, id_, varData);
    entry->mVariableData.mSharedPose = reconInfo.mPose;
    entry->mVariableData.mPriorSharedPose = reconInfo.mPriorPose;
    if (creatorAlive) {
      entry->mVariableData.mStunTicks = creatorStunTicks;
    }
    ApplyAlliedBlipUnitOverrides(entry->mVariableData, allied);
  }
  SetUnitUpdateReconFlags(entry, static_cast<std::int32_t>(reconInfo.mReconFlags));
}

void ReconBlip::SyncInterfaceTail(
  SSyncData* const syncData,
  Unit* const creator,
  SPerArmyReconInfo& reconInfo,
  const std::optional<SAlliedBlipOverrides>& allied
)
{
  // sim_SyncEntityDelta: whole, as the recon data below is written over it.
  Entity::SyncEntityRecord(syncData, false);

  // Only an active real contact in current line of sight publishes creator scroll.
  // Jammer contacts may be visible while their creator is not; keep their endpoints.
  // Radar/sonar and last-seen contacts likewise keep the blip's own endpoints.
  // Capture values on the sim thread: no creator pointer survives into workers.
  const bool copyCreatorScroll = !IsFake() && creator != nullptr && reconInfo.mNeedsFlush != 0u &&
    reconInfo.mMaybeDead == 0u && (reconInfo.mReconFlags & static_cast<std::uint32_t>(RECON_LOSNow)) != 0u;
  if (copyCreatorScroll) {
    OverrideEntityUpdateScroll(syncData, creator->mVarDat);
  }
  if (allied.has_value()) {
    OverrideEntityUpdateIntel(syncData, allied->mIntelAttributes);
  }

  // The record `Entity::SyncInterface` just queued (sim_ParallelEntitySync: the
  // same lanes are written after the deferred copy instead).
  if (OverrideDeferredEntityUpdateFromRecon(syncData, &reconInfo)) {
    return;
  }
  SSTIEntityVariableData& entityData = syncData->mEntityUpdates.back().mVariableData;
  entityData.mMeshBlueprint = reconInfo.mStiMesh;
  entityData.mScmResource = reconInfo.mMesh;
  entityData.mHealth = reconInfo.mHealth;
  entityData.mMaxHealth = reconInfo.mMaxHealth;
  entityData.mFractionComplete = reconInfo.mFractionComplete;
  entityData.mIsDead = reconInfo.mMaybeDead;
}

void ReconBlip::PrepareSyncWalk(
  SSyncWalkResult& result
)
{
  result.mKind = SSyncWalkResult::EKind::Serial;
  if (mInterfaceCreated != 0u || mQueueRelinkBlocked == 0u) {
    return;
  }
  ReconBlip::UpdateVisibility();
  if (mOnDestroyDispatched == 0u && mVarDat.mVisibilityHidden != 0u) {
    return;
  }
  mVarDat.mRequestRefreshUI = 0u;
  result.mKind = SSyncWalkResult::EKind::Nothing;
}

/**
 * Recomputes base entity visibility lanes, then applies focused-army recon
 * flush gating to the blip visibility state.
 */
void ReconBlip::UpdateVisibility()
{
  Entity::UpdateVisibility();
  const std::int32_t focusArmy = SimulationRef->mSyncFilter.focusArmy;
  mVarDat.mVisibilityHidden =
    static_cast<std::uint8_t>(focusArmy != -1 && mReconDat[static_cast<std::size_t>(focusArmy)].mNeedsFlush != 0u);
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  PreregisterReconBlipPointerType_a752bd,
  PreregisterReconBlipPointerType
)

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
  struct ReconBlipLuaFuncDefBootstrap
  {
    ReconBlipLuaFuncDefBootstrap()
    {
      (void)::moho::func_ReconBlipGetBlueprint_LuaFuncDef();
      (void)::moho::func_ReconBlipGetSource_LuaFuncDef();
      (void)::moho::func_ReconBlipIsSeenEver_LuaFuncDef();
      (void)::moho::func_ReconBlipIsSeenNow_LuaFuncDef();
      (void)::moho::func_ReconBlipIsMaybeDead_LuaFuncDef();
      (void)::moho::func_ReconBlipIsOnOmni_LuaFuncDef();
      (void)::moho::func_ReconBlipIsOnSonar_LuaFuncDef();
      (void)::moho::func_ReconBlipIsOnRadar_LuaFuncDef();
      (void)::moho::func_ReconBlipIsKnownFake_LuaFuncDef();
    }
  };

  const ReconBlipLuaFuncDefBootstrap gReconBlipLuaFuncDefBootstrap{};
} // namespace

namespace moho
{
  struct ReconBlipConstruct : scfa::SerConstructHelper<ReconBlip>
  {};

  struct ReconBlipSaveConstruct : scfa::SerSaveConstructHelper<ReconBlip>
  {};
} // namespace moho

namespace
{
  moho::ReconBlipConstruct gReconBlipConstruct;

  moho::ReconBlipSaveConstruct gReconBlipSaveConstruct;
} // namespace

namespace moho
{
  struct SPerArmyReconInfoSerializer : scfa::SerSaveLoadHelper<SPerArmyReconInfo>
  {};
} // namespace moho

namespace
{
  moho::SPerArmyReconInfoSerializer gSPerArmyReconInfoSerializer;
} // namespace
