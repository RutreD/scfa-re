// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitFireAtTask.h"

#include <cmath>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiSiloBuildImpl.h"
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/ai/IAiSiloBuild.h"
#include "moho/math/Vector3f.h"
#include "moho/path/SNavGoal.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/SFootprint.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"
#include "moho/sim/SimSharedField.h"

namespace
{
  [[nodiscard]] moho::ETaskState NextTaskState(
    const moho::ETaskState state
  ) noexcept
  {
    return static_cast<moho::ETaskState>(static_cast<std::int32_t>(state) + 1);
  }

  [[nodiscard]] bool MatchesManualFireProfile(
    const moho::RUnitBlueprintWeapon* const weaponBlueprint,
    const std::int32_t isNuclearMode
  )
  {
    if (weaponBlueprint == nullptr) {
      return false;
    }

    if (weaponBlueprint->ManualFire == 0u || weaponBlueprint->OverChargeWeapon != 0u) {
      return false;
    }

    const bool isNukeWeapon = weaponBlueprint->NukeWeapon != 0u;
    if (isNuclearMode == 1) {
      return isNukeWeapon;
    }

    if (isNuclearMode == 0) {
      return !isNukeWeapon;
    }

    return false;
  }

} // namespace

namespace moho
{
  scfa::RType* CUnitFireAtTask::sType = nullptr;

  /**
   * `CUnitFireAtTaskTypeInfo::NewRef` and its `CtrRef` sibling: dispatch lane and target cleared, target point -1, not
   * mobile, weapon and nuclear flag cleared.
   */
  CUnitFireAtTask::CUnitFireAtTask()
  {
    mDispatch = nullptr;
    mTarget.targetType = static_cast<EAiTargetType>(0);
    mTarget.targetEntity = WeakPtr<Entity>{};
    mTarget.targetPoint = -1;
    mTarget.targetIsMobile = false;
    mWeapon = nullptr;
    mIsNuclear = 0;
  }

  /**
   * Clears the owner-unit busy bit, unlinks the embedded target weak node,
   * and then falls through to inherited command-task teardown.
   */
  CUnitFireAtTask::~CUnitFireAtTask()
  {
    if (mUnit != nullptr) {
      SIM_SharedWrite(
        mUnit->mUnitVarDat.mUnitStates,
        mUnit->mUnitVarDat.mUnitStates & ~(1ull << static_cast<std::uint32_t>(UNITSTATE_Busy))
      );
    }

    mTarget.targetEntity.UnlinkFromOwnerChain();
  }

  /**
   * Allocates one fire-at task object and forwards constructor arguments into
   * in-place task construction.
   */
  CUnitFireAtTask* CUnitFireAtTask::Create(
    IAiCommandDispatchImpl* const dispatchTask,
    CAiTarget* const target,
    const std::int32_t isNuclear
  )
  {
    void* const storage = ::operator new(sizeof(CUnitFireAtTask));

    return new (storage) CUnitFireAtTask(static_cast<CCommandTask*>(dispatchTask), target, isNuclear);
  }

  /**
   * Initializes one fire-at task from dispatch context and picks the first
   * matching manual-fire weapon lane for the requested nuke/non-nuke mode.
   */
  CUnitFireAtTask::CUnitFireAtTask(
    CCommandTask* const dispatchTask,
    CAiTarget* const target,
    const std::int32_t isNuclear
  )
    : CCommandTask(dispatchTask)
    , mDispatch(static_cast<IAiCommandDispatchImpl*>(dispatchTask))
    , mTarget()
    , mWeapon(nullptr)
    , mIsNuclear(isNuclear)
  {
    if (target != nullptr) {
      mTarget = *target;
    }

    Unit* const unit = mUnit;
    CAiAttackerImpl* const attacker = (unit != nullptr) ? unit->AiAttacker : nullptr;
    if (attacker == nullptr) {
      return;
    }

    const int weaponCount = attacker->GetWeaponCount();
    for (int weaponIndex = 0; weaponIndex < weaponCount; ++weaponIndex) {
      UnitWeapon* const weapon = attacker->GetWeapon(weaponIndex);
      if (weapon == nullptr) {
        continue;
      }

      if (!MatchesManualFireProfile(weapon->mWeaponBlueprint, mIsNuclear)) {
        continue;
      }

      mWeapon = weapon;
      break;
    }
  }

