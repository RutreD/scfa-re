// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitCarrierLaunch.h"

#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>
#include <type_traits>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/IAiTransport.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityDb.h"
#include "moho/math/Vector3f.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/Sim.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitCarrierRetrieve.h"
#include "moho/sim/SimSharedField.h"

namespace
{
  constexpr std::uint64_t kUnitStateMaskCarrierLaunch = 0x0000000000000200ull;

} // namespace

namespace moho
{
  scfa::RType* CUnitCarrierLaunch::sType = nullptr;

  /**
   * Initializes one detached carrier-launch task with empty launch-goal state
   * and an unregistered carried-unit set.
   */
  CUnitCarrierLaunch::CUnitCarrierLaunch()
    : CCommandTask()
    , mLaunchGoal()
    , mHasCarrierTransportedUnit(false)
    , mCarriedUnits()
  {}

  /**
   * Initializes one carrier-launch task from parent dispatch context, copies launch-goal state, collects candidate
   * carried units, and links the set into the simulation registered-set lane.
   */
  CUnitCarrierLaunch::CUnitCarrierLaunch(
    CCommandTask* const parentTask,
    const SNavGoal& launchGoal,
    const EntitySetTemplate<Unit>& commandUnits
  )
    : CCommandTask(parentTask)
    , mLaunchGoal(launchGoal)
    , mHasCarrierTransportedUnit(false)
    , mCarriedUnits()
  {
    for (Entity* const entry : commandUnits.mVec) {
      Unit* const candidate = static_cast<Unit*>(entry);
      if (!candidate || candidate->IsDead() || candidate == mUnit) {
        continue;
      }

      Unit* const transportOwner = candidate->GetTransportedBy();
      if (!transportOwner) {
        continue;
      }

      mHasCarrierTransportedUnit = true;
      if (transportOwner == mUnit) {
        (void)mCarriedUnits.Add(candidate);
      }
    }

    if (mUnit && mUnit->SimulationRef && mUnit->SimulationRef->mEntityDB) {
      mUnit->SimulationRef->mEntityDB->RegisterEntitySet(mCarriedUnits);
      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUnitStateMaskCarrierLaunch);
    }
  }

  /**
   * Clears the carrier-launch unit-state bit before member/base teardown.
   */
  CUnitCarrierLaunch::~CUnitCarrierLaunch()
  {
    if (mUnit != nullptr) {
      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskCarrierLaunch);
    }
  }

  /**
   * Allocates one carrier-launch task and forwards constructor arguments into
   * in-place construction.
   */
  CUnitCarrierLaunch* CUnitCarrierLaunch::Create(
    CCommandTask* const parentTask,
    const SNavGoal* const launchGoal,
    const EntitySetTemplate<Unit>* const commandUnits
  )
  {
    void* const storage = ::operator new(sizeof(CUnitCarrierLaunch));
    if (!storage) {
      return nullptr;
    }

    try {
      return ::new (storage) CUnitCarrierLaunch(parentTask, *launchGoal, *commandUnits);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }
  }

  /**
   * Drives the carrier-launch state machine across four cases: TASKSTATE_Preparing: either confirms the ctor already
   * populated the TASKSTATE_Waiting: converts the launch-goal cell into a world TASKSTATE_Starting: pops the first.
   */
  int CUnitCarrierLaunch::Execute()
  {
    switch (mTaskState) {
    case TASKSTATE_Preparing: {
      if (mHasCarrierTransportedUnit) {
        // Carried set was seeded by the ctor from the command's units.
        // An empty set here means there is nothing to launch.
        if (mCarriedUnits.mVec.start_ == mCarriedUnits.mVec.end_) {
          return -1;
        }
      } else {
        // First entry: pull every unit currently stored inside the transport
        // into the carried set so subsequent ticks can unload them one at a
        // time.
        const EntitySetTemplate<Unit> stored = mUnit->AiTransport->TransportGetStoredUnits();
        mCarriedUnits.AddRange(stored.mVec.begin(), stored.mVec.end());
      }

      // Spawn the sibling retrieve task that drives the unload-and- wait flow
      // on the receiving side. The retrieve task is created with an empty
      // tracked-unit set.
      EntitySetTemplate<Unit> emptyTracked{};
      // Added in our engine implementation: a script of its start can end the order and delete this task.
      const bool* const destroyed = mDestroyFlag;
      CUnitCarrierRetrieve::Create(this, emptyTracked);
      if (IsTaskDestroyed(destroyed)) {
        return 1;
      }

      mTaskState = TASKSTATE_Waiting;
      return 1;
    }

    case TASKSTATE_Waiting: {
      // Convert the launch goal cell (mPos1.x0, mPos1.z0) into a world
      // position centered on the unit's footprint, then issue a Ground
      // "Guard" command to the carried-unit set at that position.
      SOCellPos launchCell{};
      launchCell.x = static_cast<std::int16_t>(mLaunchGoal.mPos1.x0);
      launchCell.z = static_cast<std::int16_t>(mLaunchGoal.mPos1.z0);

      const SFootprint& footprint = mUnit->GetFootprint();
      const moho::math::Vector3f worldPos = COORDS_ToWorldPos(mUnit->SimulationRef->mMapData, launchCell, footprint);

      SSTICommandIssueData command(EUnitCommandType::UNITCOMMAND_Guard);
      command.mTarget.mType = EAiTargetType::AITARGET_Ground;
      command.mTarget.mEnt = 0xF0000000u;
      command.mTarget.mPos.x = worldPos.x;
      command.mTarget.mPos.y = worldPos.y;
      command.mTarget.mPos.z = worldPos.z;
      command.unk38 = 0;
      command.mOri = Zeroed<moho::math::Quaternionf>();
      command.unk4C = 1.0f;

      // Added in our engine implementation: the old orders of the stored units end here, and their scripts can end this
      // one, which deletes this task.
      Unit* const carrier = mUnit;
      const bool* const destroyed = mDestroyFlag;
      (void)IssueCommandToSelectedUnits(carrier->SimulationRef, mCarriedUnits, command, true);

      if (!IsTaskDestroyed(destroyed)) {
        mTaskState = TASKSTATE_Starting;
      }
      carrier->AiTransport->TransportResetReservation();
      return 0;
    }

    case TASKSTATE_Starting: {
      Entity** const start = mCarriedUnits.mVec.start_;
      Entity** const end = mCarriedUnits.mVec.end_;
      if (start == end) {
        // No more units to launch; transition to the terminal state.
        mTaskState = TASKSTATE_Processing;
        return 3;
      }

      Unit* const next = (*start != nullptr) ? static_cast<Unit*>(*start) : nullptr;

      // Pop the first unit into a one-element tracked set.
      EntitySetTemplate<Unit> firstUnit{};
      (void)firstUnit.Add(next);

      // Capture the transform produced by removing the unit from the transport
      // so we can re-settle the unit at that pose.
      VTransform unloadTransform{};
      unloadTransform.orient_.w = 1.0f;
      unloadTransform.orient_.x = 0.0f;
      unloadTransform.orient_.y = 0.0f;
      unloadTransform.orient_.z = 0.0f;
      unloadTransform.pos_ = moho::math::Vector3f{};
      const bool* const destroyed = mDestroyFlag;
      mUnit->AiTransport->TransportRemoveFromStorage(next, unloadTransform);

      next->SetPendingTransform(unloadTransform, 1.0f);
      next->AdvanceCoords();
      next->AdvanceCoords();
      // (memmove-compacting erase) -- the launched unit leaves the carried set,
      // so the next Starting tick launches the next one.
      // Added in our engine implementation: unless a script of the launch ended the order and deleted this task.
      if (!IsTaskDestroyed(destroyed)) {
        (void)mCarriedUnits.Remove(next);
      }

      // The unloaded orientation's forward (+Z) axis -- (2(xz + wy), 2(yz -
      // wx), 1 - 2(x^2 + y^2)) -- scaled by Air.MaxAirspeed.
      const moho::math::Quaternionf& q = unloadTransform.orient_;
      const moho::math::Vector3f forward{
        ((q.z * q.x) + (q.y * q.w)) * 2.0f,
        ((q.z * q.y) - (q.x * q.w)) * 2.0f,
        1.0f - (((q.y * q.y) + (q.x * q.x)) * 2.0f),
      };
      const float maxSpeed = next->GetBlueprint()->Air.MaxAirspeed;

      moho::math::Vector3f velocity{};
      velocity.x = forward.x * maxSpeed;
      velocity.y = forward.y * maxSpeed;
      velocity.z = forward.z * maxSpeed;
      next->UnitMotion->SetImmediateVelocity(velocity, unloadTransform.orient_);

      return 3;
    }

    case TASKSTATE_Processing:
      return -1;

    default:
      return 1;
    }
  }

  /**
   * Deserializes the `CCommandTask` base, launch goal, launch-state bool, and
   * carried-unit set.
   */
  void CUnitCarrierLaunch::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), this, ownerRef);

    const scfa::RRef launchGoalOwnerRef{};
    archive->Read(scfa::RTypeOf<moho::SNavGoal>(), &mLaunchGoal, launchGoalOwnerRef);
    archive->ReadBool(&mHasCarrierTransportedUnit);

    const scfa::RRef carriedUnitsOwnerRef{};
    archive->Read(scfa::RTypeOf<moho::EntitySetTemplate<moho::Unit>>(), &mCarriedUnits, carriedUnitsOwnerRef);
  }

  /**
   * Serializes the `CCommandTask` base, launch goal, launch-state bool, and
   * carried-unit set.
   */
  void CUnitCarrierLaunch::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), this, ownerRef);

    const scfa::RRef launchGoalOwnerRef{};
    archive->Write(scfa::RTypeOf<moho::SNavGoal>(), &mLaunchGoal, launchGoalOwnerRef);
    archive->WriteBool(mHasCarrierTransportedUnit);

    const scfa::RRef carriedUnitsOwnerRef{};
    archive->Write(scfa::RTypeOf<moho::EntitySetTemplate<moho::Unit>>(), &mCarriedUnits, carriedUnitsOwnerRef);
  }

} // namespace moho

