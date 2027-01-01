// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiSiloBuildImpl.h"
#include "moho/misc/EconomyRequestRelease.h"

#include <utility>
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <new>
#include <stdexcept>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "legacy/containers/Vector.h"
#include "lua/LuaObject.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/entity/Entity.h"
#include "moho/resource/blueprints/RProjectileBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CEconomy.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/sim/SimSharedField.h"
#include "platform/NanSign.h"

using namespace moho;

namespace
{
  scfa::RType* gCEconRequestType = nullptr;
  scfa::RType* gSEconValueType = nullptr;

  constexpr float kSiloMinimumBuildRate = 0.1f;
  constexpr std::uint64_t kSiloBuildingStateMask = (1ull << static_cast<std::uint32_t>(UNITSTATE_SiloBuildingAmmo));

  /**
   * Clears one `SSiloBuildInfo` lane (`weapon/ammo/maxStorage`) to all zeros.
   */
  void ZeroSiloBuildInfoWords(
    SSiloBuildInfo* const info
  ) noexcept
  {
    if (!info) {
      return;
    }

    info->mWeapon = nullptr;
    info->mAmmo = 0;
    info->mMaxStorageCount = 0;
  }

  [[nodiscard]] scfa::RType* ResolveCEconRequestType()
  {
    if (!CEconRequest::sType) {
      CEconRequest::sType = scfa::CachedLookup<CEconRequest>(gCEconRequestType);
    }
    return CEconRequest::sType;
  }

  [[nodiscard]] scfa::RType* ResolveSEconValueType()
  {
    if (!SEconValue::sType) {
      SEconValue::sType = scfa::CachedLookup<SEconValue>(gSEconValueType);
    }
    return SEconValue::sType;
  }

  template <typename TObject>
  void WritePointerWithType(
    scfa::WriteArchive* const archive,
    TObject* const object,
    scfa::RType* const staticType,
    const scfa::TrackedPointerState state,
    const scfa::RRef& owner
  )
  {
    const scfa::RRef objectRef = scfa::MakeDerivedRef(object, staticType);
    scfa::WriteRawPointer(archive, objectRef, state, owner);
  }

  [[nodiscard]] std::size_t ToSiloIndex(
    const ESiloType type
  ) noexcept
  {
    return static_cast<std::size_t>(std::to_underlying(type));
  }

  void ReplaceEconomyRequestPointer(
    CEconRequest*& request,
    CEconRequest* const replacement
  )
  {
    DestroyEconomyRequestPointer(request);
    request = replacement;
  }

  [[nodiscard]] CEconRequest* CreateEconomyRequest(
    const SEconValue& requested,
    CEconomy* const economy
  )
  {
    auto* const request = new CEconRequest{};
    request->mRequested = requested;
    request->mGranted.energy = 0.0f;
    request->mGranted.mass = 0.0f;

    if (economy) {
      request->mNode.ListLinkBefore(&economy->mConsumptionData);
    }
    return request;
  }

  [[nodiscard]] float CallUnitNumericScript(
    Unit* const unit,
    const char* const scriptName,
    const float fallbackValue
  )
  {
    if (!unit || !scriptName || !*scriptName) {
      return fallbackValue;
    }

    LuaPlus::LuaObject result = unit->RunScript(scriptName);
    if (!result || !result.IsNumber()) {
      return fallbackValue;
    }
    return static_cast<float>(result.GetNumber());
  }

  /**
   * Runs one script callback on the unit, passing the weapon as its bound Lua object.
   */
  void DispatchWeaponCallback(
    Unit* const unit,
    const char* const callbackName,
    UnitWeapon* const weapon
  )
  {
    if (!unit || !weapon || !callbackName || !*callbackName) {
      return;
    }

    (void)unit->RunScript(callbackName, weapon->mLuaObj);
  }
} // namespace

scfa::RType* SSiloBuildInfo::sType = nullptr;
scfa::RType* CAiSiloBuildImpl::sType = nullptr;

void SSiloBuildInfo::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  mWeapon = scfa::ReadPointerAs<UnitWeapon>(archive, owner, scfa::RTypeOf<UnitWeapon>());
  archive->ReadInt(&mAmmo);
  archive->ReadInt(&mMaxStorageCount);
}

