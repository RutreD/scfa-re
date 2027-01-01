// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CAcquireTargetTask.h"

#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/utils/Global.h"
#include "legacy/math/X87Math.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/entity/Entity.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/Sim.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/command/SSTITarget.h"
#include "moho/task/ETaskStatus.h"
#include "moho/unit/core/EFireStateTypeInfo.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/core/reflection/Reflection.h"

using namespace moho;

namespace
{

  template <class T>
  [[nodiscard]] scfa::RRef MakeTrackedRef(
    T* object
  )
  {
    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = scfa::RTypeOf<T>();
    if (!object) {
      return out;
    }

    scfa::RType* dynamicType = out.mType;
    try {
      dynamicType = scfa::LookupRType(typeid(*object));
    } catch (...) {
      dynamicType = out.mType;
    }

    int32_t baseOffset = 0;
    const bool isDerived = dynamicType->IsDerivedFrom(out.mType, &baseOffset);
    SCFA_ASSERT(isDerived);
    if (!isDerived) {
      out.mObj = object;
      out.mType = dynamicType;
      return out;
    }

    out.mObj = scfa::CompleteObject(object, baseOffset);
    out.mType = dynamicType;
    return out;
  }

  template <class T>
  [[nodiscard]] T* ReadTrackedPointer(
    scfa::ReadArchive* archive,
    const scfa::RRef& ownerRef
  )
  {
    const scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;

    const scfa::RType* const expectedType = scfa::RTypeOf<T>();
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, expectedType);
    if (upcast.mObj) {
      return static_cast<T*>(upcast.mObj);
    }

