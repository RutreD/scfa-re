// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/animation/AniPoseBones.h"
#include "moho/core/PartSlab.h"
#include "moho/animation/CSlideManipulator.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/lua/CScrLuaObjectFactory.h"

#include "moho/math/Vector3f.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "lua/LuaObject.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/Unit.h"
#include "moho/math/Vector3.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace moho
{
  moho::math::Vector3f*
  MultQuadVec(moho::math::Vector3f* dest, const moho::math::Vector3f* vec, const moho::math::Quaternionf* quat);
}

namespace
{
  constexpr const char* kExpectedGameObjectError = "A game object is required. (Did you use '.' where ':' belongs?)";
  constexpr const char* kIncorrectGameObjectTypeError =
    "Wrong type of game object.  (Did you call it using '.' instead of ':'?)";

  constexpr const char* kSlideLuaClassName = "CSlideManipulator";
  constexpr float kSlideRateScale = 0.1f;
  constexpr float kSlideInitialSpeed = std::numeric_limits<float>::infinity();
  constexpr const char* kCreateSliderName = "CreateSlider";
  constexpr const char* kCreateSliderClassName = "<global>";
  constexpr const char* kCreateSliderHelpText =
    "CreateSlider(unit, bone, [goal_x, goal_y, goal_z, [speed, [world_space]]])";

  constexpr const char* kSetWorldUnitsName = "SetWorldUnits";
  constexpr const char* kSetWorldUnitsHelpText = "CSlideManipulator:SetWorldUnits(bool)";
  constexpr const char* kSetSpeedName = "SetSpeed";
  constexpr const char* kSetSpeedHelpText = "CSlideManipulator:SetSpeed(speed)";
  constexpr const char* kSetAccelerationName = "SetAcceleration";
  constexpr const char* kSetAccelerationHelpText = "CSlideManipulator:SetAcceleration(acc)";
  constexpr const char* kSetDecelerationName = "SetDeceleration";
  constexpr const char* kSetDecelerationHelpText = "CSlideManipulator:SetDeceleration(dec)";
  constexpr const char* kSetGoalName = "SetGoal";
  constexpr const char* kSetGoalHelpText = "CSlideManipulator:SetGoal(goal_x, goal_y, goal_z)";
  constexpr const char* kBeenDestroyedName = "BeenDestroyed";
  constexpr const char* kBeenDestroyedHelpText = "CSlideManipulator:BeenDestroyed()";

  // -- MSVC's own compiler-generated dynamic initializer for this global runs
  moho::CSlideManipulatorSerializer gCSlideManipulatorSerializer;

  /**
   * Forces this translation unit's global `CSlideManipulatorSerializer` instance to link into the reflection bootstrap
   * sequence.
   */
  void register_CSlideManipulatorSerializer()
  {
    (void)gCSlideManipulatorSerializer;
  }

  struct CSlideManipulatorSerializerStartupBootstrap
  {
    CSlideManipulatorSerializerStartupBootstrap()
    {
      register_CSlideManipulatorSerializer();
    }
  };

  [[maybe_unused]] CSlideManipulatorSerializerStartupBootstrap gCSlideManipulatorSerializerStartupBootstrap;

  /**
   * Predicate that computes the current manipulator-to-goal distance and the kinematic braking distance from the
   * deceleration rate and current speed.
   */
  [[nodiscard]] bool ShouldDecelerateBeforeGoal(
    const moho::CSlideManipulator& manipulator
  )
  {
    const moho::math::Vector3f delta{
      manipulator.mGoal.x - manipulator.mCurrentPosition.x,
      manipulator.mGoal.y - manipulator.mCurrentPosition.y,
      manipulator.mGoal.z - manipulator.mCurrentPosition.z
    };
    const float remainingDistance = std::sqrt(((delta.x * delta.x) + (delta.z * delta.z)) + (delta.y * delta.y));

    const float decelRate = manipulator.mDeceleration * 10.0f;
    const float brakingDistance = (decelRate > 0.0f)
      ? ((manipulator.mCurrentSpeed * 10.0f) * (manipulator.mCurrentSpeed * 10.0f)) / (decelRate * 2.0f)
      : 0.0f;
    return brakingDistance > remainingDistance;
  }