void SSiloBuildInfo::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  WritePointerWithType(archive, mWeapon, scfa::RTypeOf<UnitWeapon>(), scfa::TrackedPointerState::Unowned, owner);
  archive->WriteInt(mAmmo);
  archive->WriteInt(mMaxStorageCount);
}

CAiSiloBuildImpl::CAiSiloBuildImpl()
  : mUnit(nullptr)
  , mSiloInfo{}
  , mSiloTypes{}
  , mRequest(nullptr)
  , mState(SBS_Idle)
  , mSegmentCost{}
  , mSegmentSpent{}
  , mSegments(1.0f)
  , mCurSegments(0.0f)
{
  ZeroSiloBuildInfoWords(&mSiloInfo[0]);
  ZeroSiloBuildInfoWords(&mSiloInfo[1]);
}

CAiSiloBuildImpl::CAiSiloBuildImpl(
  Unit* const unit
)
  : CAiSiloBuildImpl()
{
  mUnit = unit;

  if (mUnit) {
    mUnit->mUnitVarDat.mWorkProgress = 0.0f;
  }

  SiloUpdateProjectileBlueprint();
}

CAiSiloBuildImpl::~CAiSiloBuildImpl()
{
  DestroyEconomyRequestPointer(mRequest);
}

void CAiSiloBuildImpl::MemberConstruct(
  scfa::ReadArchive&,
  const int,
  const scfa::RRef&,
  scfa::SerConstructResult& result
)
{
  result.SetUnowned(scfa::MakeRRef(new CAiSiloBuildImpl()), 0u);
}

void CAiSiloBuildImpl::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  mUnit = scfa::ReadPointerAs<Unit>(archive, owner, scfa::RTypeOf<Unit>());

  for (std::size_t index = 0; index < 2; ++index) {
    scfa::RType* const siloInfoType = scfa::RTypeOf<SSiloBuildInfo>();
    SCFA_ASSERT(siloInfoType != nullptr);
    archive->Read(siloInfoType, &mSiloInfo[index], owner);
  }

  scfa::RType* const siloListType = scfa::RTypeOf<SSiloTypeList>();
  SCFA_ASSERT(siloListType != nullptr);
  archive->Read(siloListType, &mSiloTypes, owner);

  CEconRequest* loadedRequest = nullptr;
  archive->ReadPointerOwned(&loadedRequest, &owner);
  ReplaceEconomyRequestPointer(mRequest, loadedRequest);

  scfa::RType* const stateType = scfa::RTypeOf<ESiloBuildStage>();
  SCFA_ASSERT(stateType != nullptr);
  archive->Read(stateType, &mState, owner);

  archive->ReadFloat(&mSegments);
  // Still ReadInt in the shipped serializer; the FAF float's bits round-trip.
  std::int32_t curSegmentsBits = 0;
  archive->ReadInt(&curSegmentsBits);
  mCurSegments = platform::NanFromPc(std::bit_cast<float>(curSegmentsBits));

  scfa::RType* const econValueType = ResolveSEconValueType();
  SCFA_ASSERT(econValueType != nullptr);
  archive->Read(econValueType, &mSegmentCost, owner);
  archive->Read(econValueType, &mSegmentSpent, owner);
}

void CAiSiloBuildImpl::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  WritePointerWithType(archive, mUnit, scfa::RTypeOf<Unit>(), scfa::TrackedPointerState::Unowned, owner);

  for (std::size_t index = 0; index < 2; ++index) {
    scfa::RType* const siloInfoType = scfa::RTypeOf<SSiloBuildInfo>();
    SCFA_ASSERT(siloInfoType != nullptr);
    archive->Write(siloInfoType, &mSiloInfo[index], owner);
  }

  scfa::RType* const siloListType = scfa::RTypeOf<SSiloTypeList>();
  SCFA_ASSERT(siloListType != nullptr);
  archive->Write(siloListType, &mSiloTypes, owner);

  WritePointerWithType(archive, mRequest, ResolveCEconRequestType(), scfa::TrackedPointerState::Owned, owner);

  scfa::RType* const stateType = scfa::RTypeOf<ESiloBuildStage>();
  SCFA_ASSERT(stateType != nullptr);
  archive->Write(stateType, &mState, owner);

  archive->WriteFloat(mSegments);
  archive->WriteInt(std::bit_cast<std::int32_t>(platform::NanToPc(mCurSegments)));

  scfa::RType* const econValueType = ResolveSEconValueType();
  SCFA_ASSERT(econValueType != nullptr);
  archive->Write(econValueType, &mSegmentCost, owner);
  archive->Write(econValueType, &mSegmentSpent, owner);
}

