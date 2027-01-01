// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CBuildTaskHelper.h"
#include <utility>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/IAiSiloBuild.h"
#include "moho/entity/Entity.h"
#include "moho/misc/CEconomyEvent.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprintCapabilityEnums.h"
#include "moho/script/CScriptObject.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/Sim.h"
#include "moho/task/CTask.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"

namespace
{
  constexpr float kFloatZero = 0.0f;
  constexpr float kFloatOne = 1.0f;
  constexpr float kTickBuildScale = 0.1f;
  constexpr float kQuarterProgress = 0.25f;
  constexpr float kHalfProgress = 0.5f;
  constexpr float kThreeQuarterProgress = 0.75f;
  constexpr const char* kOnAssignedFocusEntity = "OnAssignedFocusEntity";

  [[nodiscard]] moho::Unit* ResolveFocusUnit(
    const moho::WeakPtr<moho::Unit>& focusLink
  ) noexcept
  {
    return focusLink.GetObjectPtr();
  }

  [[nodiscard]] bool DidCrossBuildProgressBand(
    const float previous,
    const float current
  ) noexcept
  {
    return (previous < kQuarterProgress && current >= kQuarterProgress) ||
      (previous < kHalfProgress && current >= kHalfProgress) ||
      (previous < kThreeQuarterProgress && current >= kThreeQuarterProgress);
  }

  /**
   * 1.0 / (BuildTime / buildRate) * consumed * 0.1, unguarded (the caller only
   * skips this when ResourceConsumed == 0).
   */
  [[nodiscard]] float ComputeBuildProgressDelta(
    const moho::RUnitBlueprint* const blueprint,
    const moho::UnitAttributes& builderAttributes,
    const float resourceConsumed
  ) noexcept
  {
    const float timeToBuild = blueprint->Economy.BuildTime / builderAttributes.buildRate;
    return ((kFloatOne / timeToBuild) * resourceConsumed) * kTickBuildScale;
  }
} // namespace

namespace moho
{
  /**
   * Applies build-location restriction policy from unit blueprint physics:
   * mass deposit, hydrocarbon deposit, or unrestricted placement.
   */
  bool CheckBuildRestriction(
    const RUnitBlueprint* const blueprint,
    scfa::Rect2i* const buildArea,
    CBuildTaskHelper* const buildTaskHelper
  )
  {
    const ERuleBPUnitBuildRestriction restriction = blueprint->Physics.BuildRestriction;
    ISimResources* const resources = const_cast<ISimResources*>(buildTaskHelper->mSim->GetResources());

    if (restriction == RULEUBR_OnMassDeposit) {
      return resources->DepositIsInArea(kMass, buildArea);
    }

    if (restriction == RULEUBR_OnHydrocarbonDeposit) {
      return resources->DepositIsInArea(kHydrocarbon, buildArea);
    }

    return true;
  }

  CBuildTaskHelper::CBuildTaskHelper()
    : mUnit(nullptr)
    , mSim(nullptr)
    , mFocus{}
    , mBeingBuilt(false)
    , mUnusedSaveFloat0(0.0f)
    , mUnusedSaveFloat1(0.0f)
    , mDelta(0.0f)
    , mActionName()
    , mFractionComplete(0.0f)
    , mIsSilo(false)
  {}

  CBuildTaskHelper::CBuildTaskHelper(
    const char* const actionName,
    Unit* const unit
  )
    : CBuildTaskHelper()
  {
    mUnit = unit;
    mSim = unit ? unit->SimulationRef : nullptr;
    mActionName.assign_owned(actionName ? actionName : "");
  }

  CBuildTaskHelper::~CBuildTaskHelper()
  {
    OnStopBuild(false, nullptr);
    if (mUnit != nullptr) {
      mUnit->mUnitVarDat.mWorkProgress = 0.0f;
    }
    mFocus.UnlinkFromOwnerChain();
  }

