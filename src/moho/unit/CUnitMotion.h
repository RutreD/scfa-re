// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/PartSlab.h"
#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/EAirCombatState.h"
#include "moho/math/Vector3f.h"
#include "moho/misc/CEconomyEvent.h"
#include "moho/misc/WeakPtr.h"
#include "moho/render/camera/VTransform.h"
#include "moho/task/ETaskStatus.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/EUnitMotionEnums.h"
#include "moho/math/Box3.h"
#include "moho/math/Quaternion.h"

namespace scfa
{
  class SerConstructResult;
} // namespace scfa

namespace moho
{
  enum EEntityType : std::uint32_t;
  struct CPathPoint;
  class CAiTarget;
  class Entity;
  struct SEntAttachInfo;
  struct SPhysBody;
  enum ELayer : std::int32_t;
  class CMersenneTwister;
  class Unit;
  struct RUnitBlueprintPhysics;
  struct VAxes3;

  /**
   * One tick's air-steering control output - linear force and torque, both
   * in world space, ready for the physics-body integrator.
   */
  struct SControlOutput
  {
    moho::math::Vector3f force;
    moho::math::Vector3f torque;
  };

  /**
   * Steering-facing ABI surface used by CAiSteeringImpl.
   *
   * Exposes layout/entrypoints used by AI steering and motion paths.
   */
  class CUnitMotion
  {
  public:
    SCFA_PART_SLAB_ALLOCATED // Added in our engine implementation, sim_UnitParts
      static scfa::RType* sType;
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Draws where a hovering unit sways to next, in the horizontal plane: two numbers.
     */
    static void
    DrawWobbleTarget(CMersenneTwister& twister, const RUnitBlueprintPhysics& physics, moho::math::Vector3f& target);

    /**
     * Initializes default motion lanes, identity transforms, and raised-platform
     * weak-pointer runtime vector storage.
     */
    CUnitMotion();

    /**
     * Gameplay constructor used by `Unit`'s gameplay constructor for any blueprint with a real motion type: binds the
     * unit, seeds target position and facing from its spawn pose, sizes the physics body from the blueprint.
     */
    explicit CUnitMotion(Unit* unit);

    /**
     * Releases owned economy-request registration and raised-platform weak
     * pointer runtime storage.
     */
    ~CUnitMotion();

    /**
     * Allocates and construct-initializes one `CUnitMotion`, then publishes it
     * as an unowned construct result.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Loads serialized runtime motion state lanes for one `CUnitMotion`.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves serialized runtime motion state lanes for one `CUnitMotion`.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Stops active motion; optional hold-position pointer may be null.
     */
    void Stop(const moho::math::Vector3f* holdPosition);

    /**
     * Sets motion target position for common steering paths.
     */
    void SetTarget(const moho::math::Vector3f& target);

    /**
     * Normalizes one requested facing vector and stores it as formation-facing.
     */
    void SetFacing(const moho::math::Vector3f& facing);

    /**
     * Sets motion target with explicit steering vector and destination layer.
     */
    void SetTarget(const moho::math::Vector3f& target, const moho::math::Vector3f& steeringVector, ELayer layer);

    /**
     * Applies layer-transition side effects for sub<->water transitions, then
     * commits one new target layer lane.
     */
    void SetNewTargetLayer(ELayer newLayer);

    /**
     * Applies immediate transform warp to owning unit, retargets motion lanes
     * to the new position, and re-arms surface-collision processing for land.
     */
    void Warp(const VTransform& transform);

    /**
     * Projects requested recoil vector against current unit-facing vector and
     * accumulates damped recoil impulse into runtime motion state.
     */
    void AddRecoilImpulse(const moho::math::Vector3f& impulse);

    /**
     * Applies impulse against owner motion runtime; air units forward directly into body velocity, while non-air units
     * blend motion lanes and can force ballistic transition + pending transform update when requested.
     */
    void AddImpulse(const moho::math::Vector3f& impulse, bool transitionToBallistic);

