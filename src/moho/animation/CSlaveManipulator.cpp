// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/animation/AniPoseBones.h"
#include "moho/core/PartSlab.h"
#include "moho/animation/CSlaveManipulator.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/lua/CScrLuaObjectFactory.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/math/MathReflection.h"
#include "moho/math/QuaternionMath.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  constexpr const char* kSlaveLuaClassName = "CSlaveManipulator";
  constexpr const char* kSetMaxRateName = "SetMaxRate";
  constexpr const char* kSetMaxRateHelpText = "SlaveManipulator:SetMaxRate(self, degrees_per_second)";
  constexpr const char* kCreateSlaverMethodName = "CreateSlaver";
  constexpr const char* kCreateSlaverClassName = "<global>";
  constexpr const char* kCreateSlaverHelpText =
    "manip = CreateSlaver(unit, dest_bone, src_bone)\n"
    "Create a manipulator which copies the motion of src_bone onto dst_bone. Priority matters! Only manipulators "
    "which come before the slave manipulator will be copied.";
  constexpr float kDegreesPerSecondToRadians = 0.0017453292f;

  /**
   * Forms `lhs * transpose(rhs)`: every lane is the dot product of one `lhs`
   * row with one `rhs` row.
   */
  [[nodiscard]] moho::VAxes3 MultiplyAxesByTranspose(
    const moho::VAxes3& lhs,
    const moho::VAxes3& rhs
  ) noexcept
  {
    const auto firstColumn = [](const moho::math::Vector3f& row, const moho::math::Vector3f& column) noexcept {
      return ((row.x * column.x) + (row.y * column.y)) + (row.z * column.z);
    };
    const auto laterColumn = [](const moho::math::Vector3f& row, const moho::math::Vector3f& column) noexcept {
      return ((row.y * column.y) + (row.z * column.z)) + (row.x * column.x);
    };

    moho::VAxes3 out{};
    out.vX =
      moho::math::Vector3f{firstColumn(lhs.vX, rhs.vX), laterColumn(lhs.vX, rhs.vY), laterColumn(lhs.vX, rhs.vZ)};
    out.vY =
      moho::math::Vector3f{firstColumn(lhs.vY, rhs.vX), laterColumn(lhs.vY, rhs.vY), laterColumn(lhs.vY, rhs.vZ)};
    out.vZ =
      moho::math::Vector3f{firstColumn(lhs.vZ, rhs.vX), laterColumn(lhs.vZ, rhs.vY), laterColumn(lhs.vZ, rhs.vZ)};
    return out;
  }

  /**
   * See the Doxygen comment on the declaration (CSlaveManipulator.h) for the
   * full per-instantiation address list.
   */
  moho::CSlaveManipulatorSerializer gCSlaveManipulatorSerializer;

  [[nodiscard]] moho::CSlaveManipulatorTypeInfo* AcquireCSlaveManipulatorTypeInfo()
  {
    static moho::CSlaveManipulatorTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Constructs and preregisters startup reflection metadata for
   * `CSlaveManipulator`.
   */
  [[nodiscard]] scfa::RType* preregister_CSlaveManipulatorTypeInfo()
  {
    moho::CSlaveManipulatorTypeInfo* const typeInfo = AcquireCSlaveManipulatorTypeInfo();
    scfa::PreRegisterRType(typeid(moho::CSlaveManipulator), typeInfo);
    return typeInfo;
  }

  /**
   * Registers startup `CSlaveManipulator` type-info preregistration.
   */
  void register_CSlaveManipulatorTypeInfoStartup()
  {
    (void)preregister_CSlaveManipulatorTypeInfo();
  }

  struct CSlaveManipulatorTypeInfoStartupBootstrap
  {
    CSlaveManipulatorTypeInfoStartupBootstrap()
    {
      register_CSlaveManipulatorTypeInfoStartup();
    }
  };

  CSlaveManipulatorTypeInfoStartupBootstrap gCSlaveManipulatorTypeInfoStartupBootstrap;

  /**
   * Returns the cached metatable object used for `CSlaveManipulator` Lua
   * userdata.
   */
  [[nodiscard]] LuaPlus::LuaObject func_CreateCSlaveManipulatorObject(
    LuaPlus::LuaState* const state
  )
  {
    return moho::CScrLuaMetatableFactory<moho::CSlaveManipulator>::Instance().Get(state);
  }
} // namespace