// `CAiSiloBuildImplSerializer::Serialize` (CAiSiloBuildImplSerializer.cpp,
// wired via that class's atexit-registered ctor) already calls
// `CAiSiloBuildImpl::MemberSerialize` directly.

void CAiSiloBuildImpl::SiloUpdateProjectileBlueprint()
{
  for (std::size_t slotIndex = 0; slotIndex < 2; ++slotIndex) {
    SSiloBuildInfo& slot = mSiloInfo[slotIndex];
    slot.mWeapon = nullptr;
    slot.mAmmo = 0;
    slot.mMaxStorageCount = 0;

    if (!mUnit || !mUnit->AiAttacker) {
      continue;
    }

    const int weaponCount = mUnit->AiAttacker->GetWeaponCount();
    for (int weaponIndex = 0; weaponIndex < weaponCount; ++weaponIndex) {
      UnitWeapon* const weapon = mUnit->AiAttacker->GetWeapon(weaponIndex);
      if (!weapon || !weapon->mWeaponBlueprint) {
        continue;
      }

      if (weapon->mWeaponBlueprint->CountedProjectile == 0u) {
        continue;
      }
      if (!weapon->mProjectileBlueprint) {
        continue;
      }

      const bool isNukeWeapon = weapon->mWeaponBlueprint->NukeWeapon != 0u;
      const bool expectedNukeFlag = (slotIndex == ToSiloIndex(SILOTYPE_Nuke));
      if (isNukeWeapon != expectedNukeFlag) {
        continue;
      }

      slot.mWeapon = weapon;
      slot.mMaxStorageCount = weapon->mWeaponBlueprint->MaxProjectileStorage;
    }
  }

  if (mUnit) {
    mUnit->NeedSyncGameData = true;
  }
}

bool CAiSiloBuildImpl::SiloIsBusy(
  const ESiloType type
) const
{
  return !mSiloTypes.empty() && mSiloTypes.front() == type;
}

bool CAiSiloBuildImpl::SiloIsFull(
  const ESiloType type
) const
{
  const SSiloBuildInfo& slot = mSiloInfo[ToSiloIndex(type)];
  return (slot.mAmmo + SiloGetBuildCount(type)) >= slot.mMaxStorageCount;
}

std::int32_t CAiSiloBuildImpl::SiloGetBuildCount(
  const ESiloType type
) const
{
  std::int32_t count = 0;
  for (const ESiloType queued : mSiloTypes) {
    if (queued == type) {
      ++count;
    }
  }
  return count;
}

std::int32_t CAiSiloBuildImpl::SiloGetStorageCount(
  const ESiloType type
) const
{
  return mSiloInfo[ToSiloIndex(type)].mAmmo;
}

std::int32_t CAiSiloBuildImpl::SiloGetMaxStorageCount(
  const ESiloType type
) const
{
  return mSiloInfo[ToSiloIndex(type)].mMaxStorageCount;
}

void CAiSiloBuildImpl::SiloAdjustStorageCount(
  const ESiloType type,
  const std::int32_t delta
)
{
  mSiloInfo[ToSiloIndex(type)].mAmmo += delta;
  if (mUnit) {
    mUnit->NeedSyncGameData = true;
  }
}

bool CAiSiloBuildImpl::SiloAddBuild(
  const ESiloType type
)
{
  const UnitWeapon* const weapon = mSiloInfo[ToSiloIndex(type)].mWeapon;
  if (!weapon || weapon->mEnabled == 0u || SiloIsFull(type)) {
    return false;
  }

  if (mUnit) {
    mUnit->NeedSyncGameData = true;
  }

  mSiloTypes.push_back(type);
  return true;
}

/**
 * Banks an assisting builder's resources and converts them into fractional
 * build segments, capped at the segments still remaining.
 */