    /**
     * Writes one immediate velocity + orientation payload into the owner's
     * physics-body runtime state.
     */
    void SetImmediateVelocity(const moho::math::Vector3f& velocity, const moho::math::Quaternionf& orientation);

    /**
     * Forces attached-motion state and canonical attached events
     * (`Horz=Stopped`, `Vert=Top`) and emits the corresponding script callbacks.
     */
    void NotifyAttached(const SEntAttachInfo& attachInfo);

    /**
     * Rebuilds post-detach target/motion state from detach-parent orientation,
     * then optionally forces air-layer + ballistic transition callbacks.
     */
    void NotifyDetached(Entity* detachedFromEntity, bool skipBallistic);

    /**
     * Returns true when motion reached the currently requested target cell.
     */
    [[nodiscard]]
    bool AtTarget() const;

    /**
     * Returns true when the owner unit's current layer is compatible with the
     * blueprint movement type.
     */
    [[nodiscard]] bool IsOnValidLayer() const;

    /**
     * Returns movement activity from air-body speed magnitude or spline
     * waypoint presence for non-air paths.
     */
    [[nodiscard]] bool IsMoving() const;

    /**
     * Copies current velocity into caller-provided output storage.
     */
    moho::math::Vector3f* GetVelocity(moho::math::Vector3f* outVelocity) const;

    /**
     * Snaps one transform onto sampled terrain/raised-platform points under
     * the unit footprint and tilts orientation to the computed surface normal.
     */
    [[nodiscard]] VTransform SnapToGround(const VTransform& sourceTransform);

    /**
     * Ticks refueling/fuel-drain state and handles staging-platform repair
     * request bookkeeping while in top/hover motion states.
     */
    void ProcessFuelLevels();

    /**
     * Per-tick motion driver called from `Unit::MotionTick`. Handles the being-built/submerged vertical-event special
     * case, refreshes surface collision/fuel/command-queue bookkeeping.
     */
    [[nodiscard]] ETaskStatus MotionTick();

    /**
     * Added in our engine implementation (sim_MotionLoadEarly): asks for every cache line of this object, so the
     * lines the motion step reads arrive while the unit's tick does its earlier parts. Changes nothing.
     */
    void LoadForStep() const noexcept
    {
      const char* const self = reinterpret_cast<const char*>(this);
      for (std::size_t offset = 0; offset < sizeof(CUnitMotion); offset += 64u) {
        __builtin_prefetch(self + offset);
      }
    }

  private:
    /**
     * Added in our engine implementation (sim_MotionSleep, 64-bit): what `MotionTick` writes for a ground or naval
     * unit at rest -- the preparation tick, the transform it hands `MoveTo` (the current one), and whether the dive
     * speed is cleared.
     */
    struct SStationaryStep
    {
      VTransform transform;
      std::int32_t preparationTick;
      bool clearDivingSpeed;
    };

    /**
     * Added in our engine implementation (sim_MotionSleep, 64-bit): reads every input `MotionTick` reads for a unit at
     * rest and returns 0 when the full step would only write what `out` holds (no callback, no layer, terrain, fuel,.
     */
    [[nodiscard]] int CheckStationaryStep(SStationaryStep& out) const;

    /**
     * Added in our engine implementation (sim_MotionSleep): makes the writes `CheckStationaryStep` found, in the
     * full step's order.
     */
    void ApplyStationaryStep(SStationaryStep& step);

    /**
     * Added in our engine implementation (sim_MotionSleepCheck): runs the full step and logs MOTIONSLEEP-CHECK
     * when it wrote anything the short step would not have.
     */
    [[nodiscard]] ETaskStatus MotionTickChecked(const SStationaryStep& predicted);

    /**
     * Updates recoil/roll damping lanes and returns one normalized roll-hack
     * tilt normal used by water-motion snapping.
     */
    [[nodiscard]] moho::math::Vector3f CalcRollHack();