  [[nodiscard]] moho::CSlideManipulatorTypeInfo* AcquireCSlideManipulatorTypeInfo()
  {
    static moho::CSlideManipulatorTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Constructs and preregisters startup reflection metadata for
   * `CSlideManipulator`.
   */
  [[nodiscard]] scfa::RType* preregister_CSlideManipulatorTypeInfo()
  {
    moho::CSlideManipulatorTypeInfo* const typeInfo = AcquireCSlideManipulatorTypeInfo();
    scfa::PreRegisterRType(typeid(moho::CSlideManipulator), typeInfo);
    return typeInfo;
  }

  /**
   * Registers startup `CSlideManipulator` type-info preregistration.
   */
  void register_CSlideManipulatorTypeInfoStartup()
  {
    (void)preregister_CSlideManipulatorTypeInfo();
  }

  struct CSlideManipulatorTypeInfoStartupBootstrap
  {
    CSlideManipulatorTypeInfoStartupBootstrap()
    {
      register_CSlideManipulatorTypeInfoStartup();
    }
  };

  CSlideManipulatorTypeInfoStartupBootstrap gCSlideManipulatorTypeInfoStartupBootstrap;

  /**
   * Resolves/caches reflection type metadata for `CSlideManipulator`.
   */
  [[nodiscard]] scfa::RType* CachedCSlideManipulatorType()
  {
    if (!moho::CSlideManipulator::sType) {
      moho::CSlideManipulator::sType = scfa::LookupRType(typeid(moho::CSlideManipulator));
    }
    if (!moho::CSlideManipulator::sType) {
      moho::CSlideManipulator::sType = scfa::REF_FindTypeNamed("CSlideManipulator");
    }
    if (!moho::CSlideManipulator::sType) {
      moho::CSlideManipulator::sType = scfa::REF_FindTypeNamed("Moho::CSlideManipulator");
    }
    return moho::CSlideManipulator::sType;
  }

  /**
   * Converts one Lua object to `CSlideManipulator*` with type errors for invalid
   * game-object payloads and `nullptr` return for destroyed objects.
   */
  [[nodiscard]] moho::CSlideManipulator* GetCSlideManipulatorOptional(
    const LuaPlus::LuaObject& object,
    LuaPlus::LuaState* const state
  )
  {
    moho::CScriptObject** const scriptObjectSlot = moho::SCR_FromLua_CScriptObject(object);
    if (scriptObjectSlot == nullptr) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kExpectedGameObjectError);
      return nullptr;
    }

    moho::CScriptObject* const scriptObject = *scriptObjectSlot;
    if (scriptObject == nullptr) {
      return nullptr;
    }

    const scfa::RRef sourceRef = moho::SCR_MakeScriptObjectRef(scriptObject);
    const scfa::RType* const slideType = CachedCSlideManipulatorType();
    const scfa::RRef upcast = slideType ? scfa::REF_UpcastPtr(sourceRef, slideType) : scfa::RRef{};
    if (!upcast.mObj) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
      return nullptr;
    }

#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSleep): a script call on a manipulator may change what
    // its pose step does.
    moho::POSE_WakeActor(
      static_cast<moho::IAniManipulator*>(static_cast<moho::CSlideManipulator*>(upcast.mObj))->mOwnerActor
    );
#endif
    return static_cast<moho::CSlideManipulator*>(upcast.mObj);
  }

  /**
   * Writes one new goal vector, applies actor-pose scaling when not using world units, and updates the task-event
   * signaled lane when goal equals current slide position.
   */
  void SetSlideManipulatorGoal(
    moho::CSlideManipulator* const manipulator,
    const moho::math::Vector3f& goal
  )
  {
    manipulator->mGoal = goal;

    if (manipulator->mWorldUnits == 0u && manipulator->mOwnerActor && manipulator->mOwnerActor->mPose.get()) {
      const float scale = manipulator->mOwnerActor->mPose.get()->mScale;
      manipulator->mGoal.x *= scale;
      manipulator->mGoal.y *= scale;
      manipulator->mGoal.z *= scale;
    }

    const bool reachedGoal = manipulator->mGoal == manipulator->mCurrentPosition;
    manipulator->EventSetSignaled(reachedGoal);
  }

  /**
   * Applies one requested slide speed to the runtime lanes, clamping non-positive values to disabled speed (`-1`) and
   * optionally converting to pose-space units when world-units mode is disabled.
   */
  [[nodiscard]] moho::CSlideManipulator* ApplySlideManipulatorRequestedSpeed(
    moho::CSlideManipulator* const manipulator,
    const float requestedSpeed
  ) noexcept
  {
    if (!(requestedSpeed > 0.0f)) {
      manipulator->mSpeed = -1.0f;
      manipulator->mCurrentSpeed = 0.0f;
      return manipulator;
    }

    const float scaledSpeed = requestedSpeed * kSlideRateScale;
    manipulator->mSpeed = scaledSpeed;
    if (
      manipulator->mWorldUnits == 0u && manipulator->mOwnerActor != nullptr &&
      manipulator->mOwnerActor->mPose.get() != nullptr
    ) {
      manipulator->mSpeed = manipulator->mOwnerActor->mPose.get()->mScale * scaledSpeed;
    }

    return manipulator;
  }

  /**
   * Fills one LuaObject with the cached `CSlideManipulator` metatable factory
   * result and returns the destination slot.
   */
  [[nodiscard]] LuaPlus::LuaObject* func_CreateCSlideManipulatorObject(
    LuaPlus::LuaObject* const object,
    LuaPlus::LuaState* const state
  )
  {
    *object = moho::CScrLuaMetatableFactory<moho::CSlideManipulator>::Instance().Get(state);
    return object;
  }
} // namespace