  void CBuildTaskHelper::OnStopBuild(
    const bool failed,
    const bool* const taskDestroyed
  )
  {
    Unit* const ownerUnit = mUnit;
    Unit* const focusUnit = ResolveFocusUnit(mFocus);

    if (mBeingBuilt && ownerUnit != nullptr && !ownerUnit->IsDead()) {
      if (!failed) {
        ownerUnit->RunScript("OnFailedToBuild");
        // Added in our engine implementation, here and below: the deleted task's own OnStopBuild did the rest.
        if (IsTaskDestroyed(taskDestroyed)) {
          return;
        }
        if (focusUnit != nullptr) {
          focusUnit->RunScript("OnFailedToBeBuilt");
          if (IsTaskDestroyed(taskDestroyed)) {
            return;
          }
        }
      }

      const std::string actionName = mActionName.to_std();
      ownerUnit->OnStopBuild(mFocus, actionName);
      if (IsTaskDestroyed(taskDestroyed)) {
        return;
      }
    }

    if (ownerUnit != nullptr) {
      ownerUnit->FocusEntityRef.ResetFromObject(nullptr);
      if (ownerUnit->FocusEntityRef.GetObjectPtr() != nullptr) {
        ownerUnit->RunScript(kOnAssignedFocusEntity);
      }
      ownerUnit->NeedSyncGameData = true;
    }

    mFocus.UnlinkFromOwnerChain();
    mBeingBuilt = false;
  }

  void CBuildTaskHelper::SetFocus(
    Unit* const focusUnit,
    const bool* const taskDestroyed
  )
  {
    if (focusUnit == nullptr) {
      return;
    }

    if (Unit* const currentFocus = ResolveFocusUnit(mFocus); currentFocus != nullptr) {
      if (currentFocus == focusUnit) {
        return;
      }
      OnStopBuild(false, taskDestroyed);
      if (IsTaskDestroyed(taskDestroyed)) {
        return;
      }
    }

    if (mUnit != nullptr) {
      mUnit->FocusEntityRef.ResetFromObject(focusUnit);
      if (mUnit->FocusEntityRef.GetObjectPtr() != nullptr) {
        mUnit->RunScript(kOnAssignedFocusEntity);
        if (IsTaskDestroyed(taskDestroyed)) {
          return;
        }
      }
      mUnit->NeedSyncGameData = true;
    }

    mFocus.ResetFromObject(focusUnit);
    mBeingBuilt = true;

    if (mUnit != nullptr) {
      const std::string actionName = mActionName.to_std();
      mUnit->RunScriptOnStartBuild(focusUnit, actionName);
      // Added in our engine implementation: a script that refuses the build ends the order.
      if (IsTaskDestroyed(taskDestroyed)) {
        return;
      }
    }

    if (mDelta > 0.0f) {
      Unit* const creatorUnit = focusUnit->CreatorRef.GetObjectPtr();
      if (creatorUnit == mUnit) {
        focusUnit->Materialize(mDelta);
      }
    }
  }