    const char* const expectedName = expectedType ? expectedType->GetName() : "null";
    const char* const actualName = source.GetTypeName();
    const fa::string errorMessage = scfa::STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expectedName ? expectedName : "null",
      actualName ? actualName : "null"
    );
    throw scfa::SerializationError(errorMessage.c_str());
  }

  template <class T>
  void WriteTrackedPointer(
    scfa::WriteArchive* archive,
    T* pointer,
    const scfa::TrackedPointerState state,
    const scfa::RRef& ownerRef
  )
  {
    const scfa::RRef pointerRef = MakeTrackedRef(pointer);
    scfa::WriteRawPointer(archive, pointerRef, state, ownerRef);
  }

  constexpr std::int32_t kAcquireTargetRetargetCooldownTicks = 30;
  constexpr std::int32_t kAcquireTargetRetargetReprobeThresholdPrimary = 5;
  constexpr std::int32_t kAcquireTargetRetargetReprobeThresholdSecondary = 10;
  constexpr std::int32_t kAcquireTargetBlacklistTicks = 10;

  [[nodiscard]] bool PositionUnchanged(
    const moho::math::Vector3f& lhs,
    const moho::math::Vector3f& rhs
  ) noexcept
  {
    return std::memcmp(&lhs, &rhs, sizeof(moho::math::Vector3f)) == 0;
  }

  /**
   * Refreshes this entity's entry in the weapon's blacklist, appending one if it is not already listed. The scan
   * strides `mBlacklist` by 12 bytes and recovers each stored entity from its weak-ref owner slot.
   */
  void AddWeaponBlacklistEntry(
    UnitWeapon& weapon,
    Entity* const entity,
    const std::int32_t value
  )
  {
    if (entity == nullptr) {
      return;
    }

    for (SBlackListInfo& entry : weapon.mBlacklist) {
      if (entry.mEntity.GetObjectPtr() == entity) {
        entry.mValue = value;
        return;
      }
    }

    SBlackListInfo entry{};
    entry.mEntity.ResetFromObject(entity);
    entry.mValue = value;
    weapon.mBlacklist.push_back(entry);
  }

  void ResetWeaponTargetAfterRetargetProbe(
    UnitWeapon& weapon
  )
  {
    CAiTarget clearedTarget{};
    clearedTarget.targetType = EAiTargetType::AITARGET_Entity;
    clearedTarget.targetEntity.ClearLinkState();
    clearedTarget.targetPoint = -1;
    clearedTarget.targetIsMobile = false;
    clearedTarget.PickTargetPoint();

    // UnitWeapon::SetTarget, which also runs the target scripts, the shooter
    // sets, the target-blip lane, the re-aim and the fire-task restage.
    weapon.SetTarget(&clearedTarget);
  }

  /**
   * Decides whether the acquire-target task should treat the current desired `target` as exempt (drop it) this tick.
   * Returns true when either: 1. The unit is attacking, has a guard position (its own guarded-unit 2.
   */
  [[nodiscard]] bool CheckTargetGuardExempt(
    const CAiTarget& target,
    CAcquireTargetTask& task
  )
  {
    Unit* const unit = task.mUnit;
    if (!unit->IsUnitState(EUnitState::UNITSTATE_Attacking)) {
      return false;
    }

    // Guard position: the guarded unit's live position when guarding a unit,
    // otherwise this unit's stored guard point.
    moho::math::Vector3f guardPosition = unit->GuardedPos;
    if (Unit* const guardedUnit = unit->GetGuardedUnit(); guardedUnit != nullptr) {
      guardPosition = guardedUnit->GetPosition();
    }

    // moho::math::Vector3f::Compare returns true when the vectors differ, so this is a
    // "guard position is set (non-zero)" test.
    if (const moho::math::Vector3f zero = moho::math::Vector3f::Zero(); guardPosition != zero) {
      const RUnitBlueprintAI& ai = unit->GetBlueprint()->AI;
      const moho::math::Vector3f& unitPosition = unit->GetPosition();
      const float deltaX = unitPosition.x - guardPosition.x;
      const float deltaY = unitPosition.y - guardPosition.y;
      const float deltaZ = unitPosition.z - guardPosition.z;
      const float distance = std::sqrt((deltaZ * deltaZ) + (deltaY * deltaY) + (deltaX * deltaX));
      if (distance > ai.GuardReturnRadius) {
        return true;
      }
    }

    // Recon-fake exemption: immobile unit targeting an entity that the owning
    // army sees as a fake recon blip.
    Entity* const targetEntity = target.targetEntity.GetObjectPtr();
    if (targetEntity != nullptr && !unit->IsMobile()) {
      if (ReconBlip* const blip = targetEntity->IsReconBlip(); blip != nullptr) {
        const std::int32_t armyIndex = unit->ArmyRef->mConstDat.mArmyIndex;
        if ((blip->mReconDat[static_cast<std::size_t>(armyIndex)].mReconFlags & 0x1Fu) == 0u) {
          return true;
        }
      }
    }

    return false;
  }
} // namespace

namespace moho
{
  /**
   * Both listener subobjects' `sType` lanes and their weak-link-clearing
   * constructors are `ManyToOneListener<TEvent>`'s own, in
   * moho/misc/ManyToOneBroadcaster.h, rather than two copies here.
   */
  scfa::RType* CAcquireTargetTask::sType = nullptr;
  scfa::RType* CAcquireTargetTask::sPointerType = nullptr;