namespace moho
{
  scfa::RType* CSlideManipulator::sType = nullptr;
  CScrLuaMetatableFactory<CSlideManipulator> CScrLuaMetatableFactory<CSlideManipulator>::sInstance{};
} // namespace moho

/**
 * Loads `IAniManipulator` base state, current/goal vectors, scalar motion
 * parameters, and the world-units flag.
 */
void moho::CSlideManipulator::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  archive->Read(scfa::RTypeOf<moho::IAniManipulator>(), static_cast<moho::IAniManipulator*>(this), owner);

  scfa::RType* const vectorType = scfa::RTypeOf<moho::math::Vector3f>();
  archive->Read(vectorType, &mCurrentPosition, owner);
  archive->Read(vectorType, &mGoal, owner);

  archive->ReadFloat(&mSpeed);
  archive->ReadFloat(&mCurrentSpeed);
  archive->ReadFloat(&mAcceleration);
  archive->ReadFloat(&mDeceleration);

  bool worldUnits = mWorldUnits != 0u;
  archive->ReadBool(&worldUnits);
  mWorldUnits = worldUnits ? 1u : 0u;
}

/**
 * Saves `IAniManipulator` base state, current/goal vectors, scalar motion
 * parameters, and the world-units flag.
 */
void moho::CSlideManipulator::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  archive->Write(
    scfa::RTypeOf<moho::IAniManipulator>(),
    const_cast<moho::IAniManipulator*>(static_cast<const moho::IAniManipulator*>(this)),
    owner
  );

  scfa::RType* const vectorType = scfa::RTypeOf<moho::math::Vector3f>();
  archive->Write(vectorType, &mCurrentPosition, owner);
  archive->Write(vectorType, &mGoal, owner);

  archive->WriteFloat(mSpeed);
  archive->WriteFloat(mCurrentSpeed);
  archive->WriteFloat(mAcceleration);
  archive->WriteFloat(mDeceleration);
  archive->WriteBool(mWorldUnits != 0u);
}

/**
 * Stores one metatable-factory index used by `CScrLuaObjectFactory::Get`.
 */
moho::CScrLuaMetatableFactory<moho::CSlideManipulator>::CScrLuaMetatableFactory()
  : CScrLuaObjectFactory(CScrLuaObjectFactory::AllocateFactoryObjectIndex())
{}

moho::CScrLuaMetatableFactory<moho::CSlideManipulator>&
moho::CScrLuaMetatableFactory<moho::CSlideManipulator>::Instance()
{
  return sInstance;
}

/**
 * Creates the default metatable used by `CSlideManipulator` Lua userdata.
 */
LuaPlus::LuaObject moho::CScrLuaMetatableFactory<moho::CSlideManipulator>::Create(
  LuaPlus::LuaState* const state
)
{
  return SCR_CreateSimpleMetatable(state);
}

/**
 * Builds detached/default slide-manipulator state used by reflection allocator
 * lanes.
 */
moho::CSlideManipulator::CSlideManipulator()
  : IAniManipulator()
{
  mCurrentPosition = {};
  mGoal = {};
  mSpeed = kSlideInitialSpeed;
  mCurrentSpeed = 0.0f;
  mAcceleration = 0.0f;
  mDeceleration = 0.0f;
  mWorldUnits = 0u;
}

/**
 * Builds the slide manipulator, creates its Lua userdata, and arms the watched
 * bone/signaled state.
 */
