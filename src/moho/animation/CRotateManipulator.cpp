// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/animation/AniPoseBones.h"
#include "moho/core/PartSlab.h"
#include "moho/animation/CRotateManipulator.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "legacy/math/X87Math.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "lua/LuaObject.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/entity/Entity.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Vector3f.h"
#include "moho/sim/ManipulatorLuaFunctionThunks.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/Unit.h"

#include "scfa/core/reflection/StaticInitPhase.h"
#include "platform/NanSign.h"
#include "scfa/core/reflection/NewObjectRef.h"

namespace
{
  constexpr std::uint16_t kWatchBoneActiveFlag = 0x8000u;
  constexpr float kDegreesToRadians = 0.017453292f;
  constexpr float kRadiansToDegrees = 57.29578f;
  constexpr float kDegreesPerSecondToRadians = 0.0017453292f;
  constexpr float kDegreesPerSecondSquaredToRadians = 0.00017453294f;
  constexpr float kSpinDownTargetScale = 0.2f;
  constexpr float kSpinDownAngleDampen = 0.5f;

  constexpr const char* kCreateRotatorMethodName = "CreateRotator";
  constexpr const char* kCreateRotatorClassName = "<global>";
  constexpr const char* kCreateRotatorHelpText =
    "manip = CreateRotator(unit, bone, axis, [goal], [speed], [accel], [goalspeed])";
  constexpr const char* kLuaExpectedBetweenArgsWarning = "%s\n  accepts %d to %d arguments, but received %d";

  constexpr const char* kInvalidAxisError =
    "CreateRotator: Illegal axis, should be \"[+|-]x\", \"[+|-]y\", or \"[+|-]z\" but got \"%s\".";
  constexpr const char* kExpectedGameObjectError = "A game object is required. (Did you use '.' where ':' belongs?)";
  constexpr const char* kIncorrectGameObjectTypeError =
    "Wrong type of game object.  (Did you call it using '.' instead of ':'?)";

  constexpr const char* kInvalidSpinDownError = "CSpinManipulator:SetSpinDown: illegal rotator";
  constexpr const char* kInvalidGoalError = "CSpinManipulator:SetGoal: illegal rotator";
  constexpr const char* kInvalidSpeedError = "CSpinManipulator:SetSpeed: illegal rotator";
  constexpr const char* kInvalidTargetSpeedError = "CSpinManipulator:SetTargetSpeed: illegal rotator";
  constexpr const char* kInvalidAccelError = "CSpinManipulator:SetAccel: illegal rotator";
  constexpr const char* kInvalidClearFollowBoneError = "CSpinManipulator:ClearFollowBone: illegal rotator";
  constexpr const char* kInvalidSetFollowBoneError = "CSpinManipulator:SetFollowBone: illegal rotator";
  constexpr const char* kInvalidGetCurrentAngleError = "CSpinManipulator:GetCurrentAngle: illegal rotator";
  constexpr const char* kCouldNotSetCurrentAngleError = "CSpinManipulator:SetCurrentAngle: Can't change current angle";

  constexpr const char* kSetSpinDownHelpText = "RotateManipulator:SetSpinDown(self, flag)";
  constexpr const char* kSetGoalHelpText = "RotateManipulator:SetGoal(self, degrees)";
  constexpr const char* kSetSpeedHelpText = "RotateManipulator:SetSpeed(self, degrees_per_second)";
  constexpr const char* kSetTargetSpeedHelpText = "RotateManipulator:SetTargetSpeed(degrees_per_second)";
  constexpr const char* kSetAccelHelpText = "RotateManipulator:SetAccel(degrees_per_second_squared)";
  constexpr const char* kClearFollowBoneHelpText = "RotateManipulator:ClearFollowBone()";
  constexpr const char* kSetFollowBoneHelpText = "RotateManipulator:SetFollowBone(bone)";
  constexpr const char* kGetCurrentAngleHelpText = "RotateManipulator:GetCurrentAngle()";
  constexpr const char* kSetCurrentAngleHelpText = "RotateManipulator:SetCurrentAngle(angle)";