  /**
   * Drives one manual-fire order: closes to (or backs off to) the chosen weapon's firing band, waits for the silo to
   * hold a round, fires once, and ends when the unit stops being busy.
   */
  int CUnitFireAtTask::Execute()
  {
    UnitWeapon* const weapon = mWeapon;
    if (!weapon || weapon->mEnabled == 0u) {
      // No usable weapon was matched at construction: report the order as
      // rejected rather than sitting on it.
      *mDispatchResult = static_cast<EAiResult>(3);
      return -1;
    }

    Unit* const unit = mUnit;
    IAiNavigator* const navigator = unit->AiNavigator;

    // A negative per-instance radius means "inherit the blueprint's".
    float minRadius = weapon->mAttributes.mMinRadius;
    if (minRadius < 0.0f) {
      minRadius = weapon->mAttributes.mBlueprint->MinRadius;
    }
    float maxRadius = weapon->mAttributes.mMaxRadius;
    if (maxRadius < 0.0f) {
      maxRadius = weapon->mAttributes.mBlueprint->MaxRadius;
    }

    // Range is measured on the ground plane only; height difference does not
    // count against a weapon's firing band.
    const moho::math::Vector3f targetPos = mTarget.GetTargetPosGun(false);
    const moho::math::Vector3f unitPos = unit->GetPosition();
    const float groundDistance = std::sqrt(
      ((unitPos.x - targetPos.x) * (unitPos.x - targetPos.x)) + ((unitPos.z - targetPos.z) * (unitPos.z - targetPos.z))
    );

    switch (mTaskState) {
    case TASKSTATE_Preparing: {
      if (minRadius > groundDistance) {
        // Too close to fire. Immobile units simply cannot comply.
        if (!unit->IsMobile() || !navigator) {
          return -1;
        }

        if (navigator->GetStatus() == AINAVSTATUS_Idle) {
          // Back off along the target-to-unit direction to 110% of the
          // minimum range, so arriving inside the band again is unlikely.
          const moho::math::Vector3f gunPos = mTarget.GetTargetPosGun(false);
          const moho::math::Vector3f here = unit->GetPosition();
          moho::math::Vector3f backOff{here.x - gunPos.x, here.y - gunPos.y, here.z - gunPos.z};
          (void)VecSetLength(&backOff, minRadius * 1.1f);

          const moho::math::Vector3f anchor = mTarget.GetTargetPosGun(false);
          moho::math::Vector3f destination{anchor.x + backOff.x, anchor.y + backOff.y, anchor.z + backOff.z};

          scfa::Rect2f skirt{};
          (void)unit->PrepareMove(0, &destination, &skirt, unit->ArmyRef->UseWholeMap());
          navigator->SetGoal(SNavGoal{unit->GetFootprint().ToCellPos(destination)});
        }
        return 1;
      }

      // `comiss` + `jbe`: an unordered compare takes the branch too, so a NaN distance (a target at NaN, 26935320 at
      // beat 13621) counts as in the band, and an immobile launcher keeps the order instead of ending it.
      if (!(groundDistance > maxRadius)) {
        // In the band: stop moving and make sure a round is loaded.
        if (unit->IsMobile() && navigator) {
          navigator->AbortMove();
        }

        if (!mWeapon->CheckSilo()) {
          CAiSiloBuildImpl* const silo = unit->AiSiloBuild;
          if (!silo) {
            return -1;
          }

          const auto siloType = static_cast<ESiloType>(mIsNuclear);
          if (!silo->SiloIsBusy(siloType)) {
            if (!silo->SiloIsFull(siloType)) {
              // Nothing loaded and nothing building: queue a round, and give
              // up if the silo will not take the order.
              if (!unit->AiSiloBuild->SiloAddBuild(siloType)) {
                return -1;
              }
            } else {
              // Full but CheckSilo said no: fall through to firing.
              mTaskState = TASKSTATE_Starting;
              return 0;
            }
          }

          mTaskState = NextTaskState(mTaskState);
          return 1;
        }

        mTaskState = TASKSTATE_Starting;
        return 0;
      }

      // Out of range: close on the target.
      if (!unit->IsMobile() || !navigator) {
        return -1;
      }

      if (navigator->GetStatus() == AINAVSTATUS_Idle) {
        moho::math::Vector3f destination = mTarget.GetTargetPosGun(false);
        scfa::Rect2f skirt{};
        (void)unit->PrepareMove(0, &destination, &skirt, unit->ArmyRef->UseWholeMap());
        navigator->SetGoal(SNavGoal{unit->GetFootprint().ToCellPos(destination)});
      }
      return 1;
    }

    case TASKSTATE_Waiting:
      // Waiting on the silo to finish building the round.
      if (mWeapon->CheckSilo()) {
        mTaskState = NextTaskState(mTaskState);
      }
      return 10;

    case TASKSTATE_Starting:
      // Fire once, as soon as the unit is free.
      if (!unit->IsUnitState(UNITSTATE_Busy)) {
        // Added in our engine implementation: the scripts of a shot can end the order and delete this task; the shot
        // they announce is still fired.
        const bool* const destroyed = mDestroyFlag;
        UnitWeapon* const weapon = mWeapon;
        CAiTarget target = mTarget;
        if (mIsNuclear == 1) {
          (void)unit->RunScript("OnNukeLaunched");
        }
        weapon->SetTarget(&target);
        weapon->Fire();
        if (!IsTaskDestroyed(destroyed)) {
          mTaskState = NextTaskState(mTaskState);
        }
      }
      return 3;

    case TASKSTATE_Processing:
      // The shot marks the unit busy; that transition ends the firing step.
      if (unit->IsUnitState(UNITSTATE_Busy)) {
        mTaskState = NextTaskState(mTaskState);
      }
      return 3;

    case TASKSTATE_Complete:
      return unit->IsUnitState(UNITSTATE_Busy) ? 3 : -1;

    default:
      scfa::HandleAssertFailure("invariant broken: Reached the supposably unreachable.", 910, __FILE__);
      return -1;
    }
  }