moho::CSlideManipulator::CSlideManipulator(
  moho::Sim* const sim,
  moho::CAniActor* const ownerActor,
  const int boneIndex
)
  : IAniManipulator(sim, ownerActor, 0)
{
  mCurrentPosition = {};
  mGoal = {};
  mSpeed = kSlideInitialSpeed;
  mCurrentSpeed = 0.0f;
  mAcceleration = 0.0f;
  mDeceleration = 0.0f;
  mWorldUnits = 0u;

  LuaPlus::LuaObject arg3{};
  LuaPlus::LuaObject arg2{};
  LuaPlus::LuaObject arg1{};
  LuaPlus::LuaObject metatable{};
  LuaPlus::LuaObject* const scriptFactory = func_CreateCSlideManipulatorObject(&metatable, sim->mLuaState);
  CreateLuaObject(*scriptFactory, arg1, arg2, arg3);

  AddWatchBone(boneIndex);
  EventSetSignaled(true);
}

/**
 * Advances one step toward goal, updates pose-space translation of the watched
 * bone, and marks completion when the destination is reached.
 */
bool moho::CSlideManipulator::ManipulatorUpdate()
{
  const SAniManipBinding* const watchedBinding = mWatchBones.begin();
  if (watchedBinding == nullptr || (watchedBinding->mFlags & 0x8000) == 0) {
    return false;
  }

  const SSlideStep stepped = NextSlideStep();
  mCurrentSpeed = stepped.mSpeed;
  mCurrentPosition = stepped.mPosition;
  EventSetSignaled(stepped.mSignal);

  CAniPoseBone* const watchedBone = moho::ResolvePoseBone(mOwnerActor, watchedBinding->mBoneIndex);
  if (watchedBone == nullptr) {
    return true;
  }

  moho::math::Vector3f rotatedOffset{};
  MultQuadVec(&rotatedOffset, &mCurrentPosition, &watchedBone->mLocalTransform.orient_);
  watchedBone->mLocalTransform.pos_.x += rotatedOffset.x;
  watchedBone->mLocalTransform.pos_.y += rotatedOffset.y;
  watchedBone->mLocalTransform.pos_.z += rotatedOffset.z;
  // `CAniPose::MarkBoneDirty`, which also dirties every child bone below the
  // slid one -- not just this bone's flag.
  watchedBone->mPose->MarkBoneDirty(watchedBone->mIdx);
  if (mSpeed < 0.0f) {
    watchedBone->mSkipNextInterp = 1;
  }

  return true;
}

/**
 * Its own function (engine refactor) so that `EvaluatePoseStep` predicts the step with the same instructions.
 */
moho::CSlideManipulator::SSlideStep moho::CSlideManipulator::NextSlideStep() const
{
  // `max > v ? v : max`, then `0 > v ? 0 : v`, so an unordered speed lands on
  // `max`.
  const auto clampStepSpeed = [](const float speed, const float maxSpeed) noexcept {
    const float capped = (maxSpeed > speed) ? speed : maxSpeed;
    return (0.0f > capped) ? 0.0f : capped;
  };

  SSlideStep step{mCurrentPosition, mCurrentSpeed, false};
  const float maxSpeed = mSpeed;
  if (maxSpeed > 0.0f) {
    if (mDeceleration > 0.0f && ShouldDecelerateBeforeGoal(*this)) {
      step.mSpeed = clampStepSpeed(mCurrentSpeed - (mDeceleration * kSlideRateScale), maxSpeed);
    } else if (mAcceleration > 0.0f) {
      step.mSpeed = clampStepSpeed((mAcceleration * kSlideRateScale) + mCurrentSpeed, maxSpeed);
    } else {
      step.mSpeed = maxSpeed;
    }
  }

  moho::math::Vector3f delta{mGoal.x - mCurrentPosition.x, mGoal.y - mCurrentPosition.y, mGoal.z - mCurrentPosition.z};

  if (maxSpeed > 0.0f && VecLimitLengthTo(&delta, step.mSpeed)) {
    step.mPosition.x += delta.x;
    step.mPosition.y += delta.y;
    step.mPosition.z += delta.z;
    step.mSignal = false;
  } else {
    step.mSpeed = 0.0f;
    step.mPosition = mGoal;
    step.mSignal = true;
  }
  return step;
}

/**
 * The update returns before any write without an active first watch bone. Otherwise it stores the step's speed,
 * position and signal, and adds the position, turned by the watched bone's orientation, to that bone.
 */