  bool CBuildTaskHelper::UpdateWorkProgress(
    const bool* const taskDestroyed
  )
  {
    Unit* const ownerUnit = mUnit;
    Unit* const focusUnit = ResolveFocusUnit(mFocus);
    if (ownerUnit == nullptr) {
      return false;
    }

    if (ownerUnit->mUnitVarDat.mIsPaused) {
      if (focusUnit == nullptr) {
        mFractionComplete = 0.0f;
        ownerUnit->mUnitVarDat.mWorkProgress = 0.0f;
        return false;
      }

      mFractionComplete = focusUnit->mVarDat.mFractionComplete;
      ownerUnit->mUnitVarDat.mWorkProgress = focusUnit->mVarDat.mFractionComplete;

      if (!ownerUnit->IsUnitState(UNITSTATE_Repairing) && focusUnit->mVarDat.mFractionComplete >= 1.0f) {
        return true;
      }

      focusUnit->Materialize(0.0f);
      return false;
    }

    const float resourceConsumed = ownerUnit->ResourceConsumed;

    if (mIsSilo) {
      if (focusUnit == nullptr) {
        return false;
      }

      const std::uint32_t commandCaps = std::as_const(*focusUnit).GetAttributes().commandCapsMask;
      const bool supportsSiloBuild = (commandCaps & static_cast<std::uint32_t>(RULEUCC_SiloBuildNuke)) != 0u ||
        (commandCaps & static_cast<std::uint32_t>(RULEUCC_SiloBuildTactical)) != 0u;
      if (!supportsSiloBuild) {
        return true;
      }

      if (!focusUnit->IsUnitState(UNITSTATE_SiloBuildingAmmo)) {
        return true;
      }

      // No AiSiloBuild -> result byte still 0 (false).
      if (focusUnit->AiSiloBuild == nullptr) {
        return false;
      }

      SEconValue perSecond{};
      if (ownerUnit->mConsumptionData != nullptr) {
        perSecond = ownerUnit->mConsumptionData->mRequested;
      }
      perSecond.energy *= resourceConsumed;
      perSecond.mass *= resourceConsumed;

      focusUnit->AiSiloBuild->SiloAssistWithResource(perSecond);
      ownerUnit->mUnitVarDat.mWorkProgress = focusUnit->mUnitVarDat.mWorkProgress;
      return false;
    }

    if (focusUnit == nullptr) {
      return false;
    }

    if (focusUnit->IsUnitState(UNITSTATE_Enhancing)) {
      float workProgress = focusUnit->GetLuaValue("WorkProgress");
      if (workProgress < 1.0f) {
        if (resourceConsumed != 0.0f) {
          // 1/(wibt/rate)*rc*0.1 + progress, clamped to 1.0 (`> 1.0` keeps the
          // sum otherwise), always written back.
          const float workItemBuildTime = focusUnit->GetLuaValue("WorkItemBuildTime");
          const float buildRate = std::as_const(*ownerUnit).GetAttributes().buildRate;
          const float tickDelta = ((1.0f / (workItemBuildTime / buildRate)) * resourceConsumed) * kTickBuildScale;
          const float advanced = tickDelta + workProgress;
          workProgress = (advanced > kFloatOne) ? kFloatOne : advanced;
          focusUnit->SetLuaValue("WorkProgress", workProgress);
        }

        ownerUnit->mUnitVarDat.mWorkProgress = workProgress;
        return false;
      }

      return true;
    }

    const RUnitBlueprint* const focusBlueprint = focusUnit->GetBlueprint();
    if (focusBlueprint == nullptr) {
      return false;
    }

    float buildProgressDelta = kFloatZero;
    if (resourceConsumed != kFloatZero) {
      buildProgressDelta =
        ComputeBuildProgressDelta(focusBlueprint, std::as_const(*ownerUnit).GetAttributes(), resourceConsumed);
      const bool focusUnitIsDamaged = focusUnit->mVarDat.mMaxHealth > focusUnit->mVarDat.mHealth;

      if (focusUnit->IsInCategory("SHIELD")) {
        Entity* const shieldEntity = focusUnit->GetFocusEntity();
        if (shieldEntity != nullptr) {
          // FAF FA-Binary-Patches #175 (Fix free shield repair and repairing
          // disabled shields), for game versions that carry it.
          const bool shieldRepairFix = SCFA_IsSimFixActive(EScfaSimFix::ShieldRepair);

          // Added in our engine implementation: true tells the caller that its task goes on. The script can have ended
          // the order, which deletes the task.
          bool regenerateShield = true;
          if (shieldRepairFix) {
            if (!focusUnit->RunScriptBool("ShieldIsOn")) {
              if (!focusUnitIsDamaged) {
                return !IsTaskDestroyed(taskDestroyed);
              }
              regenerateShield = false;
            }
          } else if (!focusUnitIsDamaged && !focusUnit->RunScriptBool("ShieldIsOn")) {
            return !IsTaskDestroyed(taskDestroyed);
          }

          if (regenerateShield && shieldEntity->mVarDat.mMaxHealth > shieldEntity->mVarDat.mHealth) {
            const float buildRate = std::as_const(*ownerUnit).GetAttributes().buildRate;
            const float regenRate = shieldEntity->GetLuaValue("RegenRate") * kTickBuildScale;
            float regenAssistMult = focusBlueprint->Defense.Shield.RegenAssistMult;
            if (regenAssistMult != 0.0f) {
              if (focusUnitIsDamaged) {
                regenAssistMult *= 2.0f;
                buildProgressDelta *= 0.5f;
              }
              float shieldRepair = regenRate * buildRate;
              if (shieldRepairFix) {
                shieldRepair *= ownerUnit->ResourceConsumed;
              }
              shieldEntity->AdjustHealth(nullptr, shieldRepair / regenAssistMult);
            }
          }
        }
      }

      if (focusBlueprint->Physics.FuelUseTime > 0.0f && focusUnit->mUnitVarDat.mFuelRatio < 1.0f) {
        float fuelTickDelta =
          (focusBlueprint->Physics.FuelRechargeRate / focusBlueprint->Physics.FuelUseTime) * kTickBuildScale;
        if (focusUnitIsDamaged) {
          buildProgressDelta *= 0.5f;
          fuelTickDelta *= 0.5f;
        }
        const float refilled = fuelTickDelta + focusUnit->mUnitVarDat.mFuelRatio;
        focusUnit->mUnitVarDat.mFuelRatio = (refilled > kFloatOne) ? kFloatOne : refilled;
      }
    }

    // Added in our engine implementation: scripts run from here on can delete the task, and this helper with it.
    focusUnit->Materialize(buildProgressDelta);
    if (IsTaskDestroyed(taskDestroyed)) {
      return false;
    }

    const bool isRepairAction = mActionName.equals_no_case("Repair");
    if (isRepairAction && !focusUnit->IsBeingBuilt()) {
      ownerUnit->mUnitVarDat.mWorkProgress = focusUnit->mVarDat.mHealth / focusUnit->mVarDat.mMaxHealth;

      if (ownerUnit->mUnitVarDat.mWorkProgress != 1.0f) {
        return false;
      }

      if (focusBlueprint->Physics.FuelUseTime > 0.0f) {
        return focusUnit->mUnitVarDat.mFuelRatio == 1.0f;
      }

      if (!focusUnit->IsInCategory("SHIELD")) {
        return true;
      }

      Entity* const shieldEntity = focusUnit->GetFocusEntity();
      if (shieldEntity == nullptr) {
        return true;
      }

      return shieldEntity->mVarDat.mHealth == shieldEntity->mVarDat.mMaxHealth;
    }

    const float currentFraction = focusUnit->mVarDat.mFractionComplete;
    if (DidCrossBuildProgressBand(mFractionComplete, currentFraction)) {
      ownerUnit->RunScriptOnBuildProgress(mFocus, mFractionComplete, currentFraction);
      if (IsTaskDestroyed(taskDestroyed)) {
        return false;
      }
      focusUnit->RunScriptOnBeingBuiltProgress(ownerUnit, mFractionComplete, currentFraction);
      if (IsTaskDestroyed(taskDestroyed)) {
        return false;
      }
    }

    mFractionComplete = currentFraction;
    ownerUnit->mUnitVarDat.mWorkProgress = currentFraction;
    return currentFraction == 1.0f;
  }