namespace moho
{
  scfa::RType* CSlaveManipulator::sType = nullptr;
  CScrLuaMetatableFactory<CSlaveManipulator> CScrLuaMetatableFactory<CSlaveManipulator>::sInstance{};
} // namespace moho

/**
 * Stores one metatable-factory index used by `CScrLuaObjectFactory::Get`.
 */
moho::CScrLuaMetatableFactory<moho::CSlaveManipulator>::CScrLuaMetatableFactory()
  : CScrLuaObjectFactory(CScrLuaObjectFactory::AllocateFactoryObjectIndex())
{}

moho::CScrLuaMetatableFactory<moho::CSlaveManipulator>&
moho::CScrLuaMetatableFactory<moho::CSlaveManipulator>::Instance()
{
  return sInstance;
}

/**
 * Creates the default metatable used by `CSlaveManipulator` Lua userdata.
 */
LuaPlus::LuaObject moho::CScrLuaMetatableFactory<moho::CSlaveManipulator>::Create(
  LuaPlus::LuaState* const state
)
{
  return SCR_CreateSimpleMetatable(state);
}

/**
 * Builds detached/default slave-manipulator state used by reflection allocator
 * lanes.
 */
moho::CSlaveManipulator::CSlaveManipulator()
  : IAniManipulator()
{
  mSourceBoneIndex = 0;
  mCurrentRotation = moho::math::Quaternionf::Identity();
  mMaxRate = 0.0f;
}

/**
 * Initializes the base manipulator state, creates the Lua script object, and
 * registers the watched bone.
 */
moho::CSlaveManipulator::CSlaveManipulator(
  moho::Sim* const sim,
  moho::CAniActor* const ownerActor,
  const int watchedBoneIndex,
  const int sourceBoneIndex
)
  : IAniManipulator(sim, ownerActor, 0)
{
  mSourceBoneIndex = sourceBoneIndex;
  mCurrentRotation = moho::math::Quaternionf::Identity();
  mMaxRate = -1.0f;

  LuaPlus::LuaObject arg3{};
  LuaPlus::LuaObject arg2{};
  LuaPlus::LuaObject arg1{};
  LuaPlus::LuaObject scriptFactory = func_CreateCSlaveManipulatorObject(sim->mLuaState);
  CreateLuaObject(scriptFactory, arg1, arg2, arg3);

  AddWatchBone(watchedBoneIndex);
}

/**
 * Loads `IAniManipulator` base state, then source-bone index, current
 * rotation quaternion, and max-rate fields.
 */
void moho::CSlaveManipulator::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  archive->Read(scfa::RTypeOf<moho::IAniManipulator>(), static_cast<IAniManipulator*>(this), owner);
  archive->ReadInt(&mSourceBoneIndex);
  archive->Read(scfa::RTypeOf<moho::math::Quaternionf>(), &mCurrentRotation, owner);
  archive->ReadFloat(&mMaxRate);
}

/**
 * Saves `IAniManipulator` base state, then source-bone index, current
 * rotation quaternion, and max-rate fields.
 */
void moho::CSlaveManipulator::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  archive->Write(scfa::RTypeOf<moho::IAniManipulator>(), static_cast<const IAniManipulator*>(this), owner);
  archive->WriteInt(mSourceBoneIndex);
  archive->Write(scfa::RTypeOf<moho::math::Quaternionf>(), &mCurrentRotation, owner);
  archive->WriteFloat(mMaxRate);
}

/**
 * Copies the source bone's motion onto the destination bone and marks task-event completion when no smoothing step
 * remains.
 */