std::uint8_t moho::CSlideManipulator::EvaluatePoseStep(
  bool& outSteady
) const
{
  outSteady = false;
  const SAniManipBinding* const watchedBinding = mWatchBones.begin();
  if (watchedBinding == nullptr || (watchedBinding->mFlags & 0x8000) == 0) {
    outSteady = true;
    return kPoseWriteNone;
  }

  const SSlideStep stepped = NextSlideStep();
  outSteady = std::memcmp(&stepped.mSpeed, &mCurrentSpeed, sizeof(float)) == 0 &&
    std::memcmp(&stepped.mPosition, &mCurrentPosition, sizeof(moho::math::Vector3f)) == 0 &&
    stepped.mSignal == mTriggered && (!stepped.mSignal || mWaitLinks.mNext == &mWaitLinks);

  if (moho::ResolvePoseBone(mOwnerActor, watchedBinding->mBoneIndex) == nullptr) {
    return kPoseWriteNone;
  }
  return mSpeed < 0.0f ? kPoseWriteOffsetNoInterp : kPoseWriteOffset;
}

/**
 * Stores clamped acceleration scalar as runtime rate (`max(0,value) * 0.1`).
 */
moho::CSlideManipulator* moho::CSlideManipulator::SetAccelerationRateFromScript(
  const float value
) noexcept
{
  const float clampedValue = value > 0.0f ? value : 0.0f;
  mAcceleration = clampedValue * kSlideRateScale;
  return this;
}

/**
 * Stores clamped deceleration scalar as runtime rate (`max(0,value) * 0.1`).
 */
moho::CSlideManipulator* moho::CSlideManipulator::SetDecelerationRateFromScript(
  const float value
) noexcept
{
  const float clampedValue = value > 0.0f ? value : 0.0f;
  mDeceleration = clampedValue * kSlideRateScale;
  return this;
}

/**
 * Sets world-units flag lane used by goal/move conversion logic.
 */