  /**
   * Returns true only when the focus weak pointer resolves to a live unit
   * (non-null, non-sentinel) whose IsDead() virtual reports false.
   */
  bool CBuildTaskHelper::IsGood() const
  {
    Unit* const focusUnit = ResolveFocusUnit(mFocus);
    if (focusUnit == nullptr) {
      return false;
    }
    return !focusUnit->IsDead();
  }

  /**
   * Restores helper owner links, focus weak pointer, and runtime progress
   * lanes from one archive payload.
   */
  void CBuildTaskHelper::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    scfa::RRef ownerRef{};
    archive->ReadPointer(&mUnit, &ownerRef);

    ownerRef = scfa::RRef{};
    archive->ReadPointer(&mSim, &ownerRef);

    scfa::RType* const weakUnitType = scfa::RTypeOf<moho::WeakPtr<moho::Unit>>();
    SCFA_ASSERT(weakUnitType != nullptr);
    if (!weakUnitType) {
      return;
    }

    ownerRef = scfa::RRef{};
    archive->Read(weakUnitType, &mFocus, ownerRef);

    archive->ReadBool(&mBeingBuilt);
    archive->ReadFloat(&mUnusedSaveFloat0);
    archive->ReadFloat(&mUnusedSaveFloat1);
    archive->ReadFloat(&mDelta);
    archive->ReadString(&mActionName);
    archive->ReadFloat(&mFractionComplete);
    archive->ReadBool(&mIsSilo);
  }

  /**
   * Stores helper owner links, focus weak pointer, and runtime progress lanes
   * into one archive payload.
   */
  void CBuildTaskHelper::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};

    archive->WritePointer<moho::Unit>(mUnit, scfa::TrackedPointerState::Unowned, ownerRef);

    scfa::RRef simRef{};
    simRef.mObj = mSim;
    simRef.mType = mSim ? scfa::RTypeOf<moho::Sim>() : nullptr;
    scfa::WriteRawPointer(archive, simRef, scfa::TrackedPointerState::Unowned, ownerRef);

    scfa::RType* const weakUnitType = scfa::RTypeOf<moho::WeakPtr<moho::Unit>>();
    SCFA_ASSERT(weakUnitType != nullptr);
    if (!weakUnitType) {
      return;
    }

    archive->Write(weakUnitType, &mFocus, ownerRef);
    archive->WriteBool(mBeingBuilt);
    archive->WriteFloat(mUnusedSaveFloat0);
    archive->WriteFloat(mUnusedSaveFloat1);
    archive->WriteFloat(mDelta);
    archive->WriteString(const_cast<fa::string*>(&mActionName));
    archive->WriteFloat(mFractionComplete);
    archive->WriteBool(mIsSilo);
  }
} // namespace moho

