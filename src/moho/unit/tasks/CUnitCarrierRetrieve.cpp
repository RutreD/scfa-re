// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitCarrierRetrieve.h"

#include <cstddef>
#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/ai/IAiTransport.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityDb.h"
#include "moho/path/SNavGoal.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"
#include "moho/sim/Sim.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "moho/sim/SimSharedField.h"

namespace
{
  /**
   * CarrierRetrieve sets bit 0x100 in Unit::mUnitVarDat.mUnitStates while the
   * task is active (sibling Launch task uses bit 0x200). The dtor (elsewhere)
   * pairs with this set.
   */
  constexpr std::uint64_t kUnitStateMaskCarrierRetrieve = 0x0000000000000100ull;

} // namespace

namespace moho
{
  scfa::RType* CUnitCarrierRetrieve::sType = nullptr;

  /**
   * `CUnitCarrierRetrieveTypeInfo::NewRef` and its `CtrRef` sibling: past the
   * `CCommandTask` base only the completion flag is written; the tracked-unit set constructs itself.
   */
  CUnitCarrierRetrieve::CUnitCarrierRetrieve()
  {
    mRetrievalComplete = false;
  }

  /**
   * Initializes one retrieve-task from parent dispatch context, copies the tracked-unit set template into the task's
   * local storage, runs the unit's `OnStartTransportLoading` script callback.
   */
  CUnitCarrierRetrieve::CUnitCarrierRetrieve(
    CCommandTask* const parentTask,
    const EntitySetTemplate<Unit>& trackedUnits
  )
    : CCommandTask(parentTask)
    , mRetrievalComplete(false)
    , mTrackedUnits(trackedUnits)
  {
    if (mUnit == nullptr) {
      return;
    }

    // Added in our engine implementation: the script can end the order, which deletes this task while it is made.
    const CTaskDestroyWatch watch(*this);
    (void)mUnit->RunScript("OnStartTransportLoading");
    if (IsTaskDestroyed(watch.Flag())) {
      return;
    }

    if (mUnit->SimulationRef != nullptr && mUnit->SimulationRef->mEntityDB != nullptr) {
      mUnit->SimulationRef->mEntityDB->RegisterEntitySet(mTrackedUnits);
      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUnitStateMaskCarrierRetrieve);
    }
  }

  /**
   * Tears down one retrieve-task. Runs `OnStopTransportLoading` on the owning unit, releases the transport reservation,
   * and clears the carrier-retrieve "in progress" state bit (0x100) that the ctor set.
   */
  CUnitCarrierRetrieve::~CUnitCarrierRetrieve()
  {
    // Added in our engine implementation: reported first, as a script below can end the order, which deletes the task
    // that asked for this one.
    *mDispatchResult = static_cast<EAiResult>(mRetrievalComplete ? 1 : 2);

    if (mUnit != nullptr) {
      (void)mUnit->RunScript("OnStopTransportLoading");
      mUnit->AiTransport->TransportResetReservation();
      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskCarrierRetrieve);
    }

    if (!mRetrievalComplete) {
      // Walk every tracked-unit slot and have the still-living loaders drop
      // their in-flight navigator commands.
      for (Entity** it = mTrackedUnits.mVec.start_; it != mTrackedUnits.mVec.end_; ++it) {
        Entity* const tracked = *it;
        if (tracked == nullptr) {
          continue;
        }

        Unit* const trackedUnit = static_cast<Unit*>(tracked);
        if (trackedUnit == nullptr || trackedUnit->IsDead()) {
          continue;
        }

        if (trackedUnit->AiNavigator != nullptr) {
          trackedUnit->AiNavigator->AbortMove();
        }
      }
    }
  }

  /**
   * Allocates one retrieve-task via `operator new`, then forwards `parentTask` and `trackedUnits` into
   * in-place construction.
   */
  void CUnitCarrierRetrieve::Create(
    CCommandTask* const parentTask,
    const EntitySetTemplate<Unit>& trackedUnits
  )
  {
    void* const storage = ::operator new(sizeof(CUnitCarrierRetrieve));
    if (storage == nullptr) {
      return;
    }

    try {
      ::new (storage) CUnitCarrierRetrieve(parentTask, trackedUnits);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }
  }

  /**
   * Drives the carrier-retrieve state machine across four cases: Pre-switch guard: aborts the task immediately (returns
   * -1) when the TASKSTATE_Preparing: walks every tracked-unit slot.
   */
  int CUnitCarrierRetrieve::Execute()
  {
    if (mUnit == nullptr) {
      return -1;
    }

    if (mUnit->IsDead()) {
      return -1;
    }

    if (mTaskState >= TASKSTATE_Starting && mUnit->IsUnitState(UNITSTATE_MovingDown)) {
      return -1;
    }

    switch (mTaskState) {
    case TASKSTATE_Preparing: {
      // Snapshot the carrier's current command head so we can detect any
      // tracked unit that drifted onto a different command in the gap
      // between the load order issuing and this tick.
      CUnitCommand* const carrierCommand =
        (mUnit->CommandQueue != nullptr) ? mUnit->CommandQueue->GetCurrentCommand() : nullptr;

      for (Entity** it = mTrackedUnits.mVec.start_; it != mTrackedUnits.mVec.end_; ++it) {
        Entity* const tracked = *it;
        if (tracked == nullptr) {
          continue;
        }

        Unit* const trackedUnit = static_cast<Unit*>(tracked);
        if (trackedUnit == nullptr) {
          continue;
        }

        if (
          trackedUnit->IsDead() || trackedUnit->IsBeingBuilt() || trackedUnit->IsUnitState(UNITSTATE_Attached) ||
          trackedUnit->DestroyQueued()
        ) {
          continue;
        }

        CUnitCommand* const trackedCommand =
          (trackedUnit->CommandQueue != nullptr) ? trackedUnit->CommandQueue->GetCurrentCommand() : nullptr;
        if (trackedCommand != carrierCommand) {
          // A tracked unit broke off to a different command -- treat the
          // batched retrieve as interrupted and yield without changing
          // state. The next tick re-evaluates the survivors.
          return 1;
        }
      }

      const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();
      if (blueprint->Physics.MotionType == RULEUMT_SurfacingSub && mUnit->mVarDat.mLayerMask == LAYER_Sub) {
        // Surfacing-submarine carrier waiting underwater: convert the
        // carrier's world position into footprint-anchored cell coords
        // (only the cell is consumed by SNavGoal), aim the motion lane at
        // the water layer, and wait for the surface motion in Waiting.
        const SFootprint& footprint = mUnit->GetFootprint();
        const moho::math::Vector3f& worldPos = mUnit->GetPosition();
        const SOCellPos surfaceCell = footprint.ToCellPos(worldPos);
        SNavGoal surfaceGoal(surfaceCell);
        (void)surfaceGoal;

        // Added in our engine implementation: a script of the surfacing can end the order and delete this task.
        const bool* const destroyed = mDestroyFlag;
        mUnit->UnitMotion->SetNewTargetLayer(LAYER_Water);
        if (!IsTaskDestroyed(destroyed)) {
          mTaskState = TASKSTATE_Waiting;
        }
        return 1;
      }

      // Land/water carriers: drop any pre-existing navigator path and
      // proceed straight to Starting on the next dispatch tick.
      if (mUnit->AiNavigator != nullptr) {
        mUnit->AiNavigator->AbortMove();
      }
      mTaskState = TASKSTATE_Starting;
      return 1;
    }

    case TASKSTATE_Waiting: {
      // Wait for the surfacing/landing motion to bring the carrier onto
      // a transport-friendly layer before dropping pickup reservations.
      const ELayer layer = mUnit->mVarDat.mLayerMask;
      if (layer == LAYER_Water || layer == LAYER_Air) {
        mUnit->AiTransport->TransportResetReservation();
        mTaskState = TASKSTATE_Starting;
      }
      return 1;
    }

    case TASKSTATE_Starting: {
      // Collect every tracked unit that is still actively loading and
      // either focused on the carrier or not focused on anything; then
      // remove each from the tracked set so it stops counting toward
      // the retrieve quorum. When the tracked set drains to empty, mark
      // the retrieve as complete and tell the dispatcher we're done.
      EntitySetTemplate<Unit> completedSet{};

      Entity* const ownerEntity = (mUnit != nullptr) ? static_cast<Entity*>(mUnit) : nullptr;

      for (Entity** it = mTrackedUnits.mVec.start_; it != mTrackedUnits.mVec.end_; ++it) {
        Entity* const tracked = *it;
        if (tracked == nullptr) {
          (void)completedSet.Add(nullptr);
          continue;
        }

        Unit* const trackedUnit = static_cast<Unit*>(tracked);
        if (trackedUnit == nullptr) {
          (void)completedSet.Add(nullptr);
          continue;
        }

        if (trackedUnit->IsDead() || !trackedUnit->IsUnitState(UNITSTATE_TransportLoading)) {
          (void)completedSet.Add(trackedUnit);
          continue;
        }

        // Focus-points-at-carrier check (binary FocusEntityRef vs
        // mUnit->Entity comparison). A unit focused on the carrier and
        // not the carrier itself is still attaching/loading -- skip it
        // and leave it in the tracked set for the next tick.
        Entity* const focusedEntity = trackedUnit->FocusEntityRef.GetObjectPtr();
        const bool focusedOnCarrier = (focusedEntity == ownerEntity);
        if (focusedOnCarrier && trackedUnit != mUnit) {
          continue;
        }

        (void)completedSet.Add(trackedUnit);
      }

      // Drain the completed set out of mTrackedUnits.
      for (Entity** it = completedSet.mVec.start_; it != completedSet.mVec.end_; ++it) {
        Unit* const completedUnit = (*it != nullptr) ? static_cast<Unit*>(*it) : nullptr;
        (void)mTrackedUnits.Remove(completedUnit);
      }

      if (mTrackedUnits.Empty()) {
        mRetrievalComplete = true;
        return -1;
      }

      // Tracked retrieves still in flight: sleep nine frames before the next
      // tick.
      return 10;
    }

    default:
      return 1;
    }
  }

  /**
   * Deserializes one retrieve-task payload: base `CCommandTask` state,
   * retrieval-complete flag, and tracked transport-unit set.
   */
  void CUnitCarrierRetrieve::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), this, ownerRef);
    archive->ReadBool(&mRetrievalComplete);

    const scfa::RRef trackedUnitsOwnerRef{};
    archive->Read(scfa::RTypeOf<moho::EntitySetTemplate<moho::Unit>>(), &mTrackedUnits, trackedUnitsOwnerRef);
  }

  /**
   * Serializes one retrieve-task payload: base `CCommandTask` state,
   * retrieval-complete flag, and tracked transport-unit set.
   */
  void CUnitCarrierRetrieve::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), this, ownerRef);
    archive->WriteBool(mRetrievalComplete);

    const scfa::RRef trackedUnitsOwnerRef{};
    archive->Write(scfa::RTypeOf<moho::EntitySetTemplate<moho::Unit>>(), &mTrackedUnits, trackedUnitsOwnerRef);
  }

} // namespace moho