  [[nodiscard]] bool ParseAxisText(
    const char* axisText,
    moho::math::Vector3f* const outAxis
  ) noexcept
  {
    if (axisText == nullptr || outAxis == nullptr) {
      return false;
    }

    if (*axisText == '+') {
      ++axisText;
    }

    *outAxis = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    if (_stricmp(axisText, "x") == 0) {
      outAxis->x = 1.0f;
      return true;
    }
    if (_stricmp(axisText, "y") == 0) {
      outAxis->y = 1.0f;
      return true;
    }
    if (_stricmp(axisText, "z") == 0) {
      outAxis->z = 1.0f;
      return true;
    }
    if (_stricmp(axisText, "-x") == 0) {
      outAxis->x = -1.0f;
      return true;
    }
    if (_stricmp(axisText, "-y") == 0) {
      outAxis->y = -1.0f;
      return true;
    }
    if (_stricmp(axisText, "-z") == 0) {
      outAxis->z = -1.0f;
      return true;
    }
    return false;
  }

  [[nodiscard]] moho::CRotateManipulatorTypeInfo* AcquireCRotateManipulatorTypeInfo()
  {
    static moho::CRotateManipulatorTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Constructs and preregisters startup reflection metadata for
   * `CRotateManipulator`.
   */
  [[nodiscard]] scfa::RType* preregister_CRotateManipulatorTypeInfo()
  {
    moho::CRotateManipulatorTypeInfo* const typeInfo = AcquireCRotateManipulatorTypeInfo();
    scfa::PreRegisterRType(typeid(moho::CRotateManipulator), typeInfo);
    return typeInfo;
  }

  /**
   * Constructs and preregisters the `CRotateManipulator` type-info object.
   */
  void register_CRotateManipulatorTypeInfoStartup()
  {
    (void)preregister_CRotateManipulatorTypeInfo();
  }

  struct CRotateManipulatorTypeInfoStartupBootstrap
  {
    CRotateManipulatorTypeInfoStartupBootstrap()
    {
      register_CRotateManipulatorTypeInfoStartup();
    }
  };

  CRotateManipulatorTypeInfoStartupBootstrap gCRotateManipulatorTypeInfoStartupBootstrap;

  /**
   * Resolves/caches reflection type metadata for `CRotateManipulator`.
   */
  [[nodiscard]] scfa::RType* CachedCRotateManipulatorType()
  {
    if (!moho::CRotateManipulator::sType) {
      moho::CRotateManipulator::sType = scfa::LookupRType(typeid(moho::CRotateManipulator));
    }
    return moho::CRotateManipulator::sType;
  }

  // -- MSVC's own compiler-generated dynamic initializer for this global runs
  moho::CRotateManipulatorSerializer gCRotateManipulatorSerializer;

  /**
   * Forces this translation unit's global `CRotateManipulatorSerializer` instance to link into the reflection bootstrap
   * sequence.
   */
  void register_CRotateManipulatorSerializer()
  {
    (void)gCRotateManipulatorSerializer;
  }

  struct CRotateManipulatorSerializerStartupBootstrap
  {
    CRotateManipulatorSerializerStartupBootstrap()
    {
      register_CRotateManipulatorSerializer();
    }
  };

  [[maybe_unused]] CRotateManipulatorSerializerStartupBootstrap gCRotateManipulatorSerializerStartupBootstrap;

  [[nodiscard]] moho::CRotateManipulator* GetCRotateManipulatorOptional(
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
    const scfa::RType* const rotateType = CachedCRotateManipulatorType();
    const scfa::RRef upcast = rotateType ? scfa::REF_UpcastPtr(sourceRef, rotateType) : scfa::RRef{};
    if (!upcast.mObj) {
      luaL_error(state ? state->GetActiveCState() : nullptr, kIncorrectGameObjectTypeError);
      return nullptr;
    }

#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSleep): a script call on a manipulator may change what
    // its pose step does.
    moho::POSE_WakeActor(
      static_cast<moho::IAniManipulator*>(static_cast<moho::CRotateManipulator*>(upcast.mObj))->mOwnerActor
    );
#endif
    return static_cast<moho::CRotateManipulator*>(upcast.mObj);
  }

  [[nodiscard]] moho::CRotateManipulator* RequireRotateManipulator(
    const LuaPlus::LuaObject& object,
    LuaPlus::LuaState* const state,
    const char* const invalidObjectError
  )
  {
    moho::CRotateManipulator* const manipulator = GetCRotateManipulatorOptional(object, state);
    if (manipulator != nullptr) {
      return manipulator;
    }

    lua_pushstring(state->m_state, invalidObjectError);
    (void)lua_gettop(state->m_state);
    lua_error(state->m_state);
    return nullptr;
  }
} // namespace

namespace moho
{
  scfa::RType* CRotateManipulator::sType = nullptr;
} // namespace moho

/**
 * Loads `IAniManipulator` base payload, then rotate-state flags, axis,
 * angular lanes, and follow-bone index.
 */
void moho::CRotateManipulator::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  archive->Read(scfa::RTypeOf<moho::IAniManipulator>(), static_cast<moho::IAniManipulator*>(this), owner);