bool moho::CSlaveManipulator::ManipulatorUpdate()
{
  const SAniManipBinding* const watchedBinding = mWatchBones.begin();
  if (watchedBinding == nullptr || (watchedBinding->mFlags & 0x8000) == 0) {
    return false;
  }

  const SSlaveStep stepped = NextSlaveStep(mOwnerActor->mPriorPose.get());
  if (!stepped.mValid) {
    return false;
  }
  mCurrentRotation = stepped.mRotation;
  const bool reachedTarget = stepped.mSignal;

  if (
    CAniPoseBone* const destinationBone = moho::ResolvePoseBone(mOwnerActor->mPose.get(), watchedBinding->mBoneIndex);
    destinationBone != nullptr
  ) {
    destinationBone->Rotate(mCurrentRotation);
  }
  EventSetSignaled(reachedTarget);
  return true;
}

/**
 * Its own function (engine refactor) so that `EvaluatePoseStep` predicts the step with the same
 * instructions.
 */
moho::CSlaveManipulator::SSlaveStep moho::CSlaveManipulator::NextSlaveStep(
  CAniPose* const sourcePose
) const
{
  SSlaveStep step{mCurrentRotation, true, false};
  const CAniPoseBone* const sourceBone = moho::ResolvePoseBone(sourcePose, mSourceBoneIndex);
  if (sourceBone == nullptr) {
    return step;
  }
  const SAniSkelBone* const restBone = sourceBone->ResolveSkeletonBone();
  if (restBone == nullptr) {
    return step;
  }

  const VAxes3 restAxes{restBone->mLocalTransform.orient_};
  const VAxes3 posedAxes{sourceBone->mLocalTransform.orient_};
  const VAxes3 relativeAxes = MultiplyAxesByTranspose(posedAxes, restAxes);
  moho::math::Quaternionf targetRotation{};
  (void)MatrixColumnsToQuatCanonical(&relativeAxes.vX, &targetRotation);

  // The signal flag starts set; the blend overwrites it.
  bool reachedTarget = true;
  if (mMaxRate >= 0.0f) {
    moho::math::Quaternionf steppedRotation{};
    (void)moho::BlendOrientationDeltaByMaxAngle(
      targetRotation, mCurrentRotation, mMaxRate, &reachedTarget, &steppedRotation
    );
    step.mRotation = steppedRotation;
  } else {
    step.mRotation = targetRotation;
  }
  step.mSignal = reachedTarget;
  step.mValid = true;
  return step;
}

/**
 * The update returns before any write without an active first watch bone or (an engine guard) without the source bone
 * or its skeleton bone.
 */
