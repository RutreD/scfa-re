// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitUnloadUnits.h"

#include <utility>
#include <algorithm>
#include <cstdint>
#include <limits>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/ai/IAiTransport.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityDb.h"
#include "moho/math/Vector3f.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/Sim.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "moho/sim/SimSharedField.h"

namespace moho
{
  [[nodiscard]]
  bool
  PrepareMove(int moveFlags, Unit* unit, moho::math::Vector3f* inOutPos, scfa::Rect2f* outSkirtRect, bool useWholeMap);
} // namespace moho

namespace
{
  constexpr std::uint64_t kUnitStateMaskTransportUnloading = (1ull << moho::UNITSTATE_TransportUnloading);
  constexpr std::uintptr_t kEntitySetInvalidEntry = 0x8u;
  constexpr std::int16_t kInvalidCellPosComponent = static_cast<std::int16_t>(0x8000);
  constexpr std::uint32_t kGroundTargetEntityIdTag = 0xF0000000u;

  [[nodiscard]] moho::ETaskState NextTaskState(
    const moho::ETaskState state
  ) noexcept
  {
    return static_cast<moho::ETaskState>(static_cast<std::int32_t>(state) + 1);
  }

  [[nodiscard]] bool IsUsableDetachedUnit(
    const moho::Unit* const unit
  ) noexcept
  {
    const std::uintptr_t raw = reinterpret_cast<std::uintptr_t>(unit);
    return raw != 0u && raw != kEntitySetInvalidEntry;
  }

  // A prior pass left these untouched pending separate evidence (see the
  // CUnitUnloadUnitsSerializer class comment below); that evidence is now in:
  // the real, wired bodies are
  // `scfa::SerSaveLoadHelper<CUnitUnloadUnits>::Deserialize`/`::Serialize`,
  // which already forward into
  // `CUnitUnloadUnits::MemberDeserialize`/`MemberSerialize` via the template
  // body.
} // namespace

namespace moho
{
  /**
   * Initializes one detached unload-units task with cleared goal/set/link
   * lanes.
   */
  CUnitUnloadUnits::CUnitUnloadUnits()
    : CCommandTask()
    , mUnloadGoal{}
    , mIsStagingPlatform(false)
    , mHasEligibleLoadedUnits(false)
    , mLoadedUnits()
    , mOwnerCommandLinkLane{}
  {}

  /**
   * Clears owner-unit unload state, requests variable-data refresh, and unlinks
   * the owner weak-link lane before member/base teardown.
   */
  CUnitUnloadUnits::~CUnitUnloadUnits()
  {
    if (mUnit != nullptr) {
      SIM_SharedWrite(
        mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskTransportUnloading
      );
      mUnit->mVarDat.mRequestRefreshUI = 1;
    }

    mOwnerCommandLinkLane.UnlinkFromOwnerChain();
  }