void CAiSiloBuildImpl::SiloAssistWithResource(
  const SEconValue& value
)
{
  // The patch instead advances by the smaller of the two banked/cost ratios
  // (`minss`), capped at the remaining segments, charges exactly that fraction
  // of the segment cost, and leaves the rest banked. Work progress is the *new*
  // segment count over the total. There is no mUnit null test.
  if (mState == SBS_Idle) {
    return;
  }

  mSegmentSpent.energy += value.energy;
  mSegmentSpent.mass += value.mass;

  const float energyRatio = mSegmentSpent.energy / mSegmentCost.energy;
  const float massRatio = mSegmentSpent.mass / mSegmentCost.mass;
  const float affordable = (energyRatio < massRatio) ? energyRatio : massRatio;
  const float remaining = mSegments - mCurSegments;
  // `comiss remaining, affordable` / `jbe`: unordered also takes `remaining`.
  const float advance = (remaining > affordable) ? affordable : remaining;

  const float energyCharged = mSegmentCost.energy * advance;
  const float massCharged = mSegmentCost.mass * advance;
  mCurSegments += advance;

  mUnit->mUnitVarDat.mResourcesSpent.ENERGY += energyCharged;
  mUnit->mUnitVarDat.mResourcesSpent.MASS += massCharged;
  mUnit->NoteBeatAccumulated(); // Added in our engine implementation, sim_UnitFlagLists
  mUnit->mUnitVarDat.mWorkProgress = mCurSegments / mSegments;

  mSegmentSpent.energy -= energyCharged;
  mSegmentSpent.mass -= massCharged;

  if (mCurSegments >= mSegments) {
    mState = SBS_Finish;
  }
}

void CAiSiloBuildImpl::SiloStopBuild()
{
  if (!mUnit) {
    return;
  }

  if (mUnit->IsAutoMode()) {
    mUnit->SetAutoMode(false);
    mUnit->mUnitVarDat.mRepeatQueue = true;
  }

  mUnit->NeedSyncGameData = true;

  if (mState == SBS_Prepare || mState == SBS_Active) {
    mUnit->mUnitVarDat.mMaintainenceCost.ENERGY = 0.0f;
    mUnit->mUnitVarDat.mMaintainenceCost.MASS = 0.0f;
  }

  moho::SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kSiloBuildingStateMask);
  mUnit->mUnitVarDat.mWorkProgress = 0.0f;
  mState = SBS_Idle;
  mSiloTypes.clear();
  mCurSegments = 0.0f;
}

