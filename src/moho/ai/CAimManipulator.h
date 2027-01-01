// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "legacy/containers/String.h"
#include "moho/animation/IAniManipulator.h"
#include "moho/lua/CScrLuaBinderFwd.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/WeakPtr.h"
#include "moho/math/Quaternion.h"
#include "moho/math/Vector3.h"

namespace LuaPlus
{
  class LuaObject;
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class CAiTarget;
  class CAniPoseBone;
  class CScrLuaInitForm;
  class Sim;
  class Unit;
  class UnitWeapon;
  struct RProjectileBlueprintPhysics;
  struct RUnitBlueprintWeapon;

  /**
   * Global debug toggle for ballistic aim diagnostics.
   */
  extern bool dbg_Ballistics;

  struct CAimFiringArc
  {
    float mMinHeading;
    float mMaxHeading;
    float mHeadingMaxSlew;
    float mMinPitch;
    float mMaxPitch;
    float mPitchMaxSlew;
  };

  /**
   * The `pi/180` constant, which every degree-taking aim path in this
   * subsystem multiplies by (...).
   */
  inline constexpr float kAimDegreesToRadians = 0.017453292f;

  /**
   * Real inheritance from `IAniManipulator` (which itself derives from
   * `CScriptEvent` -> `CScriptObject`) - this class was previously as a "thin
   * view" that placement-new'd a standalone `IAniManipulator` into its own
   * storage and then overwrote the vtable pointer that ctor had just set with
   * the address of a bare static byte, faking a vtable. That made every
   * `typeid`/RTTI operation on a live `CAimManipulator*` (reached via
   * `IAniManipulator:SetPrecedence` and friends, which resolve `self` through
   * `SCR_FromLua_IAniManipulator` -> `scfa::REF_UpcastPtr` -> real C++ RTTI)
   * read through that fake one-byte "vtable", crashing. Same root cause and fix
   * shape as `CameraImpl`'s `RCamCamera`/`CScriptEvent` conversion (commit
   * 34dfd4af).
   */
  class CAimManipulator : public IAniManipulator
  {
  public:
    static scfa::RType* sType;

    /**
     * Initializes weak owner links, label/runtime defaults, tracking state,
     * and identity quaternions for both watched aim bones.
     */
    CAimManipulator();

    /**
     * Builds one aim manipulator bound to `{weapon, sim}`: constructs the `IAniManipulator` base on the weapon owner's
     * actor, head-inserts intrusive weak links to the owning unit and weapon.
     */
    CAimManipulator(
      UnitWeapon* weapon,
      Sim* sim,
      const char* label,
      std::uint32_t boneA,
      std::int32_t boneB,
      std::int32_t boneMuzzle
    );

    /**
     * Returns cached reflection type for `CAimManipulator`, resolving it from
     * RTTI on first use.
     */
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Returns cached reflection type for this object view.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Builds one reflected object reference for this manipulator instance.
     */
    [[nodiscard]] scfa::RRef GetDerivedObjectRef() override;

    /**
     * Clears weak owner links and label storage before running
     * `IAniManipulator` base teardown.
     */
    virtual ~CAimManipulator();

    /**
     * Runs `CAimManipulator` teardown and frees object storage when
     * `deleteFlags & 1` is set.
     */
    virtual void operator_delete(std::int32_t deleteFlags);

    /**
     * Runs one aim-manipulator update tick: validates owner/weapon state, resolves target aim direction, updates
     * tracking state.
     */
    bool ManipulatorUpdate() override;

    /**
     * Loads serialized `CAimManipulator` member lanes from archive state.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves serialized `CAimManipulator` member lanes into archive state.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Stores centered heading/pitch arc lanes and corresponding half-range
     * extents for runtime aiming.
     */
    void SetFiringArc(CAimFiringArc arc);

    // -----------------------------------------------------------------------
    // The seven script-facing properties.
    //
    // That is what an inline accessor looks like after the optimiser has had
    // it, so an inline accessor is what it was.
    //
    // The kept copies use a non-standard register contract (float in XMM0, SSE
    // in a translation unit that is otherwise x87), which is how whole-program
    // optimisation spells a body it believes it owns completely. It is also why
    // these must not be read as free functions taking a pointer -- there is no
    // calling convention under which they are.
    // -----------------------------------------------------------------------