std::uint8_t moho::CSlaveManipulator::EvaluatePoseStep(
  bool& outSteady
) const
{
  outSteady = false;
  const SAniManipBinding* const watchedBinding = mWatchBones.begin();
  if (watchedBinding == nullptr || (watchedBinding->mFlags & 0x8000) == 0) {
    outSteady = true;
    return kPoseWriteNone;
  }

  const SSlaveStep stepped = NextSlaveStep(mOwnerActor->mPose.get());
  if (!stepped.mValid) {
    outSteady = true;
    return kPoseWriteNone;
  }
  outSteady = std::memcmp(&stepped.mRotation, &mCurrentRotation, sizeof(moho::math::Quaternionf)) == 0 &&
    stepped.mSignal == mTriggered && (!stepped.mSignal || mWaitLinks.mNext == &mWaitLinks);
  return moho::ResolvePoseBone(mOwnerActor->mPose.get(), watchedBinding->mBoneIndex) != nullptr ? kPoseWriteTurn
                                                                                                : kPoseWriteNone;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CreateSlaverL`.
 */
int moho::cfunc_CreateSlaver(
  lua_State* const luaContext
)
{
  return cfunc_CreateSlaverL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads `(unit, dest_bone, src_bone)`, constructs one slave manipulator, and
 * returns it to Lua.
 */
int moho::cfunc_CreateSlaverL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 3, kCreateSlaverHelpText);

  const LuaPlus::LuaObject unitObject(LuaPlus::LuaStackObject(state, 1));
  moho::Unit* const unit = SCR_FromLua_Unit(unitObject);

  LuaPlus::LuaStackObject destBoneArg(state, 2);
  const int destBoneIndex = unit->AniActor->ResolveBoneIndex(destBoneArg);
  if (destBoneIndex < 0) {
    LuaPlus::LuaState::Error(destBoneArg.m_state, "A legal bone is required");
  }

  LuaPlus::LuaStackObject sourceBoneArg(state, 3);
  const int sourceBoneIndex = unit->AniActor->ResolveBoneIndex(sourceBoneArg);
  if (sourceBoneIndex < 0) {
    LuaPlus::LuaState::Error(sourceBoneArg.m_state, "A legal bone is required");
  }

  moho::CSlaveManipulator* const manipulator =
    new moho::CSlaveManipulator(unit->SimulationRef, unit->AniActor, destBoneIndex, sourceBoneIndex);
  manipulator->mLuaObj.PushStack(state);
  return 1;
}

/**
 * Publishes the global `CreateSlaver(unit, dest_bone, src_bone)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CreateSlaver_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kCreateSlaverMethodName,
    &moho::cfunc_CreateSlaver,
    nullptr,
    kCreateSlaverClassName,
    kCreateSlaverHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CSlaveManipulatorSetMaxRateL`.
 */
int moho::cfunc_CSlaveManipulatorSetMaxRate(
  lua_State* const luaContext
)
{
  return cfunc_CSlaveManipulatorSetMaxRateL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CSlaveManipulator:SetMaxRate(self, degrees_per_second)` Lua
 * binder.
 */
moho::CScrLuaInitForm* moho::func_CSlaveManipulatorSetMaxRate_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kSetMaxRateName,
    &moho::cfunc_CSlaveManipulatorSetMaxRate,
    &CScrLuaMetatableFactory<CSlaveManipulator>::Instance(),
    kSlaveLuaClassName,
    kSetMaxRateHelpText
  );
  return &binder;
}

/**
 * Resolves one `CSlaveManipulator`, converts degrees/second to radians, and
 * updates the manipulator max-rate lane.
 */
int moho::cfunc_CSlaveManipulatorSetMaxRateL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetMaxRateHelpText);

  const LuaPlus::LuaObject manipulatorObject(LuaPlus::LuaStackObject(state, 1));
  CSlaveManipulator* const manipulator = SCR_FromLua_CSlaveManipulator(manipulatorObject, state);

  const LuaPlus::LuaStackObject maxRateArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    maxRateArg.TypeError("number");
  }

  manipulator->mMaxRate = static_cast<float>(lua_tonumber(rawState, 2)) * kDegreesPerSecondToRadians;

  lua_settop(rawState, 1);
  return 1;
}

/**
 * Allocates one `CSlaveManipulator`, runs detached default construction, and
 * returns the typed reflection reference.
 */
scfa::RRef moho::CSlaveManipulatorTypeInfo::NewRef()
{
  return scfa::NewObjectRef<CSlaveManipulator>();
}

/**
 * Constructs one detached `CSlaveManipulator` in caller-owned storage and
 * returns its typed reflection reference.
 */
scfa::RRef moho::CSlaveManipulatorTypeInfo::CtrRef(
  void* const objectStorage
)
{
  CSlaveManipulator* object = nullptr;
  if (objectStorage) {
    object = new (objectStorage) CSlaveManipulator();
  }

  scfa::RRef out{};
  scfa::RRef_CSlaveManipulator(&out, object);
  return out;
}

/**
 * Deletes one heap-owned `CSlaveManipulator`.
 */
void moho::CSlaveManipulatorTypeInfo::Delete(
  void* const objectStorage
)
{
  delete static_cast<CSlaveManipulator*>(objectStorage);
}

/**
 * Runs non-deleting in-place destructor logic for `CSlaveManipulator`.
 */
void moho::CSlaveManipulatorTypeInfo::Destruct(
  void* const objectStorage
)
{
  if (!objectStorage) {
    return;
  }

  static_cast<CSlaveManipulator*>(objectStorage)->~CSlaveManipulator();
}