    /**
     * Snaps one transform to terrain/water elevation rules and applies
     * roll-hack tilt while updating submerged-elevation carry state.
     */
    [[nodiscard]] VTransform SnapToWater(const VTransform& sourceTransform);

    /**
     * Samples map elevation at one target XY lane and stores terrain/water-clamped
     * target elevation.
     */
    void ReCalcCurTargetElevation(const moho::math::Vector3f& targetPosition);

    /**
     * Updates horizontal event lane, emits script callback, and refreshes intel
     * when entering stopped motion.
     */
    void SetMotionHorzEvent(EUnitMotionHorzEvent event);

    /**
     * Updates vertical event lane and emits vertical-motion script callback.
     */
    void SetMotionVertEvent(EUnitMotionVertEvent event);

    /**
     * Current binary build keeps this lane as a no-op.
     */
    void SetMotionTurnEvent(EUnitMotionTurnEvent event);

    /**
     * Updates motion-state lane and emits state-change script callback.
     */
    void SetMotionState(EUnitMotionState state);

    /**
     * Normalizes one pending transform quaternion, validates target lanes, and
     * commits the move request into owning `Entity` pending-transform state.
     */
    void MoveTo(VTransform& transform, float timeStep);

    /**
     * Computes desired vertical target offset from target entity/layer state,
     * local offset vector, and unit air-combat elevation rules.
     */
    [[nodiscard]] float
    CalcDesiredTargetElevation(const CAiTarget& target, const moho::math::Vector3f& offsetFromUnit) const;

    /**
     * Resolves current air-move elevation target from carrier state, absolute
     * height lane, and owner elevation attributes.
     */
    [[nodiscard]] float GetElevation() const;

    /**
     * Returns true when transport/hover constraints require this air unit to
     * stay hovering instead of committing to landing.
     */
    [[nodiscard]] bool ShouldHoverInsteadOfLand() const;

    /**
     * Interpolates transform position/orientation between stored layer-change
     * endpoints and advances transition progress tick state.
     */
    void TransitionBetweenLayers(VTransform& transform);

    /**
     * Re-evaluates which layer the unit belongs in now that it has moved, by comparing the terrain elevation under it
     * against the water surface, and moves it between Land, Seabed and Water accordingly.
     */
    void UpdateCurrentLayer();

    /**
     * Shared land/water move integrator lane; computes one movement step into
     * `transform` and reports integration output through `outMoveDistance`.
     */
    [[nodiscard]] bool CalcMoveCommon(VTransform& transform, float* outMoveDistance);

    /**
     * Runs one land move step through `CalcMoveCommon`, conditionally snaps to
     * terrain/raised-platform state, and updates common motion events.
     */
    void CalcMoveLand(VTransform& transform, float* outMoveDistance);

    /**
     * Runs one water move step through `CalcMoveCommon`, applies dive/surface
     * transitions and water snap, and updates common horizontal motion events.
     */
    void CalcMoveWater(VTransform& transform, float* outMoveDistance);

    /**
     * Runs one hover move step through `CalcMoveCommon`, then drives the two cosmetic lean lanes a hovering unit rides
     * on — an acceleration-driven body tilt and a wandering wobble whose target is re-rolled every fifth tick.
     */
    void CalcMoveHover(VTransform& transform, float* outMoveDistance);

    /**
     * Runs one ballistic (free-fall) motion step. Integrates gravity into the owner's velocity and predicts a new
     * position; if a stored angular impulse (`mTorque`) is non-zero.
     */
    void CalcMoveBallistic(VTransform& transform, float* outMoveDistance);

    /**
     * Updates horizontal motion-event state from move-success and speed/target
     * proximity heuristics.
     */
    void ProcessCommonMotionState(bool moveSucceeded);

    /**
     * Selects the nearest non-dead nearby unit that exposes raised platforms
     * in its blueprint physics and stores it as the active platform candidate.
     */
    void FindIntersectingRaisedPlatform();