    /**
     * Reads the current heading in radians. Inlined into
     * `cfunc_CAimManipulatorGetHeadingPitchL`.
     */
    [[nodiscard]] float GetHeading() const noexcept
    {
      return mHeading;
    }

    /**
     * Reads the current pitch in radians. Inlined into
     * `cfunc_CAimManipulatorGetHeadingPitchL`.
     */
    [[nodiscard]] float GetPitch() const noexcept
    {
      return mPitch;
    }

    /**
     * Writes both aim angles in radians. Inlined into
     * `cfunc_CAimManipulatorSetHeadingPitchL`.
     */
    void SetHeadingPitch(
      const float heading,
      const float pitch
    ) noexcept
    {
      mHeading = heading;
      mPitch = pitch;
    }

    /**
     * Stores the heading offset.
     */
    void SetAimHeadingOffset(
      const float degrees
    ) noexcept
    {
      mHeadingOffset = degrees * kAimDegreesToRadians;
    }

    /**
     * Reports whether the last tracking step ended inside firing tolerance.
     * Inlined into `cfunc_CAimManipulatorOnTargetL`.
     */
    [[nodiscard]] bool OnTarget() const noexcept
    {
      return mOnTarget;
    }

    /**
     * Sets how many ticks the manipulator holds its pose before resetting. Inlined into
     * `cfunc_CAimManipulatorSetResetPoseTimeL`, which scales the Lua seconds argument by 10 first.
     */
    void SetResetPoseTime(
      const std::int32_t ticks
    ) noexcept
    {
      mResetPoseTime = ticks;
    }

    /**
     * Enables or disables aiming and drops the on-target latch in the same step -- a disabled manipulator must not
     * report a firing solution.
     */
    void SetEnabled(
      const bool enabled
    ) noexcept
    {
      mEnabled = enabled;
      mOnTarget = false;
    }

    /**
     * Added in our engine implementation (sim_ParallelPose): whether this tick's update of `owner`'s aim can run in a
     * pose job on a sim worker -- no live target and no OnStartTracking / OnStopTracking call.
     */
    [[nodiscard]] bool IsPoseJobQuiet(const Unit& owner, bool& outTargetSet) const;