namespace
{
  /**
   * A `scfa::SerHelperBase` serializer: the inherited `TDatListItem` link
   * pair, then the load/save callbacks.
   */
  class CUnitCarrierRetrieveSerializerHelper : public scfa::SerHelperBase
  {
  public:
    /**
     * Default-constructs the `scfa::SerHelperBase` base (self-links `this` and splices it into the process-global
     * `sNewHelpers` pending list).
     */
    CUnitCarrierRetrieveSerializerHelper();

    /**
     * Unlinks this helper node from the serializer-helper list (the `TDatListItem` base destructor). The compiler
     * registers it with `atexit` from the global's dynamic initializer.
     */
    ~CUnitCarrierRetrieveSerializerHelper() = default;

    /**
     * Resolves `CUnitCarrierRetrieve` RTTI and installs this helper's
     * load/save callbacks into the reflected type descriptor.
     */
    void Init() override;

  public:
    scfa::RType::load_func_t mLoadCallback;
    scfa::RType::save_func_t mSaveCallback;
  };

  CUnitCarrierRetrieveSerializerHelper gCUnitCarrierRetrieveSerializer;

  void DeserializeCUnitCarrierRetrieveSerializerCallback(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef*
  )
  {
    static_cast<moho::CUnitCarrierRetrieve*>(objectPtr)->MemberDeserialize(archive);
  }

  void SerializeCUnitCarrierRetrieveSerializerCallback(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef*
  )
  {
    static_cast<const moho::CUnitCarrierRetrieve*>(objectPtr)->MemberSerialize(archive);
  }

  CUnitCarrierRetrieveSerializerHelper::CUnitCarrierRetrieveSerializerHelper()
    : mLoadCallback(&DeserializeCUnitCarrierRetrieveSerializerCallback)
    , mSaveCallback(&SerializeCUnitCarrierRetrieveSerializerCallback)
  {}

  void CUnitCarrierRetrieveSerializerHelper::Init()
  {
    scfa::RType* type = moho::CUnitCarrierRetrieve::sType;
    if (type == nullptr) {
      type = scfa::LookupRType(typeid(moho::CUnitCarrierRetrieve));
      moho::CUnitCarrierRetrieve::sType = type;
    }

    SCFA_ASSERT(type->serLoadFunc_ == nullptr);
    type->serLoadFunc_ = mLoadCallback;
    SCFA_ASSERT(type->serSaveFunc_ == nullptr);
    type->serSaveFunc_ = mSaveCallback;
  }
} // namespace