    /**
     * Rebuilds the raised-platform candidate list and resolves surface collisions after the owner unit's last move:
     * clears the candidate lane, skips air/sub/dead/being-built/attached/flying/pushed units.
     */
    void ProcessSurfaceCollisionFromLastMove();

  public:
    /**
     * Added in our engine implementation (sim_MotionPrepass): the box and gather flags
     * `ProcessSurfaceCollisionFromLastMove` would query the grid with now, or false when it would not query.
     */
    [[nodiscard]] bool SurfaceCollisionQuery(moho::math::Box3f& box, EEntityType& gatherFlags) const;

  private:
    /**
     * Updates submerge/surface depth while moving up/down and commits layer +
     * vertical-event transitions when crossing the dive targets.
     */
    [[nodiscard]] bool HandleDivingAndSurfacing();

    /**
     * Computes hover up/forward control axes from velocity delta, gravity,
     * elevation ratio, and hover-bank blueprint lanes.
     */
    void CalcHoverOrientation(const SPhysBody& body, const moho::math::Vector3f& referenceVector, VAxes3& outAxes);

    /**
     * Picks (and, on a randomized timer, re-rolls) a circling radius/ elevation/direction around the unit's focus
     * (while building/repairing) or attack target (otherwise, using the target weapon's max radius).
     */
    void CalcCirclingOrientation(
      const SPhysBody& body,
      VAxes3& outAxes,
      moho::math::Vector3f& outDesiredVelocity,
      CAiTarget& target
    );

    /**
     * Selects an air-steering axis set for the current tick - winged flight, circling-around-focus-target, or plain
     * hover - based on unit/combat/ carrier state.
     */
    void ComputeAirControl(
      const SPhysBody& body,
      const moho::math::Vector3f& fallbackVector,
      const moho::math::Vector3f& controlVector,
      const moho::math::Vector3f& primaryVector,
      const moho::math::Vector3f& referenceVector,
      SControlOutput* out,
      CAiTarget& target
    );

    /**
     * Air-unit combat-state machine ("dogfighting" AI). Advances `mCombatState` (Combat / NormalTurn / CombatTurn /
     * break-off / return- to-map-center) from target distance/heading/layer/mobility evidence.
     */
    void ComputeAirCombatTactics(
      const moho::math::Vector3f& currentHeading,
      const CAiTarget& target,
      moho::math::Vector3f& outDesiredVelocity
    );

    /**
     * Per-tick air-motion update. Computes the desired steering direction and top speed toward `mTargetPosition`, runs
     * the (rare) land/water/ hover transition search.
     */
    void CalcMoveAir(VTransform& outTransform, float* outMoveDistance);