void moho::CSlideManipulator::SetWorldUnits(
  const bool enabled
) noexcept
{
  mWorldUnits = enabled ? 1u : 0u;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CreateSliderL`.
 */
int moho::cfunc_CreateSlider(
  lua_State* const luaContext
)
{
  return cfunc_CreateSliderL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads `(unit, bone, [goal_x, goal_y, goal_z, [speed, [world_space]]])`,
 * constructs one slide manipulator, and returns it to Lua.
 */
int moho::cfunc_CreateSliderL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  const int argumentCount = lua_gettop(rawState);
  if (argumentCount < 2 || argumentCount > 7) {
    LuaPlus::LuaState::Error(
      state, "%s\n  accepts %d to %d arguments, but received %d", kCreateSliderHelpText, 2, 7, argumentCount
    );
  }

  const LuaPlus::LuaObject unitObject(LuaPlus::LuaStackObject(state, 1));
  moho::Unit* const unit = moho::SCR_FromLua_Unit(unitObject);
  (void)unit->AniActor->GetSkeleton();

  LuaPlus::LuaStackObject boneArg(state, 2);
  const int boneIndex = unit->AniActor->ResolveBoneIndex(boneArg);
  if (boneIndex < 0) {
    LuaPlus::LuaState::Error(boneArg.m_state, "A legal bone is required");
  }

  moho::CSlideManipulator* const manipulator =
    [&] { // Added in our engine implementation: made in the unit's part block (sim_UnitParts)
    const moho::SUnitPartScope partScope(unit);
    return new moho::CSlideManipulator(unit->SimulationRef, unit->AniActor, boneIndex);
  }();

  if (argumentCount >= 7) {
    manipulator->SetWorldUnits(LuaPlus::LuaStackObject(state, 7).GetBoolean());
  }

  if (argumentCount >= 3) {
    LuaPlus::LuaStackObject goalZ(state, 5);
    if (lua_type(rawState, 5) != LUA_TNUMBER) {
      goalZ.TypeError("number");
    }
    const float z = static_cast<float>(lua_tonumber(rawState, 5));

    LuaPlus::LuaStackObject goalY(state, 4);
    if (lua_type(rawState, 4) != LUA_TNUMBER) {
      goalY.TypeError("number");
    }
    const float y = static_cast<float>(lua_tonumber(rawState, 4));

    LuaPlus::LuaStackObject goalX(state, 3);
    if (lua_type(rawState, 3) != LUA_TNUMBER) {
      goalX.TypeError("number");
    }
    const float x = static_cast<float>(lua_tonumber(rawState, 3));

    const moho::math::Vector3f goal{x, y, z};
    SetSlideManipulatorGoal(manipulator, goal);
  }

  if (argumentCount >= 6) {
    LuaPlus::LuaStackObject speedArg(state, 6);
    if (lua_type(rawState, 6) != LUA_TNUMBER) {
      speedArg.TypeError("number");
    }

    const float requestedSpeed = static_cast<float>(lua_tonumber(rawState, 6));
    (void)ApplySlideManipulatorRequestedSpeed(manipulator, requestedSpeed);
  }

  manipulator->mLuaObj.PushStack(state);
  return 1;
}

/**
 * Publishes the global `CreateSlider(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CreateSlider_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kCreateSliderName,
    &moho::cfunc_CreateSlider,
    nullptr,
    kCreateSliderClassName,
    kCreateSliderHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CSlideManipulatorSetWorldUnitsL`.
 */
int moho::cfunc_CSlideManipulatorSetWorldUnits(
  lua_State* const luaContext
)
{
  return cfunc_CSlideManipulatorSetWorldUnitsL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CSlideManipulator:SetWorldUnits(bool)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CSlideManipulatorSetWorldUnits_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kSetWorldUnitsName,
    &moho::cfunc_CSlideManipulatorSetWorldUnits,
    &CScrLuaMetatableFactory<CSlideManipulator>::Instance(),
    kSlideLuaClassName,
    kSetWorldUnitsHelpText
  );
  return &binder;
}

/**
 * Resolves one `CSlideManipulator*` and updates world-unit mode from Lua arg #2.
 */
int moho::cfunc_CSlideManipulatorSetWorldUnitsL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetWorldUnitsHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CSlideManipulator* const manipulator = SCR_FromLua_CSlideManipulator(manipObject, state);
  manipulator->SetWorldUnits(LuaPlus::LuaStackObject(state, 2).GetBoolean());

  lua_settop(rawState, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CSlideManipulatorSetSpeedL`.
 */
int moho::cfunc_CSlideManipulatorSetSpeed(
  lua_State* const luaContext
)
{
  return cfunc_CSlideManipulatorSetSpeedL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CSlideManipulator:SetSpeed(speed)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CSlideManipulatorSetSpeed_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kSetSpeedName,
    &moho::cfunc_CSlideManipulatorSetSpeed,
    &CScrLuaMetatableFactory<CSlideManipulator>::Instance(),
    kSlideLuaClassName,
    kSetSpeedHelpText
  );
  return &binder;
}

/**
 * Applies one speed scalar and optional pose-space scale conversion.
 */
int moho::cfunc_CSlideManipulatorSetSpeedL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetSpeedHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CSlideManipulator* const manipulator = GetCSlideManipulatorOptional(manipObject, state);
  if (manipulator == nullptr) {
    lua_pushnil(rawState);
    (void)lua_gettop(rawState);
    return 1;
  }

  const LuaPlus::LuaStackObject speedArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    speedArg.TypeError("number");
  }
  const float requestedSpeed = static_cast<float>(lua_tonumber(rawState, 2));
  (void)ApplySlideManipulatorRequestedSpeed(manipulator, requestedSpeed);

  lua_settop(rawState, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CSlideManipulatorSetAccelerationL`.
 */
int moho::cfunc_CSlideManipulatorSetAcceleration(
  lua_State* const luaContext
)
{
  return cfunc_CSlideManipulatorSetAccelerationL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CSlideManipulator:SetAcceleration(acc)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CSlideManipulatorSetAcceleration_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kSetAccelerationName,
    &moho::cfunc_CSlideManipulatorSetAcceleration,
    &CScrLuaMetatableFactory<CSlideManipulator>::Instance(),
    kSlideLuaClassName,
    kSetAccelerationHelpText
  );
  return &binder;
}

/**
 * Stores clamped acceleration (`max(0,arg) * 0.1`) into the manipulator lane.
 */
int moho::cfunc_CSlideManipulatorSetAccelerationL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetAccelerationHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CSlideManipulator* const manipulator = SCR_FromLua_CSlideManipulator(manipObject, state);

  const LuaPlus::LuaStackObject accelerationArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    accelerationArg.TypeError("number");
  }

  const float requestedAcceleration = static_cast<float>(lua_tonumber(rawState, 2));
  (void)manipulator->SetAccelerationRateFromScript(requestedAcceleration);

  lua_settop(rawState, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CSlideManipulatorSetDecelerationL`.
 */
int moho::cfunc_CSlideManipulatorSetDeceleration(
  lua_State* const luaContext
)
{
  return cfunc_CSlideManipulatorSetDecelerationL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CSlideManipulator:SetDeceleration(dec)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CSlideManipulatorSetDeceleration_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kSetDecelerationName,
    &moho::cfunc_CSlideManipulatorSetDeceleration,
    &CScrLuaMetatableFactory<CSlideManipulator>::Instance(),
    kSlideLuaClassName,
    kSetDecelerationHelpText
  );
  return &binder;
}

