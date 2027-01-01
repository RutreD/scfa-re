// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/animation/IAniManipulator.h"
#include "moho/misc/WeakPtr.h"
#include "moho/math/Vector3.h"
#include "moho/lua/CScrLuaObjectFactory.h"

namespace moho
{
  class CAniPoseBone;
  class Sim;
  class Unit;

  /**
   * builder-arm manipulator runtime state.
   *
   * Ownership evidence:
   */
  class CBuilderArmManipulator : public IAniManipulator
  {
  public:
    static scfa::RType* sType;

    /**
     * Initializes one builder-arm manipulator lane with default heading/pitch
     * tracking parameters and cleared weak-target state.
     */
    CBuilderArmManipulator();

    /**
     * Builds one builder-arm aim manipulator bound to `{unit, sim}`: constructs the `IAniManipulator` base on the
     * unit's actor, head-inserts the weak goal-unit link, seeds arc/tracking defaults.
     */
    CBuilderArmManipulator(Unit* unit, Sim* sim, std::uint32_t boneA, std::int32_t boneB, std::int32_t boneMuzzle);

    /**
     * Tears down builder-arm specific weak-target state, then runs
     * `IAniManipulator` base destruction.
     */
    ~CBuilderArmManipulator() override;

    /**
     * Updates heading/pitch arc-center, half-arc, and max-slew lanes from
     * one Lua-facing aiming-arc payload (radians).
     */
    void SetAimingArc(
      float minHeading,
      float maxHeading,
      float headingMaxSlew,
      float minPitch,
      float maxPitch,
      float pitchMaxSlew
    );

    /**
     * Advances builder-arm tracking from builder aim target, updates on-target
     * state in `IAiBuilder`, and toggles task-event signaled state.
     */
    bool ManipulatorUpdate() override;

    /**
     * Added in our engine implementation (sim_ParallelPose): whether this tick's update of `owner`'s builder arm can
     * run in a pose job on a sim worker -- no aim target and no OnStartBuilderTracking / OnStopBuilderTracking call.
     */
    [[nodiscard]] bool IsPoseJobQuiet(const Unit& owner) const;

    /**
     * Added in our engine implementation (sim_PoseQueueKept): IsPoseJobQuiet says yes at every step until the actor is
     * woken or the builder has a target.
     */
    [[nodiscard]] bool IsPoseJobAtRest(const Unit& owner) const;

    /**
     * Added in our engine implementation (sim_ParallelPoseBuilderArm): whether the update of `owner`'s builder arm
     * towards an aim target can run in a pose job: the script function it may call would do nothing, so none is called.
     */
    [[nodiscard]] bool IsPoseJobSilent(const Unit& owner) const;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): `mPoseWriteKind` codes of this type: which
     * watch bones the update turns (heading bone first, then pitch bone).
     */
    static constexpr std::uint8_t kPoseWriteNone = 0u;
    static constexpr std::uint8_t kPoseWriteHeading = 1u;
    static constexpr std::uint8_t kPoseWritePitch = 2u;
    static constexpr std::uint8_t kPoseWriteHeadingPitch = 3u;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): what this tick's update would write into the pose (a
     * code above, or `kPoseWriteUnknown` with an aim target).
     */
    [[nodiscard]] std::uint8_t EvaluatePoseStep(bool& outSteady) const;

    /**
     * Added in our engine implementation (sim_PoseKindFast): `EvaluatePoseStep`'s result without its steady test
     * (no tracking step).
     */
    [[nodiscard]] std::uint8_t PoseWriteKind() const;

    /**
     * Loads serialized `CBuilderArmManipulator` member lanes from archive state: the `IAniManipulator` base, the goal
     * weak-pointer lane, and every builder-arm tracking parameter.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves serialized `CBuilderArmManipulator` member lanes into archive state: the `IAniManipulator` base, the goal
     * weak-pointer lane, and every builder-arm tracking parameter.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  private:
    /**
     * The angle one tracking step stores and the tracking-state bits it returns.
     */
    struct STrackAxisStep
    {
      float mNext;
      std::uint8_t mResult;
    };

    /**
     * Engine refactor: `UpdateTrackingAxis` without its store of the angle.
     */
    [[nodiscard]] STrackAxisStep NextTrackingAxisStep(
      const moho::math::Vector3f& targetDirection,
      const CAniPoseBone* watchBone,
      float angleCenter,
      float angleHalfArc,
      float maxSlew,
      std::uint8_t trackingModeFlags
    ) const;

    /**
     * Updates one heading/pitch tracking lane against one watched bone and
     * returns tracking-state bits (`outside-tolerance`, `heading-moving`).
     */
    std::uint8_t UpdateTrackingAxis(
      const moho::math::Vector3f& targetDirection,
      CAniPoseBone* watchBone,
      float angleCenter,
      float angleHalfArc,
      float maxSlew,
      std::uint8_t trackingModeFlags
    );

    /**
     * Runs heading/pitch track steps, rotates watched bones, triggers
     * builder-tracking script callbacks, and returns on-target state.
     */
    bool
    TrackAimDirection(const moho::math::Vector3f& targetDirection, std::uint8_t trackingModeFlags, bool reducedSlew);

    /**
     * Builds normalized direction from configured reference bone position to
     * builder aim target.
     */
    moho::math::Vector3f*
    ComputeDirectionToReferenceBone(moho::math::Vector3f* outDirection, const moho::math::Vector3f& targetPoint) const;

  public:
    WeakPtr<Unit> mGoalUnit;
    /**
     * The pair the `CBuilderArmManipulatorGetHeadingPitch` / `SetHeadingPitch`
     * Lua binders read and write.
     */
    float mHeading;
    float mPitch;
    std::int32_t mReferenceBoneIdx;
    bool mTrackingScriptActive;
    float mHeadingCenter;
    float mHeadingHalfArc;
    float mHeadingMaxSlew;
    float mPitchCenter;
    float mPitchHalfArc;
    float mPitchMaxSlew;
    bool mOnTarget;
  };

  /**
   * Metatable factory for `CBuilderArmManipulator`. Declared beside the type so every
   * translation unit naming `CScrLuaMetatableFactory<CBuilderArmManipulator>` uses this
   * specialization rather than instantiating the primary template.
   */
  template <>
  class CScrLuaMetatableFactory<CBuilderArmManipulator> final : public CScrLuaObjectFactory
  {
  public:
    static CScrLuaMetatableFactory& Instance();

  protected:
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    CScrLuaMetatableFactory();
    static CScrLuaMetatableFactory sInstance;
  };
} // namespace moho