  public:
    Unit* mUnit;
    CPathPoint* mNextWaypoint;
    CPathPoint* mFollowingWaypoint;
    float mFuelUseTime;
    bool mStopRequested;
    /**
     * Added in our engine implementation (sim_MotionSleep): whether the attacker has a weapon slaved to the
     * body: 0 not known yet, 1 none, 2 one or more.
     */
    mutable std::uint8_t mSlavedWeaponHint;
    moho::math::Vector3f mTargetPosition;
    moho::math::Vector3f mFormationVec;
    moho::math::Vector3f mPos;
    moho::math::Vector3f mVelocity;
    /**
     * The velocity change this tick; the hover lean low-passes it.
     */
    moho::math::Vector3f mAcceleration;
    float mCurElevation;
    float mTargetElevation;
    float mNewElevation;
    float mSubElevation;
    float mDivingSpeed;
    float mHeight;
    /**
     * Low-passed roll from diving or surfacing, added to the terrain normal.
     */
    moho::math::Vector3f mDiveRoll;
    ELayer mLayer;
    EUnitMotionState mMotionState;
    EUnitMotionHorzEvent mHorzEvent;
    EUnitMotionVertEvent mVertEvent;
    EUnitMotionTurnEvent mTurnEvent;
    EUnitMotionCarrierEvent mCarrierEvent;
    bool mAlwaysUseTopSpeed;
    bool mIsBeingPushed;
    bool mInStateTransition;
    bool mCirclingDirFlipped;
    bool mProcessSurfaceCollision;
    /**
     * Turning toward a slaved weapon\'s target that left its arc (with hysteresis).
     */
    bool mTurningToSlavedTarget;
    float mCirclingElevationOffset;
    float mCirclingRadiusRatio;
    float mRandomElevation;
    EAirCombatState mCombatState;
    std::uint32_t mCombatStateTimeoutTick;
    std::int32_t mSustainedTurnTicks;
    std::int32_t mPreparationTick;
    /**
     * Saved and loaded with the object, zeroed on stop; nothing reads it.
     */
    std::int32_t mUnusedSaveWord;
    moho::math::Vector3f mPreviousVelocity;
    /**
     * Body tilt applied on top of the terrain normal: a low-passed lean from
     * acceleration plus weapon recoil roll.
     */
    moho::math::Vector3f mBodyTiltOffset;
    moho::math::Vector3f mRecoilImpulse;
    /**
     * Hover wobble, a critically-damped chase of a periodically re-rolled
     * random target; the offset is added to the terrain normal like the tilt.
     */
    moho::math::Vector3f mWobbleOffset;
    moho::math::Vector3f mWobbleVelocity;
    moho::math::Vector3f mWobbleTarget;
    /**
     * The force/torque pair this beat produced, written together by
     * `ComputeAirControl` as `out->force`/`out->torque`'s unrotated siblings.
     */
    moho::math::Vector3f mForce;
    /**
     * Careful: the frame depends on which path last wrote it.
     *   - `ComputeAirControl` stores the **body-local, pre-inertia-scaled**
     *     torque (`torqueXRaw/Y/Z`), i.e. the term before the
     *     `/ mInvInertiaTensor` and the `MultQuadVec` by `mOrientation` that
     *     produce the `out->torque` actually applied. `CThrustManipulator`
     *     reads lane `.y` off this -- the yaw torque -- to swing its nozzle
     *     bone into the turn.
     * - The two tumble seeds (and the dead/ballistic branch of `CalcMoveAir`)
     *   instead store a **world-space** angular impulse: a random per-axis
     *   value scaled by inertia and then rotated by `mOrientation`.
     * Nothing reconciles the two, but nothing has to: both seeds run exactly
     * on entry to the ballistic state, so the only reader that treats it as
     * world-space -- `CalcMoveBallistic`'s `IntegrateFreefallStep` -- always
     * sees a value one of them just wrote.
     */
    moho::math::Vector3f mTorque;
    WeakPtr<Unit> mRaisedPlatformUnit;
    /**
     * Elapsed ticks of the in-progress layer transition; TransitionBetweenLayers
     * divides it by Physics.LayerTransitionDuration for the blend factor,
     * steps it once per tick, and clears it when the transition completes.
     */
    float mLayerTransitionTicks;
    VTransform mLastTrans;
    VTransform mCurTrans;
    union
    {
      scfa::Rect2i mReservation;
      struct
      {
        std::int32_t mReservationMinX;
        std::int32_t mReservationMinZ;
        std::int32_t mReservationMaxX;
        std::int32_t mReservationMaxZ;
      };
    };
    bool mHasDoneCallback;
    CEconRequest* mEconomyRequest;
    SEconValue mRepairConsumption;
    scfa::core::FastVectorN<WeakPtr<Entity>, 10> mRaisedPlatformCandidates;
#if SCFA_ARCH_64BIT
    std::uint32_t mPrepassSlot =
      0xFFFFFFFFu; // Added in our engine implementation, sim_MotionPrepass: this unit's slot in the prepass
#endif
  };

  // The raised-platform candidate lane.
} // namespace moho