  bool hasGoal = mHasGoal != 0;
  archive->ReadBool(&hasGoal);
  mHasGoal = static_cast<std::uint8_t>(hasGoal ? 1 : 0);

  bool spinDown = mSpinDown != 0;
  archive->ReadBool(&spinDown);
  mSpinDown = static_cast<std::uint8_t>(spinDown ? 1 : 0);

  archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mAxis, owner);
  archive->ReadFloat(&mCurrentAngle);
  archive->ReadFloat(&mGoalAngle);
  archive->ReadFloat(&mSpeed);
  archive->ReadFloat(&mTargetSpeed);
  archive->ReadFloat(&mAccel);
  archive->ReadInt(&mFollowBone);
}

/**
 * Saves `IAniManipulator` base payload, then rotate-state flags, axis,
 * angular lanes, and follow-bone index.
 */
void moho::CRotateManipulator::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  archive->Write(scfa::RTypeOf<moho::IAniManipulator>(), this, owner);
  archive->WriteBool(mHasGoal != 0);
  archive->WriteBool(mSpinDown != 0);
  archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mAxis, owner);
  archive->WriteFloat(mCurrentAngle);
  archive->WriteFloat(mGoalAngle);
  archive->WriteFloat(mSpeed);
  archive->WriteFloat(mTargetSpeed);
  archive->WriteFloat(mAccel);
  archive->WriteInt(mFollowBone);
}

/**
 * Builds detached/default rotate-manipulator state for reflection
 * construction paths.
 */
moho::CRotateManipulator::CRotateManipulator()
  : IAniManipulator()
{
  mHasGoal = 0u;
  mSpinDown = 0u;
  mAxis = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
  mCurrentAngle = 0.0f;
  mGoalAngle = 0.0f;
  mSpeed = 0.0f;
  mTargetSpeed = 0.0f;
  mAccel = 0.0f;
  mFollowBone = -1;
}

/**
 * Builds a rotate manipulator bound to one owner actor/bone with one
 * configured axis lane.
 */
moho::CRotateManipulator::CRotateManipulator(
  const moho::math::Vector3f& axis,
  moho::Sim* const sim,
  moho::CAniActor* const ownerActor,
  const int watchedBoneIndex
)
  : IAniManipulator(sim, ownerActor, 0)
{
  mHasGoal = 0u;
  mSpinDown = 0u;
  mAxis = axis;
  mCurrentAngle = 0.0f;
  mGoalAngle = 0.0f;
  mSpeed = 0.0f;
  mTargetSpeed = 0.0f;
  mAccel = 0.0f;
  mFollowBone = -1;

  LuaPlus::LuaObject arg3{};
  LuaPlus::LuaObject arg2{};
  LuaPlus::LuaObject arg1{};
  LuaPlus::LuaObject scriptFactory = moho::CreateRotateManipulatorLuaMetatable(sim->mLuaState);
  CreateLuaObject(scriptFactory, arg1, arg2, arg3);

  AddWatchBone(watchedBoneIndex);
  EventSetSignaled(true);
}

/**
 * Applies one immediate angle to the watched bone and marks that pose lane
 * to skip interpolation on the next frame.
 */
bool moho::CRotateManipulator::SetCurrentAngle(
  const float angleRadians
)
{
  if (mOwnerActor == nullptr || mOwnerActor->mPose.get() == nullptr || mWatchBones.begin() == nullptr) {
    return false;
  }

  const std::int32_t watchedBoneIndex = mWatchBones.begin()->mBoneIndex;
  moho::CAniPoseBone* const watchedBone = moho::ResolvePoseBone(mOwnerActor, watchedBoneIndex);
  if (watchedBone == nullptr) {
    return false;
  }

  watchedBone->mSkipNextInterp = 1u;
  moho::math::Quaternionf rotation{};
  moho::EulerRollToQuat(&mAxis, &rotation, angleRadians);
  watchedBone->Rotate(rotation);
  mCurrentAngle = angleRadians;
  ForgetPoseWrites(); // Added in our engine implementation (sim_PoseSteadySkip)
  return true;
}