void CAiSiloBuildImpl::SiloTick()
{
  if (!mUnit) {
    return;
  }

  if (mUnit->IsBeingBuilt() || mUnit->IsDead() || mUnit->DestroyQueued()) {
    return;
  }

  // The original stops here for a missile that is finished too: units that assist a paused launcher bring its missile
  // to 100 % (SiloAssistWithResource), and it was never loaded. It begins no other one before the launcher goes on.
  const bool finished = mState == SBS_Finish && moho::SCFA_IsSimFixActive(moho::EScfaSimFix::SiloLoadsWhilePaused);
  if (mUnit->mUnitVarDat.mIsPaused && !finished) {
    return;
  }

  switch (mState) {
  case SBS_Idle:
    if (!mSiloTypes.empty()) {
      mState = SBS_Prepare;
      return;
    }

    if (mUnit->IsAutoMode()) {
      for (int typeIndex = 0; typeIndex < 2; ++typeIndex) {
        if (SiloAddBuild(static_cast<ESiloType>(typeIndex))) {
          break;
        }
      }
    }
    return;

  case SBS_Prepare: {
    if (mSiloTypes.empty()) {
      mState = SBS_Idle;
      return;
    }

    const ESiloType queuedType = mSiloTypes.front();
    UnitWeapon* const queuedWeapon = mSiloInfo[ToSiloIndex(queuedType)].mWeapon;
    RProjectileBlueprint* const projectileBlueprint = queuedWeapon ? queuedWeapon->mProjectileBlueprint : nullptr;
    if (!queuedWeapon || !projectileBlueprint) {
      mSiloTypes.pop_front();
      mState = SBS_Idle;
      return;
    }

    const float buildRate = std::max(kSiloMinimumBuildRate, CallUnitNumericScript(mUnit, "GetEconomyBuildRate", 0.0f));
    const float energyAdj = CallUnitNumericScript(mUnit, "GetEnergyBuildAdjMod", 0.0f);
    const float massAdj = CallUnitNumericScript(mUnit, "GetMassBuildAdjMod", 0.0f);

    mSegments = (projectileBlueprint->Economy.BuildTime * 10.0f) / buildRate;
    mSegmentCost.energy = (projectileBlueprint->Economy.BuildCostEnergy * energyAdj) / mSegments;
    mSegmentCost.mass = (projectileBlueprint->Economy.BuildCostMass * massAdj) / mSegments;

    CEconomy* economy = nullptr;
    if (mUnit->ArmyRef) {
      economy = mUnit->ArmyRef->GetEconomy();
    }
    ReplaceEconomyRequestPointer(mRequest, CreateEconomyRequest(mSegmentCost, economy));

    mState = SBS_Active;
    mUnit->mUnitVarDat.mMaintainenceCost.ENERGY = mSegmentCost.energy;
    mUnit->mUnitVarDat.mMaintainenceCost.MASS = mSegmentCost.mass;
    moho::SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kSiloBuildingStateMask);
    DispatchWeaponCallback(mUnit, "OnSiloBuildStart", queuedWeapon);
    return;
  }

  case SBS_Active: {
    // The patch always takes whatever was granted and advances by the smaller
    // of the granted/cost ratios (`minss`), uncapped; work progress is the
    // *new* segment count over the total. mRequest is not null-tested.
    const SEconValue granted = TakeGrantedResourcesAndReset(mRequest);
    const float energyRatio = granted.energy / mSegmentCost.energy;
    const float massRatio = granted.mass / mSegmentCost.mass;
    const float advance = (energyRatio < massRatio) ? energyRatio : massRatio;

    mUnit->mUnitVarDat.mMaintainenceCost.ENERGY = mSegmentCost.energy;
    mUnit->mUnitVarDat.mMaintainenceCost.MASS = mSegmentCost.mass;
    mUnit->mUnitVarDat.mResourcesSpent.ENERGY += granted.energy;
    mUnit->mUnitVarDat.mResourcesSpent.MASS += granted.mass;
    mUnit->NoteBeatAccumulated(); // Added in our engine implementation, sim_UnitFlagLists
    mCurSegments += advance;
    mUnit->mUnitVarDat.mWorkProgress = mCurSegments / mSegments;

    if (mCurSegments >= mSegments) {
      mState = SBS_Finish;
    }
    return;
  }

  case SBS_Finish: {
    mUnit->mUnitVarDat.mMaintainenceCost.ENERGY = 0.0f;
    mUnit->mUnitVarDat.mMaintainenceCost.MASS = 0.0f;
    moho::SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kSiloBuildingStateMask);
    mUnit->mUnitVarDat.mWorkProgress = 0.0f;

    if (!mSiloTypes.empty()) {
      const ESiloType builtType = mSiloTypes.front();
      UnitWeapon* const builtWeapon = mSiloInfo[ToSiloIndex(builtType)].mWeapon;
      if (builtWeapon) {
        DispatchWeaponCallback(mUnit, "OnSiloBuildEnd", builtWeapon);
        DispatchWeaponCallback(mUnit, "OnNukeArmed", builtWeapon);
      }

      SiloAdjustStorageCount(builtType, 1);
      mSiloTypes.pop_front();
      mCurSegments = 0.0f;
    }

    mState = SBS_Idle;
    return;
  }

  default:
    return;
  }
}

namespace moho
{
  struct CAiSiloBuildImplConstruct : scfa::SerConstructHelper<CAiSiloBuildImpl>
  {};
} // namespace moho

namespace
{
  moho::CAiSiloBuildImplConstruct gCAiSiloBuildImplConstruct;
} // namespace

namespace moho
{
  struct CAiSiloBuildImplSerializer : scfa::SerSaveLoadHelper<CAiSiloBuildImpl>
  {};
} // namespace moho

namespace
{
  moho::CAiSiloBuildImplSerializer gCAiSiloBuildImplSerializer;
} // namespace

namespace moho
{
  struct SSiloBuildInfoSerializer : scfa::SerSaveLoadHelper<SSiloBuildInfo>
  {};
} // namespace moho

namespace
{
  moho::SSiloBuildInfoSerializer gSSiloBuildInfoSerializer;
} // namespace