/**
 * Stores clamped deceleration (`max(0,arg) * 0.1`) into the manipulator lane.
 */
int moho::cfunc_CSlideManipulatorSetDecelerationL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetDecelerationHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CSlideManipulator* const manipulator = SCR_FromLua_CSlideManipulator(manipObject, state);

  const LuaPlus::LuaStackObject decelerationArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    decelerationArg.TypeError("number");
  }

  const float requestedDeceleration = static_cast<float>(lua_tonumber(rawState, 2));
  (void)manipulator->SetDecelerationRateFromScript(requestedDeceleration);

  lua_settop(rawState, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CSlideManipulatorSetGoalL`.
 */
int moho::cfunc_CSlideManipulatorSetGoal(
  lua_State* const luaContext
)
{
  return cfunc_CSlideManipulatorSetGoalL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CSlideManipulator:SetGoal(goal_x, goal_y, goal_z)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CSlideManipulatorSetGoal_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kSetGoalName,
    &moho::cfunc_CSlideManipulatorSetGoal,
    &CScrLuaMetatableFactory<CSlideManipulator>::Instance(),
    kSlideLuaClassName,
    kSetGoalHelpText
  );
  return &binder;
}

/**
 * Reads `(self, x, y, z)` and applies goal update semantics to the slide
 * manipulator runtime lane.
 */
int moho::cfunc_CSlideManipulatorSetGoalL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 4, kSetGoalHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CSlideManipulator* const manipulator = SCR_FromLua_CSlideManipulator(manipObject, state);

  const LuaPlus::LuaStackObject zArg(state, 4);
  if (lua_type(rawState, 4) != LUA_TNUMBER) {
    zArg.TypeError("number");
  }
  const float z = static_cast<float>(lua_tonumber(rawState, 4));

  const LuaPlus::LuaStackObject yArg(state, 3);
  if (lua_type(rawState, 3) != LUA_TNUMBER) {
    yArg.TypeError("number");
  }
  const float y = static_cast<float>(lua_tonumber(rawState, 3));

  const LuaPlus::LuaStackObject xArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    xArg.TypeError("number");
  }
  const float x = static_cast<float>(lua_tonumber(rawState, 2));

  const moho::math::Vector3f goal{x, y, z};
  SetSlideManipulatorGoal(manipulator, goal);

  lua_settop(rawState, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CSlideManipulatorBeenDestroyedL`.
 */
int moho::cfunc_CSlideManipulatorBeenDestroyed(
  lua_State* const luaContext
)
{
  return cfunc_CSlideManipulatorBeenDestroyedL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CSlideManipulator:BeenDestroyed()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CSlideManipulatorBeenDestroyed_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kBeenDestroyedName,
    &moho::cfunc_CSlideManipulatorBeenDestroyed,
    &CScrLuaMetatableFactory<CSlideManipulator>::Instance(),
    kSlideLuaClassName,
    kBeenDestroyedHelpText
  );
  return &binder;
}

/**
 * Returns whether the optional slide-manipulator object reference is null.
 */
int moho::cfunc_CSlideManipulatorBeenDestroyedL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kBeenDestroyedHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CSlideManipulator* const manipulator = GetCSlideManipulatorOptional(manipObject, state);

  lua_pushboolean(rawState, manipulator == nullptr);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Allocates one `CSlideManipulator`, runs detached default construction, and
 * returns the typed reflection reference.
 */
scfa::RRef moho::CSlideManipulatorTypeInfo::NewRef()
{
  return scfa::NewObjectRef<CSlideManipulator>();
}

/**
 * Constructs one detached `CSlideManipulator` in caller-owned storage and
 * returns its typed reflection reference.
 */
scfa::RRef moho::CSlideManipulatorTypeInfo::CtrRef(
  void* const objectStorage
)
{
  CSlideManipulator* object = nullptr;
  if (objectStorage) {
    object = new (objectStorage) CSlideManipulator();
  }

  scfa::RRef out{};
  scfa::RRef_CSlideManipulator(&out, object);
  return out;
}