/**
 * Sets spin-down mode flag lane.
 */
void moho::CRotateManipulator::SetSpinDownEnabled(
  const bool enabled
) noexcept
{
  mSpinDown = enabled ? 1u : 0u;
}

/**
 * Updates follow-bone index and marks goal state dirty for next tick.
 */
void moho::CRotateManipulator::SetFollowBoneTarget(
  const int followBoneIndex
) noexcept
{
  mFollowBone = followBoneIndex;
  mHasGoal = 1u;
}

/**
 * Advances rotate-manipulator angular lanes (goal/follow/spin-down logic),
 * writes one updated watched-bone quaternion, and updates task signal state.
 */
bool moho::CRotateManipulator::ManipulatorUpdate()
{
  const SAniManipBinding* const watchedBinding = mWatchBones.begin();
  if (watchedBinding == nullptr || (watchedBinding->mFlags & kWatchBoneActiveFlag) == 0u) {
    return false;
  }

  if (mFollowBone >= 0) {
    if (CAniPoseBone* const followBone = moho::ResolvePoseBone(mOwnerActor, mFollowBone)) {
      const VTransform& composite = followBone->GetCompositeTransform();
      const float x =
        ((composite.orient_.x * composite.orient_.z) + (composite.orient_.w * composite.orient_.y)) * 2.0f;
      // Heading is atan2(m02, m22), not atan2(m02, m00).
      const float y =
        1.0f - (((composite.orient_.x * composite.orient_.x) + (composite.orient_.y * composite.orient_.y)) * 2.0f);
      mGoalAngle = fa::atan2(x, y);
    }
  }

  const SRotateStep stepped = NextRotateStep();
  mSpeed = stepped.mSpeed;
  mCurrentAngle = stepped.mAngle;
  EventSetSignaled(stepped.mSignal);

  if (CAniPoseBone* const watchedBone = moho::ResolvePoseBone(mOwnerActor, watchedBinding->mBoneIndex)) {
    moho::math::Quaternionf rotation{};
    moho::EulerRollToQuat(&mAxis, &rotation, mCurrentAngle);
    watchedBone->Rotate(rotation);
  }

  return true;
}

/**
 * Its own function (engine refactor) so that `EvaluatePoseStep` predicts the step with the same instructions.
 */
moho::CRotateManipulator::SRotateStep moho::CRotateManipulator::NextRotateStep() const
{
  float speed = mSpeed;
  float angle = mCurrentAngle;
  bool signal = false;
  if (mSpinDown != 0u && mAccel != 0.0f) {
    const float spinDownTargetSpeed = mTargetSpeed * kSpinDownTargetScale;
    if (speed > spinDownTargetSpeed) {
      if (mAccel > platform::Abs(speed)) {
        speed = spinDownTargetSpeed;
      } else {
        speed += platform::CopySign(mAccel, -speed);
      }
      angle = moho::NormalizeAngleSignedRadians(angle + speed);
      signal = false;
    } else if (platform::Abs(angle) <= spinDownTargetSpeed) {
      angle *= kSpinDownAngleDampen;
      speed = 0.0f;
      signal = true;
    } else {
      angle = moho::NormalizeAngleSignedRadians(angle + spinDownTargetSpeed);
      signal = false;
    }
  } else if (mHasGoal != 0u) {
    const float goalDelta = moho::NormalizeAngleSignedRadians(mGoalAngle - angle);
    if (speed >= platform::Abs(goalDelta)) {
      angle = mGoalAngle;
      signal = true;
    } else {
      angle += platform::CopySign(speed, goalDelta);
      signal = false;
    }
  } else {
    if (mAccel != 0.0f && speed != mTargetSpeed) {
      // Same signed-accel test as the spin-down lane; only an ordered
      // `accel > |diff|` snaps to the target speed.
      const float diff = mTargetSpeed - speed;
      if (mAccel > platform::Abs(diff)) {
        speed = mTargetSpeed;
      } else {
        speed += platform::CopySign(mAccel, diff);
      }
    }

    signal = mTargetSpeed == speed;
    angle = moho::NormalizeAngleSignedRadians(angle + speed);
  }
  return SRotateStep{angle, speed, signal};
}