namespace
{
  struct CBuildTaskHelperSerializerHelperNode : public scfa::SerHelperBase
  {
    /**
     * Default-constructs the `scfa::SerHelperBase` base (self-links `this` and splices it into the pending
     * `sNewHelpers` list), binds the load/save callbacks and installs this helper's vtable.
     */
    CBuildTaskHelperSerializerHelperNode();

    /**
     * Unlinks this helper node from the serializer-helper list (the
     * `TDatListItem` base destructor).
     */
    ~CBuildTaskHelperSerializerHelperNode() = default;

    /**
     * Binds this helper's already-cited load/save callbacks (`DeserializeCBuildTaskHelperSerializerCallback` /
     * `SerializeCBuildTaskHelperSerializerCallback`) onto `CBuildTaskHelper`'s reflected type descriptor.
     */
    void Init() override
    {
      scfa::RType* const type = scfa::RTypeOf<moho::CBuildTaskHelper>();
      SCFA_ASSERT(type != nullptr);
      SCFA_ASSERT(type->serLoadFunc_ == nullptr);
      type->serLoadFunc_ = mSerLoadFunc;
      SCFA_ASSERT(type->serSaveFunc_ == nullptr);
      type->serSaveFunc_ = mSerSaveFunc;
    }

    scfa::RType::load_func_t mSerLoadFunc = nullptr;
    scfa::RType::save_func_t mSerSaveFunc = nullptr;
  };

  CBuildTaskHelperSerializerHelperNode gCBuildTaskHelperSerializer;

  /**
   * Reflection load-callback facade for `CBuildTaskHelper`. Forwards the reflected object pointer to
   * `CBuildTaskHelper::MemberDeserialize`; `version` and the owner-ref lane are unused by the member.
   */
  void DeserializeCBuildTaskHelperSerializerCallback(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const helper = static_cast<moho::CBuildTaskHelper*>(objectPtr);
    if (helper == nullptr) {
      return;
    }
    helper->MemberDeserialize(archive);
  }

  /**
   * Reflection save-callback facade for `CBuildTaskHelper`. Forwards the reflected object pointer to
   * `CBuildTaskHelper::MemberSerialize`; `version` and the owner-ref lane are unused by the member.
   */
  void SerializeCBuildTaskHelperSerializerCallback(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const helper = static_cast<const moho::CBuildTaskHelper*>(objectPtr);
    if (helper == nullptr) {
      return;
    }
    helper->MemberSerialize(archive);
  }

  /**
   * Binds this helper's load/save callbacks.
   */
  CBuildTaskHelperSerializerHelperNode::CBuildTaskHelperSerializerHelperNode()
    : mSerLoadFunc(&DeserializeCBuildTaskHelperSerializerCallback)
    , mSerSaveFunc(&SerializeCBuildTaskHelperSerializerCallback)
  {}

} // namespace