  /**
   * Lazily resolves and caches reflected RTTI for `CAcquireTargetTask*`.
   */
  scfa::RType* CAcquireTargetTask::GetPointerType()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(CAcquireTargetTask));
    }

    scfa::RType* cached = sPointerType;
    if (!cached) {
      cached = scfa::preregister_CAcquireTargetTaskPointerTypeStartup();
      if (!cached) {
        cached = scfa::LookupRType(typeid(CAcquireTargetTask*));
      }
      sPointerType = cached;
    }

    return cached;
  }

  /**
   * Initializes the task, both listener lanes, and the weapon/attacker state
   * tracked by the acquire-target scheduler.
   */
  CAcquireTargetTask::CAcquireTargetTask(
    UnitWeapon* const weapon,
    CAiAttackerImpl* const attacker
  )
    : CTask(nullptr, false)
    , mWeapon(weapon)
    , mAttacker(attacker)
    , mUnit(weapon ? weapon->mUnit : nullptr)
    , mTargetCooldown(0)
    , mUpdateAttackerState(0u)
  {
    // Both listener bases arrive with an empty weak-link chain already:
    // `ManyToOneListener<TEvent>`'s constructor clears `weakLinkHead_`, and MSVC
    // emits those two base constructions ahead of this body. The two
    // `static_cast<...>(*this).weakLinkHead_ = 0u` lines that used to stand here
    // restated that glue as source.
  }

  /**
   * Nothing of its own. The bases run in reverse: the instance counter, the two
   * listeners' `WeakObject` drains, then `~CTask`.
   */
  CAcquireTargetTask::~CAcquireTargetTask() = default;

  /**
   * One acquire-target scheduler tick. Computes the reschedule interval, then — unless the unit is mid-unpack-move —
   * resolves the weapon's target for this tick: honours manual fire and primary-weapon target sharing.
   */
  int CAcquireTargetTask::Execute()
  {
    RUnitBlueprintWeapon* const weaponBlueprint = mWeapon->mWeaponBlueprint;

    // Reschedule interval: ceil(TargetCheckInterval * 10) clamped to at least 1,
    // then +1 (the ">= 2 => wait N-1 beats" band). This is the default return.
    const float intervalTicksFloat = weaponBlueprint->TargetCheckInterval * 10.0f;
    int intervalTicks = fa::CeilToIntX87(intervalTicksFloat);
    if (intervalTicks < 1) {
      intervalTicks = 1;
    }
    const int waitStatus = intervalTicks + 1;

    // Selected-unit set used by the auto-issue attack command below.
    EntitySetTemplate<Unit> selectedUnits{};
    (void)selectedUnits.Add(mUnit);

    // Mid-unpack move short-circuit: units that must unpack before firing simply
    // wait while moving / (un)loading transport.
    const bool needsUnpack = mUnit->GetBlueprint()->AI.NeedUnpack != 0u;
    if (
      needsUnpack &&
      (mUnit->IsUnitState(UNITSTATE_Moving) || mUnit->IsUnitState(UNITSTATE_TransportLoading) ||
       mUnit->IsUnitState(UNITSTATE_WaitingForTransport))
    ) {
      return waitStatus;
    }

    UnitWeapon* const weapon = mWeapon;
    if (weapon->mWeaponBlueprint != nullptr && weapon->mWeaponBlueprint->ManualFire != 0u) {
      return TASKSTATUS_Done;
    }

    // Clear the target blacklist whenever the unit has moved this tick.
    if (mUnit->mVarDat.mCurTransform.pos_ != mUnit->mVarDat.mLastTransform.pos_) {
      WeaponResetBlacklist(*weapon);
    }

    if (mUnit->IsBeingBuilt() || mWeapon->mEnabled == 0u) {
      return waitStatus;
    }

    // Stop-on-primary-weapon-busy: if a different primary weapon already has an
    // attackable target, drop this weapon's target and wait.
    if (weaponBlueprint->StopOnPrimaryWeaponBusy != 0u) {
      if (UnitWeapon* const primaryWeapon = mAttacker->GetPrimaryWeapon(); primaryWeapon != nullptr) {
        if (
          mWeapon != primaryWeapon && primaryWeapon->mTarget.HasTarget() &&
          UnitWeapon::CanAttackTarget(&primaryWeapon->mTarget, primaryWeapon)
        ) {
          CAiTarget clearedTarget{};
          clearedTarget.targetPoint = -1;
          mWeapon->SetTarget(&clearedTarget);
          return waitStatus;
        }
      }
    }

    // Prefer-primary-weapon-target: adopt the primary weapon's target when this
    // weapon has a firing solution for it.
    if (weaponBlueprint->PrefersPrimaryWeaponTarget != 0u) {
      if (UnitWeapon* const primaryWeapon = mAttacker->GetPrimaryWeapon(); primaryWeapon != nullptr) {
        if (
          mWeapon != primaryWeapon && primaryWeapon->mTarget.HasTarget() &&
          UnitWeapon::CanAttackTarget(&primaryWeapon->mTarget, mWeapon)
        ) {
          const moho::math::Vector3f targetPositionGun = primaryWeapon->mTarget.GetTargetPosGun(false);
          float distanceSq = 0.0f;
          if (mWeapon->TargetSolutionStatusGun(&targetPositionGun, &distanceSq) == ESolutionStatus::TRS_Available) {
            mWeapon->SetTarget(&primaryWeapon->mTarget);
            return waitStatus;
          }
        }
      }
    }

    // Evaluate the attacker's desired target and record the resulting state.
    CAiTarget* const desiredTarget = mAttacker->GetDesiredTarget();
    const bool desiredHasNoTarget = desiredTarget->NoTarget();
    UnitWeapon* const desiredTargetWeapon = mAttacker->GetTargetWeapon(desiredTarget);

    // Whether this weapon "owns" the desired target (drives whether SetState runs).
    bool ownsDesiredTarget;
    if (desiredTarget->HasTarget() && desiredTargetWeapon != nullptr) {
      ownsDesiredTarget = (mWeapon == desiredTargetWeapon);
    } else {
      ownsDesiredTarget = (mWeapon == mAttacker->GetPrimaryWeapon());
    }
    mUpdateAttackerState = ownsDesiredTarget ? 1u : 0u;

    const ESolutionStatus desiredTooClose = mWeapon->TargetIsTooClose(desiredTarget);

    CAiAttackerImpl::State reportedState;
    if (!desiredTarget->HasTarget() || desiredHasNoTarget) {
      reportedState = CAiAttackerImpl::State::AAS_NoTarget;
    } else if (CheckTargetGuardExempt(*desiredTarget, *this) || mAttacker->IsTargetExempt(desiredTarget->GetEntity())) {
      reportedState = CAiAttackerImpl::State::AAS_TargetExempt;
    } else if (mTargetCooldown != 0 || mWeapon->mAimReachable == 0u) {
      reportedState = CAiAttackerImpl::State::AAS_6;
    } else if (
      desiredTooClose != ESolutionStatus::TRS_Available || UnitWeapon::CanAttackTarget(desiredTarget, mWeapon)
    ) {
      const bool canFly = mUnit->GetBlueprint()->Air.CanFly != 0u;
      if (canFly || desiredTooClose == ESolutionStatus::TRS_Available) {
        if (
          desiredTarget->targetType == EAiTargetType::AITARGET_Ground &&
          mWeapon->mShotsAtTarget >= mWeapon->mWeaponBlueprint->AttackGroundTries &&
          mUnit->CommandQueue->GetNextCommand() != nullptr
        ) {
          reportedState = CAiAttackerImpl::State::AAS_OverShotCount;
        } else if (UnitWeapon::CanAttackTarget(desiredTarget, mWeapon)) {
          reportedState = CAiAttackerImpl::State::AAS_CanTarget;
          mWeapon->SetTarget(desiredTarget);
        } else {
          reportedState = CAiAttackerImpl::State::AAS_CannotTarget;
        }
      } else {
        reportedState = (desiredTooClose != ESolutionStatus::TRS_InsideMinRange) ? CAiAttackerImpl::State::AAS_2
                                                                                 : CAiAttackerImpl::State::AAS_7;
      }
    } else {
      reportedState = CAiAttackerImpl::State::AAS_CannotAttack;
    }

    if (mUpdateAttackerState != 0u) {
      mAttacker->SetState(reportedState);
    }
    if (mTargetCooldown > 0) {
      --mTargetCooldown;
    }

    // Auto-initiate / can-target / mid-unpack-attacking short-circuit: wait.
    CAiTarget* const weaponTarget = &mWeapon->mTarget;
    if (
      mUnit->IsUnitState(UNITSTATE_Attacking) &&
      ((mWeapon->mWeaponBlueprint->AutoInitiateAttackCommand != 0u && !CheckAutoInitiate()) ||
       mUnit->GetBlueprint()->AI.NeedUnpack != 0u || reportedState == CAiAttackerImpl::State::AAS_CanTarget)
    ) {
      return TASKSTATUS_Wait;
    }

    // Keep the current weapon target if it is still attackable and in range.
    if (
      mWeapon->mWeaponBlueprint->AlwaysRecheckTarget == 0u &&
      mWeapon->TargetIsTooClose(weaponTarget) == ESolutionStatus::TRS_Available
    ) {
      if (UnitWeapon::CanAttackTarget(weaponTarget, mWeapon) && weaponTarget->HasTarget()) {
        Entity* const weaponTargetEntity = weaponTarget->GetEntity();
        // Changed in our engine implementation: an idle unit whose weapon already has a target still gets its order.
        if (
          !mAttacker->IsTargetExempt(weaponTargetEntity) &&
          !(SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes) && CheckAutoInitiate())
        ) {
          return waitStatus;
        }
      }
    }

    // Hold-fire clears the weapon target and waits.
    if (mUnit->mUnitVarDat.mFireState == FIRESTATE_HoldFire) {
      if (mWeapon != nullptr) {
        CAiTarget clearedTarget{};
        clearedTarget.targetPoint = -1;
        mWeapon->SetTarget(&clearedTarget);
        return waitStatus;
      }
    }

    // Warn on a zero-radius weapon.
    {
      const float instanceMaxRadius = mWeapon->mAttributes.mMaxRadius;
      const float effectiveMaxRadius =
        (instanceMaxRadius < 0.0f) ? mWeapon->mAttributes.mBlueprint->MaxRadius : instanceMaxRadius;
      if (effectiveMaxRadius <= 0.0f) {
        scfa::Warnf(
          "%s's weapon %s has max range: 0.",
          mUnit->GetBlueprint()->mBlueprintId.c_str(),
          mWeapon->mWeaponBlueprint->Label.c_str()
        );
      }
    }

    if (weaponBlueprint->TargetType == ERuleBPUnitWeaponTargetType::RULEWTT_Projectile) {
      // Projectile-tracking weapon: intercept the closest incoming projectile.
      if (Entity* const trackedProjectile = mAttacker->TrackToTarget(mWeapon); trackedProjectile != nullptr) {
        CAiTarget projectileTarget{};
        projectileTarget.UpdateTarget(trackedProjectile);
        mWeapon->SetTarget(&projectileTarget);
        return waitStatus;
      }
      if (!desiredTarget->HasTarget()) {
        CAiTarget clearedTarget{};
        clearedTarget.targetPoint = -1;
        mWeapon->SetTarget(&clearedTarget);
        return waitStatus;
      }
      return waitStatus;
    }

    // Normal weapon: search for the best enemy blip within effective range.
    const float instanceMaxRadius = mWeapon->mAttributes.mMaxRadius;
    const float floorRadius =
      (instanceMaxRadius < 0.0f) ? mWeapon->mAttributes.mBlueprint->MaxRadius : instanceMaxRadius;
    const float scaledRadius =
      (instanceMaxRadius < 0.0f) ? mWeapon->mAttributes.mBlueprint->MaxRadius : instanceMaxRadius;
    float searchRadius = weaponBlueprint->TrackingRadius * scaledRadius;
    if (!(searchRadius > floorRadius)) {
      searchRadius = floorRadius;
    }
    const bool use3DDistance = weaponBlueprint->Turreted != 0u || weaponBlueprint->SlavedToBody != 0u;

    if (
      Entity* const attachedTarget = ResolveAttachedParentDesiredTarget(mAttacker, mWeapon); attachedTarget != nullptr
    ) {
      CAiTarget attachedAiTarget{};
      attachedAiTarget.UpdateTarget(attachedTarget);
      mWeapon->SetTarget(&attachedAiTarget);
      return waitStatus;
    }

    // The reschedule value (waitStatus == intervalTicks + 1) doubles as the
    // blip staleness bound: a value of 1 would use the raw cached list, but it
    // is always at least 2.
    scfa::core::FastVectorN<WeakPtr<Entity>, 20>* blipsInRange;
    if (waitStatus == 1) {
      blipsInRange = &mUnit->mBlipsInRange;
    } else {
      blipsInRange = &mUnit->GetBlipsInRange(static_cast<unsigned int>(waitStatus - 1));
    }

    Entity* const bestEnemy = mAttacker->FindBestEnemy(mWeapon, blipsInRange, searchRadius, use3DDistance);
    if (bestEnemy == nullptr) {
      if (desiredTarget->HasTarget() && UnitWeapon::CanAttackTarget(desiredTarget, mWeapon)) {
        mWeapon->SetTarget(desiredTarget);
        return waitStatus;
      }
      CAiTarget clearedTarget{};
      clearedTarget.targetPoint = -1;
      mWeapon->SetTarget(&clearedTarget);
      return waitStatus;
    }

    if (!CheckAutoInitiate()) {
      CAiTarget bestEnemyTarget{};
      bestEnemyTarget.UpdateTarget(bestEnemy);
      mWeapon->SetTarget(&bestEnemyTarget);
      return waitStatus;
    }

    // Auto-initiate an attack command on the best enemy.
    {
      CAiTarget bestEnemyTarget{};
      bestEnemyTarget.UpdateTarget(bestEnemy);
      mWeapon->SetTarget(&bestEnemyTarget);
    }

    const EntId bestEnemyId = bestEnemy->id_;
    SSTICommandIssueData attackCommand(EUnitCommandType::UNITCOMMAND_Attack);
    attackCommand.mTarget.mType = EAiTargetType::AITARGET_Entity;
    attackCommand.mTarget.mEnt = static_cast<std::uint32_t>(bestEnemyId);
    attackCommand.mTarget.mPos.x = 0.0f;
    attackCommand.mTarget.mPos.y = 0.0f;
    attackCommand.mTarget.mPos.z = 0.0f;
    (void)IssueCommandToSelectedUnits(mUnit->SimulationRef, selectedUnits, attackCommand, true);

    return waitStatus;
  }

  /**
   * Copies one linked target payload into `outTarget` and relinks its weak
   * entity reference at the source owner-chain head.
   */
  CAiTarget* CAcquireTargetTask::CopyLinkedTargetFromPointer(
    CAiTarget* const outTarget,
    const CAiTarget* const sourceTarget
  )
  {
    SCFA_ASSERT(outTarget != nullptr);
    SCFA_ASSERT(sourceTarget != nullptr);
    if (outTarget == nullptr || sourceTarget == nullptr) {
      return outTarget;
    }

    outTarget->targetType = sourceTarget->targetType;
    // Both callers pass a freshly constructed, unlinked target, so constructing
    // the weak pointer over it is that exact step.
    ::new (&outTarget->targetEntity) WeakPtr<Entity>(sourceTarget->targetEntity);

    outTarget->position = sourceTarget->position;
    outTarget->targetPoint = sourceTarget->targetPoint;
    outTarget->targetIsMobile = sourceTarget->targetIsMobile;
    return outTarget;
  }

  /**
   * Resolves one desired target from the attacker's attached parent unit and
   * returns that entity when attack/range checks pass.
   */
  Entity* CAcquireTargetTask::ResolveAttachedParentDesiredTarget(
    CAiAttackerImpl* const attacker,
    UnitWeapon* const weapon
  )
  {
    if (attacker == nullptr || weapon == nullptr) {
      return nullptr;
    }

    Unit* const attackerUnit = attacker->GetUnit();
    if (attackerUnit == nullptr) {
      return nullptr;
    }

    Entity* const attachedEntity = attackerUnit->mAttachInfo.GetAttachTargetEntity();
    Unit* const attachedParentUnit = (attachedEntity != nullptr) ? attachedEntity->IsUnit() : nullptr;
    if (attachedParentUnit == nullptr || attachedParentUnit->AiAttacker == nullptr) {
      return nullptr;
    }

    CAiTarget* const parentDesiredTarget = attachedParentUnit->AiAttacker->GetDesiredTarget();
    if (parentDesiredTarget == nullptr) {
      return nullptr;
    }

    CAiTarget desiredTarget{};
    CopyLinkedTargetFromPointer(&desiredTarget, parentDesiredTarget);
    if (desiredTarget.GetEntity() == nullptr) {
      return nullptr;
    }
    if (!attacker->CanAttackTarget(&desiredTarget)) {
      return nullptr;
    }
    if (weapon->TargetIsTooClose(&desiredTarget) != ESolutionStatus::TRS_Available) {
      return nullptr;
    }

    return desiredTarget.GetEntity();
  }

  int CAcquireTargetTask::OnEvent(
    const EProjectileImpactEvent event
  )
  {
    if (mWeapon == nullptr || mWeapon->mWeaponBlueprint == nullptr) {
      return event;
    }
    if (mWeapon->mWeaponBlueprint->ReTargetOnMiss == 0u) {
      return event;
    }

    if (event == ProjectileImpactEvent_Other) {
      HandleRetargetProbeOnListenerTick();
      return event;
    }

    if (event == ProjectileImpactEvent_HitTarget || event == ProjectileImpactEvent_SelfOrProjectile) {
      mTargetCooldown = 0;
      mWeapon->mRetargetProbeCount = 0;
    }

    return event;
  }

  int CAcquireTargetTask::OnEvent(
    const ECollisionBeamEvent event
  )
  {
    if (mWeapon == nullptr || mWeapon->mWeaponBlueprint == nullptr) {
      return event;
    }
    if (mWeapon->mWeaponBlueprint->ReTargetOnMiss == 0u) {
      return event;
    }

    if (event == CollisionBeamEvent_MissTarget) {
      HandleRetargetProbeOnListenerTick();
      return event;
    }

    if (event == CollisionBeamEvent_HitTarget || event == CollisionBeamEvent_Irrelavent) {
      mTargetCooldown = 0;
      mWeapon->mRetargetProbeCount = 0;
    }

    return event;
  }

  /**
   * Probes desired/current entity targets for repeated stationary-aim cases, then either repicks aim-spot, applies
   * cooldown tagging, or blacklists and clears the stuck target lane.
   */
  void CAcquireTargetTask::HandleRetargetProbeOnListenerTick()
  {
    SCFA_ASSERT(mWeapon != nullptr);
    SCFA_ASSERT(mAttacker != nullptr);
    SCFA_ASSERT(mUnit != nullptr);
    if (mWeapon == nullptr || mAttacker == nullptr || mUnit == nullptr) {
      return;
    }

    CAiTarget* const desiredTarget = mAttacker->GetDesiredTarget();
    CAiTarget* const currentWeaponTarget = &mWeapon->mTarget;

    if (mWeapon->mWeaponIndex == 0 && desiredTarget != nullptr) {
      Entity* const desiredEntity = desiredTarget->GetEntity();
      if (
        desiredEntity != nullptr && mUnit->IsMobile() &&
        PositionUnchanged(mUnit->mVarDat.mCurTransform.pos_, mUnit->mVarDat.mLastTransform.pos_) &&
        desiredEntity->mVarDat.mLayerMask != LAYER_Air &&
        PositionUnchanged(desiredEntity->mVarDat.mCurTransform.pos_, desiredEntity->mVarDat.mLastTransform.pos_)
      ) {
        ++mWeapon->mRetargetProbeCount;
        if (mWeapon->mRetargetProbeCount > kAcquireTargetRetargetReprobeThresholdPrimary) {
          mTargetCooldown = kAcquireTargetRetargetCooldownTicks;
          return;
        }

        mWeapon->PickNewTargetAimSpot();
        return;
      }
    }

    Entity* const currentTargetEntity = currentWeaponTarget->GetEntity();
    if (
      currentTargetEntity != nullptr &&
      PositionUnchanged(mUnit->mVarDat.mCurTransform.pos_, mUnit->mVarDat.mLastTransform.pos_) &&
      currentTargetEntity->mVarDat.mLayerMask != LAYER_Air &&
      PositionUnchanged(
        currentTargetEntity->mVarDat.mCurTransform.pos_, currentTargetEntity->mVarDat.mLastTransform.pos_
      )
    ) {
      ++mWeapon->mRetargetProbeCount;
      if (mWeapon->mRetargetProbeCount > kAcquireTargetRetargetReprobeThresholdSecondary) {
        AddWeaponBlacklistEntry(*mWeapon, currentTargetEntity, kAcquireTargetBlacklistTicks);
        ResetWeaponTargetAfterRetargetProbe(*mWeapon);
        return;
      }

      mWeapon->PickNewTargetAimSpot();
    }
  }

  void CAcquireTargetTask::MemberDeserialize(
    scfa::ReadArchive* const archive,
    const int /*version*/,
    const scfa::RRef& ownerRef
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    scfa::RType* const baseTaskType = scfa::CachedLookup<CTask>(CTask::sType);
    archive->Read(baseTaskType, this, ownerRef);

    mWeapon = ReadTrackedPointer<UnitWeapon>(archive, ownerRef);
    mAttacker = ReadTrackedPointer<CAiAttackerImpl>(archive, ownerRef);
    mUnit = ReadTrackedPointer<Unit>(archive, ownerRef);
    archive->ReadInt(&mTargetCooldown);

    bool updateAttackerState = (mUpdateAttackerState != 0u);
    archive->ReadBool(&updateAttackerState);
    mUpdateAttackerState = updateAttackerState ? 1u : 0u;
  }

  void CAcquireTargetTask::MemberSerialize(
    scfa::WriteArchive* const archive,
    const int /*version*/,
    const scfa::RRef& ownerRef
  ) const
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    scfa::RType* const baseTaskType = scfa::CachedLookup<CTask>(CTask::sType);
    archive->Write(baseTaskType, this, ownerRef);

    WriteTrackedPointer(archive, mWeapon, scfa::TrackedPointerState::Unowned, ownerRef);
    WriteTrackedPointer(archive, mAttacker, scfa::TrackedPointerState::Unowned, ownerRef);
    WriteTrackedPointer(archive, mUnit, scfa::TrackedPointerState::Unowned, ownerRef);

    archive->WriteInt(mTargetCooldown);
    archive->WriteBool(mUpdateAttackerState != 0u);
  }

  /**
   * Returns true when auto-initiate should repick targeting because the queue head is missing or the final attack
   * command resolves to a dead/queued focus entity.
   */
  bool CAcquireTargetTask::CheckAutoInitiate() const
  {
    if (mWeapon == nullptr || mWeapon->mWeaponBlueprint == nullptr || mUnit == nullptr) {
      return false;
    }

    if (mWeapon->mWeaponBlueprint->AutoInitiateAttackCommand == 0u) {
      return false;
    }

    CUnitCommandQueue* const commandQueue = mUnit->CommandQueue;
    CUnitCommand* const currentCommand = commandQueue ? commandQueue->GetCurrentCommand() : nullptr;
    CUnitCommand* const nextCommand = commandQueue ? commandQueue->GetNextCommand() : nullptr;

    if (currentCommand == nullptr) {
      return true;
    }

    if (nextCommand == nullptr) {
      const EUnitCommandType commandType = currentCommand->mVarDat.mCmdType;
      if (
        commandType == EUnitCommandType::UNITCOMMAND_Attack || commandType == EUnitCommandType::UNITCOMMAND_FormAttack
      ) {
        CAiTarget commandTarget{};
        CopyLinkedTargetFromPointer(&commandTarget, &currentCommand->mTarget);
        Entity* const focusEntity = commandTarget.targetEntity.GetObjectPtr();
        if (
          commandTarget.targetType == EAiTargetType::AITARGET_Entity &&
          (focusEntity == nullptr || focusEntity->mVarDat.mIsDead != 0u || focusEntity->DestroyQueuedFlag != 0u)
        ) {
          return true;
        }
      }
    }

    return false;
  }
} // namespace moho

namespace moho
{
  struct CAcquireTargetTaskSerializer : scfa::SerSaveLoadHelper<CAcquireTargetTask>
  {};
} // namespace moho

namespace
{
  moho::CAcquireTargetTaskSerializer gCAcquireTargetTaskSerializer;
} // namespace