/**
 * Deletes one heap-owned `CSlideManipulator`.
 */
void moho::CSlideManipulatorTypeInfo::Delete(
  void* const objectStorage
)
{
  delete static_cast<CSlideManipulator*>(objectStorage);
}

/**
 * Runs non-deleting in-place destructor logic for `CSlideManipulator`.
 */
void moho::CSlideManipulatorTypeInfo::Destruct(
  void* const objectStorage
)
{
  if (!objectStorage) {
    return;
  }

  static_cast<CSlideManipulator*>(objectStorage)->~CSlideManipulator();
}

/**
 * Registers `IAniManipulator` as reflected base at offset `0`.
 */
void moho::CSlideManipulatorTypeInfo::AddBase_IAniManipulator(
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
moho::CSlideManipulatorTypeInfo* moho::CSlideManipulatorTypeInfo::ConfigureCtorCallbacks(
  CSlideManipulatorTypeInfo* const typeInfo
)
{
  typeInfo->newRefFunc_ = &CSlideManipulatorTypeInfo::NewRef;
  typeInfo->ctorRefFunc_ = &CSlideManipulatorTypeInfo::CtrRef;
  return typeInfo;
}

/**
 * Installs deletion and in-place destruction callback lanes.
 */
moho::CSlideManipulatorTypeInfo* moho::CSlideManipulatorTypeInfo::ConfigureDtorCallbacks(
  CSlideManipulatorTypeInfo* const typeInfo
)
{
  typeInfo->deleteFunc_ = &CSlideManipulatorTypeInfo::Delete;
  typeInfo->dtrFunc_ = &CSlideManipulatorTypeInfo::Destruct;
  return typeInfo;
}

/**
 * Installs all reflection lifecycle callbacks on one type-info instance.
 */
moho::CSlideManipulatorTypeInfo* moho::CSlideManipulatorTypeInfo::ConfigureLifecycleCallbacks(
  CSlideManipulatorTypeInfo* const typeInfo
)
{
  ConfigureCtorCallbacks(typeInfo);
  ConfigureDtorCallbacks(typeInfo);
  return typeInfo;
}

/**
 * Returns the literal type name "CSlideManipulator" for reflection.
 */
const char* moho::CSlideManipulatorTypeInfo::GetName() const
{
  return "CSlideManipulator";
}

/**
 * Sets reflected size/callback lanes for `CSlideManipulator`, registers
 * `IAniManipulator` base metadata, then finalizes type initialization.
 */
void moho::CSlideManipulatorTypeInfo::Init()
{
  size_ = sizeof(CSlideManipulator);
  ConfigureLifecycleCallbacks(this);
  AddBase_IAniManipulator(this);
  scfa::RType::Init();
  Finish();
}

namespace scfa
{
  /**
   * Builds one typed reflection reference for `moho::CSlideManipulator*`,
   * preserving dynamic-derived ownership and base-offset adjustment.
   */
  scfa::RRef* RRef_CSlideManipulator(
    scfa::RRef* const outRef,
    moho::CSlideManipulator* const value
  )
  {
    return scfa::WriteDerivedRef(outRef, value, &CachedCSlideManipulatorType);
  }
} // namespace scfa

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CSlideManipulatorTypeInfoStartup_aadc13,
  register_CSlideManipulatorTypeInfoStartup
)

SCFA_PREREGISTER_INIT(
  preregister_CSlideManipulatorTypeInfo_aadc13,
  preregister_CSlideManipulatorTypeInfo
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
  struct CSlideManipulatorLuaFuncDefBootstrap
  {
    CSlideManipulatorLuaFuncDefBootstrap()
    {
      (void)::moho::func_CreateSlider_LuaFuncDef();
      (void)::moho::func_CSlideManipulatorSetWorldUnits_LuaFuncDef();
      (void)::moho::func_CSlideManipulatorSetSpeed_LuaFuncDef();
      (void)::moho::func_CSlideManipulatorSetAcceleration_LuaFuncDef();
      (void)::moho::func_CSlideManipulatorSetDeceleration_LuaFuncDef();
      (void)::moho::func_CSlideManipulatorSetGoal_LuaFuncDef();
      (void)::moho::func_CSlideManipulatorBeenDestroyed_LuaFuncDef();
    }
  };

  const CSlideManipulatorLuaFuncDefBootstrap gCSlideManipulatorLuaFuncDefBootstrap{};
} // namespace