/**
 * Added in our engine implementation (sim_PoseSteadySkip).
 */
std::uint8_t moho::CRotateManipulator::EvaluatePoseStep(
  bool& outSteady
) const
{
  outSteady = false;
  const SAniManipBinding* const watchedBinding = mWatchBones.begin();
  if (watchedBinding == nullptr || (watchedBinding->mFlags & kWatchBoneActiveFlag) == 0u) {
    outSteady = true;
    return kPoseWriteNone;
  }
  if (mFollowBone >= 0) {
    return kPoseWriteUnknown;
  }
  const std::uint8_t kind =
    moho::ResolvePoseBone(mOwnerActor, watchedBinding->mBoneIndex) != nullptr ? kPoseWriteTurn : kPoseWriteNone;

  const SRotateStep stepped = NextRotateStep();
  outSteady = std::memcmp(&stepped.mSpeed, &mSpeed, sizeof(float)) == 0 &&
    std::memcmp(&stepped.mAngle, &mCurrentAngle, sizeof(float)) == 0 && stepped.mSignal == mTriggered &&
    (!stepped.mSignal || mWaitLinks.mNext == &mWaitLinks);
  return kind;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CreateRotatorL`.
 */
int moho::cfunc_CreateRotator(
  lua_State* const luaContext
)
{
  return cfunc_CreateRotatorL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global `CreateRotator(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CreateRotator_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kCreateRotatorMethodName,
    &moho::cfunc_CreateRotator,
    nullptr,
    kCreateRotatorClassName,
    kCreateRotatorHelpText
  );
  return &binder;
}

/**
 * Builds one `CRotateManipulator` from
 * `(unit, bone, axis, [goal], [speed], [accel], [goalspeed])`.
 */