namespace
{
  /**
   * A `scfa::SerHelperBase` serializer: the inherited `TDatListItem` link
   * pair, then the load/save callbacks.
   */
  class CUnitCarrierLaunchSerializerHelperNode : public scfa::SerHelperBase
  {
  public:
    /**
     * Default-constructs the `scfa::SerHelperBase` base (self-links `this` and splices it into the process-global
     * `sNewHelpers` pending list), then binds the load/save callback fields.
     */
    CUnitCarrierLaunchSerializerHelperNode();

    /**
     * Unlinks this helper node from the serializer-helper list (the `TDatListItem` base destructor). The compiler
     * registers it with `atexit` from the global's dynamic initializer.
     */
    ~CUnitCarrierLaunchSerializerHelperNode() = default;

    /**
     * Resolves `CUnitCarrierLaunch` RTTI and installs this helper's
     * load/save callbacks into the reflected type descriptor.
     */
    void Init() override;

  public:
    scfa::RType::load_func_t mSerLoadFunc;
    scfa::RType::save_func_t mSerSaveFunc;
  };

  CUnitCarrierLaunchSerializerHelperNode gCUnitCarrierLaunchSerializer;

  /**
   * Reflection load-callback facade for `CUnitCarrierLaunch`. Forwards the reflected object pointer to
   * `CUnitCarrierLaunch::MemberDeserialize`; `version` and the owner-ref lane are unused by the member.
   */
  void DeserializeCUnitCarrierLaunchSerializerCallback(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const task = static_cast<moho::CUnitCarrierLaunch*>(objectPtr);
    if (task == nullptr) {
      return;
    }
    task->MemberDeserialize(archive);
  }

  /**
   * Reflection save-callback facade for `CUnitCarrierLaunch`. Forwards the reflected object pointer to
   * `CUnitCarrierLaunch::MemberSerialize`; `version` and the owner-ref lane are unused by the member.
   */
  void SerializeCUnitCarrierLaunchSerializerCallback(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const task = static_cast<moho::CUnitCarrierLaunch*>(objectPtr);
    if (task == nullptr) {
      return;
    }
    task->MemberSerialize(archive);
  }

  CUnitCarrierLaunchSerializerHelperNode::CUnitCarrierLaunchSerializerHelperNode()
    : mSerLoadFunc(&DeserializeCUnitCarrierLaunchSerializerCallback)
    , mSerSaveFunc(&SerializeCUnitCarrierLaunchSerializerCallback)
  {}

  void CUnitCarrierLaunchSerializerHelperNode::Init()
  {
    scfa::RType* const type = scfa::RTypeOf<moho::CUnitCarrierLaunch>();
    SCFA_ASSERT(type->serLoadFunc_ == nullptr);
    type->serLoadFunc_ = mSerLoadFunc;
    SCFA_ASSERT(type->serSaveFunc_ == nullptr);
    type->serSaveFunc_ = mSerSaveFunc;
  }
} // namespace