  /**
   * Reads base command-task state, unload-goal payload, task-state booleans,
   * and loaded-unit entity-set lanes from archive storage.
   */
  void CUnitUnloadUnits::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), ownerRef);
    archive->Read(scfa::RTypeOf<moho::SNavGoal>(), &mUnloadGoal, ownerRef);
    archive->ReadBool(&mIsStagingPlatform);
    archive->ReadBool(&mHasEligibleLoadedUnits);
    archive->Read(scfa::RTypeOf<moho::EntitySetTemplate<moho::Unit>>(), &mLoadedUnits, ownerRef);
  }

  /**
   * Writes base command-task state, unload-goal payload, task-state booleans,
   * and loaded-unit entity-set lanes into archive storage.
   */
  void CUnitUnloadUnits::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), ownerRef);
    archive->Write(scfa::RTypeOf<moho::SNavGoal>(), &mUnloadGoal, ownerRef);
    archive->WriteBool(mIsStagingPlatform);
    archive->WriteBool(mHasEligibleLoadedUnits);
    archive->Write(scfa::RTypeOf<moho::EntitySetTemplate<moho::Unit>>(), &mLoadedUnits, ownerRef);
  }

  /**
   * Initializes one unload-units task from dispatch context, copies unload goal rectangle state, collects eligible
   * transported units, links the loaded-unit set into EntityDB, and updates owner unit unload state.
   */
  CUnitUnloadUnits::CUnitUnloadUnits(
    CUnitCommand* const ownerCommand,
    CCommandTask* const dispatchTask,
    const SNavGoal& unloadGoal,
    const EntitySetTemplate<Unit>& commandUnits
  )
    : CCommandTask(dispatchTask)
    , mUnloadGoal(unloadGoal)
    , mIsStagingPlatform(false)
    , mHasEligibleLoadedUnits(false)
    , mLoadedUnits()
    , mOwnerCommandLinkLane{}
  {
    mOwnerCommandLinkLane.ResetFromObject(ownerCommand);
    mUnit->SimulationRef->mEntityDB->RegisterEntitySet(mLoadedUnits);

    for (Entity* const entry : commandUnits.mVec) {
      Unit* const candidate = static_cast<Unit*>(entry);
      if (candidate == nullptr || candidate->IsDead() || candidate == mUnit) {
        continue;
      }

      Unit* const transportOwner = candidate->GetTransportedBy();
      if (!transportOwner) {
        continue;
      }

      mHasEligibleLoadedUnits = true;
      if (transportOwner == mUnit) {
        (void)mLoadedUnits.Add(candidate);
      }
    }

    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUnitStateMaskTransportUnloading);
    mIsStagingPlatform = mUnit->AiTransport->TransportIsAirStagingPlatform();

    if (mUnit->IsMobile()) {
      IAiNavigator* const navigator = mUnit->AiNavigator;
      if (navigator != nullptr) {
        navigator->AbortMove();
      }
    }
  }

  /**
   * Executes one unload-units task tick across prepare/wait/start/process states, detaches loaded units, repositions
   * them, and issues follow-up move commands when required.
   */
  int CUnitUnloadUnits::Execute()
  {
    const fa::vector<Entity*>& attachedEntities = mUnit->GetAttachedEntities();
    if (attachedEntities.begin() == nullptr || attachedEntities.begin() == attachedEntities.end()) {
      return -1;
    }

    if (mHasEligibleLoadedUnits && mLoadedUnits.Empty()) {
      return -1;
    }

    switch (mTaskState) {
    case TASKSTATE_Preparing: {
      const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();
      if (
        blueprint != nullptr && blueprint->Physics.MotionType == RULEUMT_SurfacingSub &&
        mUnit->mVarDat.mLayerMask == LAYER_Sub
      ) {
        SNavGoal surfacingGoal(mUnit->GetFootprint().ToCellPos(mUnit->GetPosition()));
        surfacingGoal.mLayer = LAYER_Water;
        if (mUnit->AiCommandDispatch != nullptr) {
          // Added in our engine implementation: a script of the surfacing can end the order and delete this task.
          const bool* const destroyed = mDestroyFlag;
          mUnit->AiCommandDispatch->SetNewTargetLayer(surfacingGoal);
          if (IsTaskDestroyed(destroyed)) {
            return 1;
          }
        }
        mTaskState = NextTaskState(mTaskState);
        return 1;
      }

      mTaskState = TASKSTATE_Starting;
      return 0;
    }

    case TASKSTATE_Waiting:
      if (mUnit->mVarDat.mLayerMask != LAYER_Water) {
        return 1;
      }
      mTaskState = TASKSTATE_Starting;
      return 0;

    case TASKSTATE_Starting: {
      if (!mIsStagingPlatform && mUnit->IsMobile()) {
        mUnloadGoal.aux4 = std::to_underlying(LAYER_Land);
        if (!NewMoveTask(mUnloadGoal, this, 0, mOwnerCommandLinkLane.GetObjectPtr(), 0)) {
          return 0;
        }
      }

      mTaskState = NextTaskState(mTaskState);
      return 0;
    }

    case TASKSTATE_Processing: {
      // Added in our engine implementation: a script of the detaching can end the order and delete this task. The units
      // that left are still put on the ground.
      Unit* const owner = mUnit;
      const bool isStagingPlatform = mIsStagingPlatform;
      const SNavGoal unloadGoal = mUnloadGoal;
      const bool* const destroyed = mDestroyFlag;
      EntitySetTemplate<Unit> detachedUnits{};
      if (mLoadedUnits.Empty()) {
        detachedUnits = mUnit->AiTransport->TransportDetachAllUnits(false);
      } else {
        // That matters because `TransportDetachUnit` runs the
        // `OnTransportDetach` script, and a script that destroys or re-issues
        // orders to the unit it just unloaded can shorten this very set. A
        // cached end then steps past the live range into the slot the removal
        // vacated.
        for (Entity* const* entry = mLoadedUnits.mVec.begin(); entry != mLoadedUnits.mVec.end(); ++entry) {
          Unit* const candidate = static_cast<Unit*>(*entry);
          if (!IsUsableDetachedUnit(candidate)) {
            continue;
          }

          if (mUnit->AiTransport->TransportDetachUnit(candidate)) {
            (void)detachedUnits.Add(candidate);
          }
          if (IsTaskDestroyed(destroyed)) {
            break;
          }
        }
      }

      if (!isStagingPlatform && owner->mIsAir) {
        if (CUnitMotion* const motion = owner->UnitMotion; motion != nullptr) {
          const moho::math::Vector3f zeroSteering{0.0f, 0.0f, 0.0f};
          motion->SetTarget(owner->GetPosition(), zeroSteering, LAYER_Air);
        }

        if (!IsTaskDestroyed(destroyed)) {
          mTaskState = NextTaskState(mTaskState);
        }
        return 0;
      }

      for (Unit* detachedUnit : detachedUnits) {
        if (!IsUsableDetachedUnit(detachedUnit)) {
          continue;
        }

        if (isStagingPlatform) {
          if (detachedUnit->mIsAir && detachedUnit->UnitMotion != nullptr) {
            detachedUnit->UnitMotion->mHeight = scfa::pInf;
          }
          continue;
        }

        const VTransform transportTransform = owner->GetTransform();
        SOCellPos unloadCell{kInvalidCellPosComponent, kInvalidCellPosComponent};

        bool foundMeleeSpace = false;
        if (owner->IsMobile()) {
          const SFootprint& transportFootprint = owner->GetFootprint();
          const int transportSize = std::max<int>(transportFootprint.mSizeX, transportFootprint.mSizeZ);

          if (transportSize > 1) {
            const SFootprint& unloadedFootprint = detachedUnit->GetFootprint();
            const int unloadedSize = std::max<int>(unloadedFootprint.mSizeX, unloadedFootprint.mSizeZ);
            foundMeleeSpace = detachedUnit->HasMeleeSpaceAroundLargeTarget(owner, &unloadCell, 2 * unloadedSize);
          } else {
            foundMeleeSpace = detachedUnit->HasMeleeSpaceAroundSmallTarget(owner, &unloadCell);
          }
        } else {
          foundMeleeSpace = detachedUnit->HasMeleeSpaceAroundSmallTarget(owner, &unloadCell);
        }

        moho::math::Vector3f unloadWorldPos{};
        if (foundMeleeSpace) {
          unloadWorldPos = COORDS_ToWorldPos(owner->SimulationRef->mMapData, unloadCell, detachedUnit->GetFootprint());
        } else {
          unloadWorldPos = detachedUnit->GetPosition();
          scfa::Rect2f moveSkirt{0.0f, 0.0f, 0.0f, 0.0f};
          const bool useWholeMap = owner->ArmyRef != nullptr && owner->ArmyRef->UseWholeMap();
          (void)PrepareMove(1, detachedUnit, &unloadWorldPos, &moveSkirt, useWholeMap);
        }

        VTransform unloadTransform = transportTransform;
        unloadTransform.pos_ = unloadWorldPos;

        if (CUnitMotion* const unitMotion = detachedUnit->UnitMotion; unitMotion != nullptr) {
          unitMotion->Warp(unloadTransform);
        }

        const SCoordsVec2 unloadCenter{unloadWorldPos.x, unloadWorldPos.z};
        scfa::Rect2i reservationRect{};
        (void)COORDS_ToGridRect(&reservationRect, unloadCenter, detachedUnit->GetFootprint());
        detachedUnit->ReserveOgridRect(reservationRect);
      }

      if (!isStagingPlatform) {
        for (Unit* detachedUnit : detachedUnits) {
          if (IsUsableDetachedUnit(detachedUnit)) {
            detachedUnit->FreeOgridRect();
          }
        }
      }

      if (isStagingPlatform || !owner->IsMobile()) {
        const SOCellPos unloadCell{
          static_cast<std::int16_t>(unloadGoal.minX),
          static_cast<std::int16_t>(unloadGoal.minZ),
        };
        const SFootprint& footprint = owner->GetFootprint();
        const moho::math::Vector3f unloadWorldPos = COORDS_ToWorldPos(
          owner->SimulationRef->mMapData,
          unloadCell,
          static_cast<ELayer>(footprint.mOccupancyCaps),
          static_cast<int>(footprint.mSizeX),
          static_cast<int>(footprint.mSizeZ)
        );

        SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Move);
        commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Ground;
        commandIssueData.mTarget.mEntityId = kGroundTargetEntityIdTag;
        commandIssueData.mTarget.mPos = unloadWorldPos;
        // Unk38 = 0, mOri = the zero quaternion, unk4C = 1.0f.
        commandIssueData.unk38 = 0;
        commandIssueData.mOri = Zeroed<moho::math::Quaternionf>();
        commandIssueData.unk4C = 1.0f;

        // UNIT_IssueCommand on the detached set itself with clearQueue = 1,
        // unconditionally -- no empty-selection guard and no Sim::IssueCommand
        // round trip.
        (void)IssueCommandToSelectedUnits(owner->SimulationRef, detachedUnits, commandIssueData, true);
      }

      if (!IsTaskDestroyed(destroyed)) {
        mTaskState = NextTaskState(mTaskState);
      }
      return 0;
    }

    case TASKSTATE_Complete:
      return -1;

    default:
      return 1;
    }
  }

  /**
   * Allocates one unload-units task and forwards constructor arguments into
   * in-place construction.
   */
  CUnitUnloadUnits* CUnitUnloadUnits::Create(
    CCommandTask* const dispatchTask,
    const SNavGoal* const unloadGoal,
    const EntitySetTemplate<Unit>* const commandUnits,
    CUnitCommand* const ownerCommand
  )
  {
    void* const storage = ::operator new(sizeof(CUnitUnloadUnits));
    if (!storage) {
      return nullptr;
    }

    try {
      return ::new (storage) CUnitUnloadUnits(ownerCommand, dispatchTask, *unloadGoal, *commandUnits);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }
  }
} // namespace moho