  /**
   * Loads fire-at-task state from an archive in binary lane order: 1. base `CCommandTask` subobject (by reflected
   * type). 2. `mDispatch`, read as a tracked `CCommandTask*` pointer 3.
   */
  void CUnitFireAtTask::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), ownerRef);

    CCommandTask* dispatchAsCommandTask = nullptr;
    archive->ReadPointer(&dispatchAsCommandTask, &ownerRef);
    mDispatch = static_cast<IAiCommandDispatchImpl*>(dispatchAsCommandTask);

    archive->Read(scfa::RTypeOf<moho::CAiTarget>(), &mTarget, ownerRef);
    archive->ReadPointer(&mWeapon, &ownerRef);
    archive->Read(scfa::RTypeOf<moho::ESiloType>(), &mIsNuclear, ownerRef);
  }

  /**
   * Writes fire-at-task state to an archive in the same binary lane order as `MemberDeserialize`: base `CCommandTask`
   * subobject, `mDispatch` (as an unowned tracked `CCommandTask*` pointer), `mTarget` (by reflected type).
   */
  void CUnitFireAtTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), ownerRef);

    scfa::RRef dispatchRef{};
    (void)scfa::RRef_CCommandTask(&dispatchRef, static_cast<CCommandTask*>(mDispatch));
    scfa::WriteRawPointer(archive, dispatchRef, scfa::TrackedPointerState::Unowned, ownerRef);

    archive->Write(scfa::RTypeOf<moho::CAiTarget>(), &mTarget, ownerRef);

    archive->WritePointer<moho::UnitWeapon>(mWeapon, scfa::TrackedPointerState::Unowned, ownerRef);

    archive->Write(scfa::RTypeOf<moho::ESiloType>(), &mIsNuclear, ownerRef);
  }

  namespace
  {
    // -- MSVC's own compiler-generated dynamic initializer for this global
    CUnitFireAtTaskSerializer gCUnitFireAtTaskSerializer;

    struct CUnitFireAtTaskSerializerBootstrap
    {
      CUnitFireAtTaskSerializerBootstrap()
      {
        register_CUnitFireAtTaskSerializer();
      }
    };

    CUnitFireAtTaskSerializerBootstrap gCUnitFireAtTaskSerializerBootstrap;
  } // namespace

  /**
   * Forces this translation unit's global `CUnitFireAtTaskSerializer` instance to link into the reflection bootstrap
   * sequence.
   */
  void register_CUnitFireAtTaskSerializer()
  {
    (void)gCUnitFireAtTaskSerializer;
  }
} // namespace moho

namespace scfa
{

} // namespace scfa