int moho::cfunc_CreateRotatorL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  const int argumentCount = lua_gettop(rawState);
  if (argumentCount < 3 || argumentCount > 7) {
    LuaPlus::LuaState::Error(state, kLuaExpectedBetweenArgsWarning, kCreateRotatorHelpText, 3, 7, argumentCount);
  }

  const LuaPlus::LuaObject unitObject(LuaPlus::LuaStackObject(state, 1));
  moho::Unit* const unit = moho::SCR_FromLua_Unit(unitObject);
  (void)unit->AniActor->GetSkeleton();

  LuaPlus::LuaStackObject boneArg(state, 2);
  const int watchedBoneIndex = moho::ENTSCR_ResolveBoneIndex(unit, boneArg, false);

  LuaPlus::LuaStackObject axisArg(state, 3);
  const char* axisText = lua_tostring(rawState, 3);
  if (!axisText) {
    axisArg.TypeError("string");
  }

  moho::math::Vector3f axis{};
  if (!ParseAxisText(axisText, &axis)) {
    LuaPlus::LuaState::Error(state, kInvalidAxisError, axisArg.GetString());
  }

  moho::CRotateManipulator* const manipulator =
    [&] { // Added in our engine implementation: made in the unit's part block (sim_UnitParts)
    const moho::SUnitPartScope partScope(unit);
    return new moho::CRotateManipulator(axis, unit->SimulationRef, unit->AniActor, watchedBoneIndex);
  }();

  if (argumentCount >= 4 && lua_type(rawState, 4) != LUA_TNIL) {
    LuaPlus::LuaStackObject goalArg(state, 4);
    const float goalRadians = goalArg.GetNumber() * kDegreesToRadians;
    manipulator->mHasGoal = 1u;
    manipulator->mGoalAngle = goalRadians;
    manipulator->EventSetSignaled(goalRadians == manipulator->mCurrentAngle);
    manipulator->mSpeed = scfa::pInf * kDegreesPerSecondToRadians;
  }

  if (argumentCount >= 5 && lua_type(rawState, 5) != LUA_TNIL) {
    LuaPlus::LuaStackObject speedArg(state, 5);
    manipulator->mSpeed = speedArg.GetNumber() * kDegreesPerSecondToRadians;
  }

  if (argumentCount >= 6 && lua_type(rawState, 6) != LUA_TNIL) {
    LuaPlus::LuaStackObject accelArg(state, 6);
    manipulator->mAccel = accelArg.GetNumber() * kDegreesPerSecondSquaredToRadians;
  }

  if (argumentCount >= 7 && lua_type(rawState, 7) != LUA_TNIL) {
    LuaPlus::LuaStackObject targetSpeedArg(state, 7);
    const float targetSpeed = targetSpeedArg.GetNumber() * kDegreesPerSecondToRadians;
    manipulator->mTargetSpeed = targetSpeed;
    manipulator->EventSetSignaled(manipulator->mSpeed == targetSpeed);
  }

  manipulator->mLuaObj.PushStack(state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CRotateManipulatorSetSpinDownL`.
 */
int moho::cfunc_CRotateManipulatorSetSpinDown(
  lua_State* const luaContext
)
{
  return cfunc_CRotateManipulatorSetSpinDownL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads `(rotator, enabled)`, validates the rotator object, sets spin-down
 * mode, and returns the rotator Lua object.
 */
int moho::cfunc_CRotateManipulatorSetSpinDownL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetSpinDownHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CRotateManipulator* const manipulator = RequireRotateManipulator(manipObject, state, kInvalidSpinDownError);
  manipulator->SetSpinDownEnabled(LuaPlus::LuaStackObject(state, 2).GetBoolean());

  lua_settop(rawState, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CRotateManipulatorSetGoalL`.
 */
int moho::cfunc_CRotateManipulatorSetGoal(
  lua_State* const luaContext
)
{
  return cfunc_CRotateManipulatorSetGoalL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads `(rotator, goalDegrees)`, validates numeric input, converts to
 * radians, stores goal angle, and updates triggered state.
 */
int moho::cfunc_CRotateManipulatorSetGoalL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetGoalHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CRotateManipulator* const manipulator = RequireRotateManipulator(manipObject, state, kInvalidGoalError);

  LuaPlus::LuaStackObject goalArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    goalArg.TypeError("number");
  }

  const float goalRadians = static_cast<float>(lua_tonumber(rawState, 2)) * kDegreesToRadians;
  manipulator->mHasGoal = 1u;
  manipulator->mGoalAngle = goalRadians;
  manipulator->EventSetSignaled(goalRadians == manipulator->mCurrentAngle);

  lua_settop(rawState, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CRotateManipulatorSetSpeedL`.
 */
int moho::cfunc_CRotateManipulatorSetSpeed(
  lua_State* const luaContext
)
{
  return cfunc_CRotateManipulatorSetSpeedL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads `(rotator, speedDegPerSec)`, validates numeric input, converts to
 * radians/sec, and stores runtime speed lane.
 */
int moho::cfunc_CRotateManipulatorSetSpeedL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetSpeedHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CRotateManipulator* const manipulator = RequireRotateManipulator(manipObject, state, kInvalidSpeedError);

  LuaPlus::LuaStackObject speedArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    speedArg.TypeError("number");
  }

  manipulator->mSpeed = static_cast<float>(lua_tonumber(rawState, 2)) * kDegreesPerSecondToRadians;
  lua_settop(rawState, 1);
  return 1;
}

int moho::cfunc_CRotateManipulatorSetTargetSpeed(
  lua_State* const luaContext
)
{
  return cfunc_CRotateManipulatorSetTargetSpeedL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads `(rotator, targetSpeedDegPerSec)`, validates numeric input, converts
 * to radians/sec, stores target speed, and updates triggered state.
 */
int moho::cfunc_CRotateManipulatorSetTargetSpeedL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetTargetSpeedHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CRotateManipulator* const manipulator = RequireRotateManipulator(manipObject, state, kInvalidTargetSpeedError);

  LuaPlus::LuaStackObject targetSpeedArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    targetSpeedArg.TypeError("number");
  }

  const float targetSpeed = static_cast<float>(lua_tonumber(rawState, 2)) * kDegreesPerSecondToRadians;
  manipulator->mTargetSpeed = targetSpeed;
  manipulator->EventSetSignaled(manipulator->mSpeed == targetSpeed);

  lua_settop(rawState, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CRotateManipulatorSetAccelL`.
 */
int moho::cfunc_CRotateManipulatorSetAccel(
  lua_State* const luaContext
)
{
  return cfunc_CRotateManipulatorSetAccelL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads `(rotator, accelDegPerSecSq)`, validates numeric input, converts to
 * radians/sec^2, and stores runtime acceleration lane.
 */
int moho::cfunc_CRotateManipulatorSetAccelL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetAccelHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CRotateManipulator* const manipulator = RequireRotateManipulator(manipObject, state, kInvalidAccelError);

  LuaPlus::LuaStackObject accelArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    accelArg.TypeError("number");
  }

  manipulator->mAccel = static_cast<float>(lua_tonumber(rawState, 2)) * kDegreesPerSecondSquaredToRadians;
  lua_settop(rawState, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CRotateManipulatorClearFollowBoneL`.
 */
int moho::cfunc_CRotateManipulatorClearFollowBone(
  lua_State* const luaContext
)
{
  return cfunc_CRotateManipulatorClearFollowBoneL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads `(rotator)`, clears follow-bone target (`-1`) and marks goal state
 * dirty, then returns the rotator Lua object.
 */
int moho::cfunc_CRotateManipulatorClearFollowBoneL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kClearFollowBoneHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CRotateManipulator* const manipulator = RequireRotateManipulator(manipObject, state, kInvalidClearFollowBoneError);
  manipulator->SetFollowBoneTarget(-1);

  lua_settop(rawState, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CRotateManipulatorSetFollowBoneL`.
 */
int moho::cfunc_CRotateManipulatorSetFollowBone(
  lua_State* const luaContext
)
{
  return cfunc_CRotateManipulatorSetFollowBoneL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads `(rotator, bone)`, resolves bone index through owner actor, assigns
 * follow-bone target, and returns the rotator Lua object.
 */
int moho::cfunc_CRotateManipulatorSetFollowBoneL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetFollowBoneHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CRotateManipulator* const manipulator = RequireRotateManipulator(manipObject, state, kInvalidSetFollowBoneError);

  LuaPlus::LuaStackObject boneArg(state, 2);
  const int followBone = manipulator->mOwnerActor ? manipulator->mOwnerActor->ResolveBoneIndex(boneArg) : -1;
  if (followBone < 0) {
    LuaPlus::LuaState::Error(state, "A legal bone is required");
  }

  manipulator->SetFollowBoneTarget(followBone);
  lua_settop(rawState, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CRotateManipulatorGetCurrentAngleL`.
 */
int moho::cfunc_CRotateManipulatorGetCurrentAngle(
  lua_State* const luaContext
)
{
  return cfunc_CRotateManipulatorGetCurrentAngleL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads `(rotator)`, pushes current angle in degrees, and returns one Lua
 * number.
 */
int moho::cfunc_CRotateManipulatorGetCurrentAngleL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kGetCurrentAngleHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CRotateManipulator* const manipulator = RequireRotateManipulator(manipObject, state, kInvalidGetCurrentAngleError);

  lua_pushnumber(rawState, manipulator->mCurrentAngle * kRadiansToDegrees);
  (void)lua_gettop(rawState);
  return 1;
}

int moho::cfunc_CRotateManipulatorSetCurrentAngle(
  lua_State* const luaContext
)
{
  return cfunc_CRotateManipulatorSetCurrentAngleL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads `(rotator, angleDegrees)`, validates numeric input, converts to
 * radians, applies current-angle lane, and raises Lua error on failure.
 */
int moho::cfunc_CRotateManipulatorSetCurrentAngleL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetCurrentAngleHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CRotateManipulator* const manipulator = RequireRotateManipulator(manipObject, state, kInvalidGetCurrentAngleError);

  LuaPlus::LuaStackObject angleArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    angleArg.TypeError("number");
  }

  const float angleRadians = static_cast<float>(lua_tonumber(rawState, 2)) * kDegreesToRadians;
  if (!manipulator->SetCurrentAngle(angleRadians)) {
    lua_pushstring(rawState, kCouldNotSetCurrentAngleError);
    (void)lua_gettop(rawState);
    lua_error(rawState);
  }

  lua_settop(rawState, 1);
  return 1;
}

/**
 * Returns the literal type name "CRotateManipulator" for reflection.
 */
const char* moho::CRotateManipulatorTypeInfo::GetName() const
{
  return "CRotateManipulator";
}

/**
 * Installs all reflection lifecycle callbacks on one type-info instance.
 */
moho::CRotateManipulatorTypeInfo* moho::CRotateManipulatorTypeInfo::ConfigureLifecycleCallbacks(
  moho::CRotateManipulatorTypeInfo* const typeInfo
)
{
  typeInfo->newRefFunc_ = &moho::CRotateManipulatorTypeInfo::NewRef;
  typeInfo->ctorRefFunc_ = &moho::CRotateManipulatorTypeInfo::CtrRef;
  typeInfo->deleteFunc_ = &moho::CRotateManipulatorTypeInfo::Delete;
  typeInfo->dtrFunc_ = &moho::CRotateManipulatorTypeInfo::Destruct;
  return typeInfo;
}

/**
 * Installs allocation and placement-construction callback lanes.
 */
moho::CRotateManipulatorTypeInfo* moho::CRotateManipulatorTypeInfo::ConfigureCtorCallbacks(
  moho::CRotateManipulatorTypeInfo* const typeInfo
)
{
  typeInfo->newRefFunc_ = &moho::CRotateManipulatorTypeInfo::NewRef;
  typeInfo->ctorRefFunc_ = &moho::CRotateManipulatorTypeInfo::CtrRef;
  return typeInfo;
}

/**
 * Installs deletion and in-place destruction callback lanes.
 */
moho::CRotateManipulatorTypeInfo* moho::CRotateManipulatorTypeInfo::ConfigureDtorCallbacks(
  moho::CRotateManipulatorTypeInfo* const typeInfo
)
{
  typeInfo->deleteFunc_ = &moho::CRotateManipulatorTypeInfo::Delete;
  typeInfo->dtrFunc_ = &moho::CRotateManipulatorTypeInfo::Destruct;
  return typeInfo;
}

/**
 * Sets reflected size/callback lanes for `CRotateManipulator`, registers
 * `IAniManipulator` base metadata, then finalizes type initialization.
 */
void moho::CRotateManipulatorTypeInfo::Init()
{
  size_ = sizeof(moho::CRotateManipulator);
  ConfigureLifecycleCallbacks(this);
  AddBase_IAniManipulator(this);
  scfa::RType::Init();
  Finish();
}

scfa::RRef moho::CRotateManipulatorTypeInfo::NewRef()
{
  return scfa::NewObjectRef<moho::CRotateManipulator>();
}

/**
 * Constructs one detached `CRotateManipulator` in caller-owned storage and
 * returns its typed reflection reference.
 */
scfa::RRef moho::CRotateManipulatorTypeInfo::CtrRef(
  void* const objectStorage
)
{
  moho::CRotateManipulator* object = nullptr;
  if (objectStorage != nullptr) {
    object = new (objectStorage) moho::CRotateManipulator();
  }

  scfa::RRef out{};
  scfa::RRef_CRotateManipulator(&out, object);
  return out;
}

void moho::CRotateManipulatorTypeInfo::Delete(
  void* const objectStorage
)
{
  delete static_cast<moho::CRotateManipulator*>(objectStorage);
}

void moho::CRotateManipulatorTypeInfo::Destruct(
  void* const objectStorage
)
{
  if (objectStorage != nullptr) {
    static_cast<moho::CRotateManipulator*>(objectStorage)->~CRotateManipulator();
  }
}

void moho::CRotateManipulatorTypeInfo::AddBase_IAniManipulator(
  scfa::RType* const typeInfo
)
{
  scfa::AddReflectedBaseViaSlot<moho::IAniManipulator>(typeInfo);
}

/**
 * Builds one typed reflection reference for `moho::CRotateManipulator*`,
 * preserving dynamic-derived ownership and base-offset adjustment.
 */
scfa::RRef* scfa::RRef_CRotateManipulator(
  scfa::RRef* const outRef,
  moho::CRotateManipulator* const value
)
{
  const scfa::RRef typed = scfa::MakeDerivedRef(value, CachedCRotateManipulatorType());
  outRef->mObj = typed.mObj;
  outRef->mType = typed.mType;
  return outRef;
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CRotateManipulatorTypeInfoStartup_072343,
  register_CRotateManipulatorTypeInfoStartup
)

SCFA_PREREGISTER_INIT(
  preregister_CRotateManipulatorTypeInfo_072343,
  preregister_CRotateManipulatorTypeInfo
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
  struct CRotateManipulatorLuaFuncDefBootstrap
  {
    CRotateManipulatorLuaFuncDefBootstrap()
    {
      (void)::moho::func_CreateRotator_LuaFuncDef();
    }
  };

  const CRotateManipulatorLuaFuncDefBootstrap gCRotateManipulatorLuaFuncDefBootstrap{};
} // namespace