namespace moho
{
  /**
   * Confirmed empty derived class -- NOT a `using` alias (same nuance as
   * `CEfxTrailEmitterSerializer`, see `Reflection.h`). Both vtables carry the
   * *same* Init() address: `CUnitUnloadUnitsSerializer` overrides nothing from
   * the base template.
   *
   * `CUnitUnloadUnits::MemberDeserialize(ReadArchive*)`/
   * `MemberSerialize(WriteArchive*) const` are ordinary instance methods
   * matching the template's expected shape exactly, so the base template's
   * generic `Deserialize`/`Serialize` static methods apply unmodified.
   *
   * - The real ctor's tail is a plain `return atexit;` -- the compiler's own
   *   registration for this global's non-trivial destructor, inherited
   *   unchanged from `SerSaveLoadHelper<T>::~SerSaveLoadHelper()` -- so no
   *   destructor is declared here.
   * - (This address was previously modeled in this file as a standalone free
   *   function `CUnitUnloadUnitsMemberDeserializeThunk`)
   * - (Same correction as above, formerly
   *   `CUnitUnloadUnitsMemberSerializeThunk`; siblings
   *   `CUnitUnloadUnitsMemberSerializeThunkB`/`ThunkJumpAlias` were likewise
   *   confirmed dead and removed.)
   */
  class CUnitUnloadUnitsSerializer : public scfa::SerSaveLoadHelper<CUnitUnloadUnits>
  {};
} // namespace moho

namespace
{
  /**
   * singleton.
   */
  moho::CUnitUnloadUnitsSerializer gCUnitUnloadUnitsSerializer;
} // namespace