/**
 * Registers `IAniManipulator` as reflected base at offset `0`.
 */
void moho::CSlaveManipulatorTypeInfo::AddBase_IAniManipulator(
  scfa::RType* const typeInfo
)
{
  if (!typeInfo) {
    return;
  }

  scfa::RType* baseType = IAniManipulator::sType;
  if (!baseType) {
    baseType = scfa::LookupRType(typeid(IAniManipulator));
    IAniManipulator::sType = baseType;
  }
  if (!baseType) {
    return;
  }

  scfa::AddReflectedBaseType(typeInfo, baseType);
}

/**
 * Installs allocation and placement-construction callback lanes.
 */
moho::CSlaveManipulatorTypeInfo* moho::CSlaveManipulatorTypeInfo::ConfigureCtorCallbacks(
  CSlaveManipulatorTypeInfo* const typeInfo
)
{
  typeInfo->newRefFunc_ = &CSlaveManipulatorTypeInfo::NewRef;
  typeInfo->ctorRefFunc_ = &CSlaveManipulatorTypeInfo::CtrRef;
  return typeInfo;
}

/**
 * Installs deletion and in-place destruction callback lanes.
 */
moho::CSlaveManipulatorTypeInfo* moho::CSlaveManipulatorTypeInfo::ConfigureDtorCallbacks(
  CSlaveManipulatorTypeInfo* const typeInfo
)
{
  typeInfo->deleteFunc_ = &CSlaveManipulatorTypeInfo::Delete;
  typeInfo->dtrFunc_ = &CSlaveManipulatorTypeInfo::Destruct;
  return typeInfo;
}

/**
 * Installs all reflection lifecycle callbacks on one type-info instance.
 */
moho::CSlaveManipulatorTypeInfo* moho::CSlaveManipulatorTypeInfo::ConfigureLifecycleCallbacks(
  CSlaveManipulatorTypeInfo* const typeInfo
)
{
  ConfigureCtorCallbacks(typeInfo);
  ConfigureDtorCallbacks(typeInfo);
  return typeInfo;
}

/**
 * Returns the literal type name "CSlaveManipulator" for reflection.
 */
const char* moho::CSlaveManipulatorTypeInfo::GetName() const
{
  return "CSlaveManipulator";
}

/**
 * Sets reflected size/callback lanes for `CSlaveManipulator`, registers
 * `IAniManipulator` base metadata, then finalizes type initialization.
 */
void moho::CSlaveManipulatorTypeInfo::Init()
{
  size_ = sizeof(CSlaveManipulator);
  ConfigureLifecycleCallbacks(this);
  AddBase_IAniManipulator(this);
  scfa::RType::Init();
  Finish();
}

namespace scfa
{
  /**
   * Builds one typed reflection reference for `moho::CSlaveManipulator*`,
   * preserving dynamic-derived ownership and base-offset adjustment.
   */
  scfa::RRef* RRef_CSlaveManipulator(
    scfa::RRef* const outRef,
    moho::CSlaveManipulator* const value
  )
  {
    return scfa::WriteDerivedRef(outRef, value);
  }
} // namespace scfa

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CSlaveManipulatorTypeInfoStartup_28b2e3,
  register_CSlaveManipulatorTypeInfoStartup
)

SCFA_PREREGISTER_INIT(
  preregister_CSlaveManipulatorTypeInfo_28b2e3,
  preregister_CSlaveManipulatorTypeInfo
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
  struct CSlaveManipulatorLuaFuncDefBootstrap
  {
    CSlaveManipulatorLuaFuncDefBootstrap()
    {
      (void)::moho::func_CreateSlaver_LuaFuncDef();
      (void)::moho::func_CSlaveManipulatorSetMaxRate_LuaFuncDef();
    }
  };

  const CSlaveManipulatorLuaFuncDefBootstrap gCSlaveManipulatorLuaFuncDefBootstrap{};
} // namespace