    /**
     * Added in our engine implementation (sim_PoseQueueKept): IsPoseJobQuiet says yes, without a target, at every step
     * until the actor is woken: no target, nothing to count down, heading where it stays.
     */
    [[nodiscard]] bool IsPoseJobAtRest(const Unit& owner) const;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): `mPoseWriteKind`
     * codes of this type.
     */
    static constexpr std::uint8_t kPoseWriteNone = 0u;
    static constexpr std::uint8_t kPoseWriteHeadingPitch = 1u;
    static constexpr std::uint8_t kPoseWritePitchHeading = 2u;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): what this tick's update would write into the pose (a
     * code above, or `kPoseWriteUnknown`).
     */
    [[nodiscard]] std::uint8_t EvaluatePoseStep(bool& outSteady) const;

    /**
     * Added in our engine implementation (sim_PoseKindFast): `EvaluatePoseStep`'s result without its steady test
     * (no tracking step).
     */
    [[nodiscard]] std::uint8_t PoseWriteKind() const;

  private:
    /**
     * The angle `CheckTracking` computes: the wanted angle, the slew-limited step, and the angle it stores.
     */
    struct STrackedAngle
    {
      float mDesired;
      float mStep;
      float mNext;
    };

    /**
     * Engine refactor: the arithmetic of `CheckTracking` without its store
     * (see the definition).
     */
    [[nodiscard]] STrackedAngle ComputeTrackedAngle(
      const moho::math::Vector3f& targetDirection,
      const CAniPoseBone* watchBone,
      float minAngleCenter,
      float maxAngleHalfRange,
      float maxAngleSlew,
      std::uint8_t trackingModeFlags
    ) const;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): see the
     * definitions.
     */
    [[nodiscard]] bool RotationsMatchAngles() const;
    [[nodiscard]] bool
    TrackWouldHold(const moho::math::Vector3f& targetDirection, std::uint8_t trackingModeFlags, bool& outShared) const;

    /**
     * Computes one normalized aiming direction from muzzle transform and AI
     * target state, including lead/ballistic prediction paths.
     */
    [[nodiscard]] moho::math::Vector3f* Aim(moho::math::Vector3f* outDirection, CAiTarget* target);

    /**
     * Updates heading/pitch tracking lanes for one target direction and sends
     * start/stop tracking script callbacks based on aim state transitions.
     */
    [[nodiscard]] bool Track(const moho::math::Vector3f& targetDirection, std::uint8_t trackingModeFlags);

    /**
     * Computes one heading/pitch tracking step against one watched pose bone,
     * clamps slew/arc lanes, and returns tracking-state bit flags.
     */
    [[nodiscard]] std::uint8_t CheckTracking(
      const moho::math::Vector3f& targetDirection,
      CAniPoseBone* watchBone,
      float minAngleCenter,
      float maxAngleHalfRange,
      float maxAngleSlew,
      float tolerance,
      std::uint8_t trackingModeFlags
    );

    /**
     * That label is somebody's annotation, not a symbol. This image is a release build with no function symbols at all.
     */
    void RotateHeadingBone(bool recomputeFromAngle);

    /**
     * Turns watched bone 1 -- the barrel -- to the tracked pitch, by rotating it about the X axis:
     * `{w = cos(-pitch/2), x = sin(-pitch/2), y = 0, z = 0}`, stored in `mPitchRot`.
     */
    void RotatePitchBone(bool recomputeFromAngle);

  public:
    // -----------------------------------------------------------------------
    // `CAimManipulatorTypeInfo::NewRef` calls `operator new(110h)` and then
    // `CAimManipulator::CAimManipulator()`, but this class declared no data
    // members at all, so it inherited only `IAniManipulator`'s 0x80 -- and the
    // constructor, the destructor and every accessor reach these fields through
    // `CAimManipulator`, which describes exactly this run. Every one of those
    // writes landed past the end of the heap block, 0x90 bytes of it, once per
    // manipulator: one is created for every turreted unit in the session.
    // -----------------------------------------------------------------------
    WeakPtr<Unit> mUnit{};
    WeakPtr<UnitWeapon> mWeapon{};
    fa::string mLabel{};
    RUnitBlueprintWeapon* mUnitWepBlueprint = nullptr;
    bool mEnabled = false;
    float mHeading = 0.0f;
    float mPitch = 0.0f;
    std::int32_t mMuzzleBone = 0;
    bool mIsTracking = false;
    float mMinHeading = 0.0f;
    float mMaxHeading = 0.0f;
    float mHeadingMaxSlew = 0.0f;
    float mMinPitch = 0.0f;
    float mMaxPitch = 0.0f;
    float mPitchMaxSlew = 0.0f;
    bool mOnTarget = false;
    /**
     * A steep watch-bone orientation: with both watch bones equal, Track pitches before heading.
     */
    bool mSteepWatchBone = false;
    std::int32_t mResetPoseTime = 0;
    std::int32_t mResetTime = 0;
    moho::math::Quaternionf mHeadingRot{};
    moho::math::Quaternionf mPitchRot{};
    float mHeadingOffset = 0.0f;
    RProjectileBlueprint* mProjBlueprint = nullptr;
    // The two bone rotations, cached so a tick that does not recompute them
    // can re-apply the last one. `mHeadingRot` turns watched bone 0 about Y,
    // `mPitchRot` turns watched bone 1 about X; both are seeded to identity by
    // each constructor.
  };

  template <>
  class CScrLuaMetatableFactory<CAimManipulator> final : public CScrLuaObjectFactory
  {
  public:
    static CScrLuaMetatableFactory& Instance();

  protected:
    /**
     * Creates the `CAimManipulator` Lua metatable through
     * `SCR_CreateSimpleMetatable`.
     */
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    CScrLuaMetatableFactory();
    static CScrLuaMetatableFactory sInstance;
  };

  using CAimManipulatorSetFiringArc_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAimManipulatorSetResetPoseTime_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAimManipulatorOnTarget_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAimManipulatorSetEnabled_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAimManipulatorGetHeadingPitch_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAimManipulatorSetHeadingPitch_LuaFuncDef = ::moho::CScrLuaBinder;

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAimManipulatorSetFiringArcL`.
   */
  int cfunc_CAimManipulatorSetFiringArc(lua_State* luaContext);

  /**
   * Publishes the `CAimManipulator:SetFiringArc(...)` Lua binder.
   */
  CScrLuaInitForm* func_CAimManipulatorSetFiringArc_LuaFuncDef();

  /**
   * Reads six angle/slew values from Lua, converts to radians/runtime units,
   * and applies them through `CAimManipulator::SetFiringArc`.
   */
  int cfunc_CAimManipulatorSetFiringArcL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAimManipulatorSetResetPoseTimeL`.
   */
  int cfunc_CAimManipulatorSetResetPoseTime(lua_State* luaContext);

  /**
   * Publishes the `CAimManipulator:SetResetPoseTime(resetTime)` Lua binder.
   */
  CScrLuaInitForm* func_CAimManipulatorSetResetPoseTime_LuaFuncDef();

  /**
   * Resolves one `CAimManipulator*` and stores reset-pose time in simulation
   * ticks (`seconds * 10`).
   */
  int cfunc_CAimManipulatorSetResetPoseTimeL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAimManipulatorOnTargetL`.
   */
  int cfunc_CAimManipulatorOnTarget(lua_State* luaContext);

  /**
   * Publishes the `CAimManipulator:OnTarget()` Lua binder.
   */
  CScrLuaInitForm* func_CAimManipulatorOnTarget_LuaFuncDef();

  /**
   * Resolves one `CAimManipulator*` and returns its on-target flag to Lua.
   */
  int cfunc_CAimManipulatorOnTargetL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAimManipulatorSetEnabledL`.
   */
  int cfunc_CAimManipulatorSetEnabled(lua_State* luaContext);

  /**
   * Publishes the `CAimManipulator:SetEnabled(flag)` Lua binder.
   */
  CScrLuaInitForm* func_CAimManipulatorSetEnabled_LuaFuncDef();

  /**
   * Resolves one `CAimManipulator*`, writes enabled state, and clears the
   * on-target latch.
   */
  int cfunc_CAimManipulatorSetEnabledL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAimManipulatorGetHeadingPitchL`.
   */
  int cfunc_CAimManipulatorGetHeadingPitch(lua_State* luaContext);

  /**
   * Publishes the `CAimManipulator:GetHeadingPitch()` Lua binder.
   */
  CScrLuaInitForm* func_CAimManipulatorGetHeadingPitch_LuaFuncDef();

  /**
   * Resolves one `CAimManipulator*` and pushes heading/pitch to Lua.
   */
  int cfunc_CAimManipulatorGetHeadingPitchL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAimManipulatorSetHeadingPitchL`.
   */
  int cfunc_CAimManipulatorSetHeadingPitch(lua_State* luaContext);

  /**
   * Publishes the `CAimManipulator:SetHeadingPitch(heading, pitch)` Lua binder.
   */
  CScrLuaInitForm* func_CAimManipulatorSetHeadingPitch_LuaFuncDef();

  /**
   * Validates Lua args `(self, heading, pitch)`, resolves one
   * `CAimManipulator*`, and writes heading/pitch lanes.
   */
  int cfunc_CAimManipulatorSetHeadingPitchL(LuaPlus::LuaState* state);

  using CAimManipulatorSetAimHeadingOffset_LuaFuncDef = ::moho::CScrLuaBinder;

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAimManipulatorSetAimHeadingOffsetL`.
   */
  int cfunc_CAimManipulatorSetAimHeadingOffset(lua_State* luaContext);

  /**
   * Publishes the `CAimManipulator:SetAimHeadingOffset(offset)` Lua binder.
   */
  CScrLuaInitForm* func_CAimManipulatorSetAimHeadingOffset_LuaFuncDef();

  /**
   * Resolves one `CAimManipulator*` and stores heading-offset radians.
   */
  int cfunc_CAimManipulatorSetAimHeadingOffsetL(LuaPlus::LuaState* state);

} // namespace moho

namespace scfa
{
} // namespace scfa
