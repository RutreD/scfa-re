// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/core/UnitPrivate2.h"

#include <atomic>
#include "moho/sim/SimSharedField.h"

namespace
{
  /**
   * Copy-assigns one `fastvector_n<CmdId, 8>` command-id snapshot lane, preserving element order while reusing existing
   * storage when capacity allows.
   */
  void CopyUnitCommandSnapshotVector(
    scfa::fastvector_n<moho::CmdId, 8>& destination,
    const scfa::fastvector_n<moho::CmdId, 8>& source
  )
  {
    destination = source;
  }

  /**
   * Instantiates `scfa::core::FastVectorInline<T>::AssignFrom` per element type.
   */
  template <class T, std::size_t N>
  void CopyFastVectorN(
    scfa::fastvector_n<T, N>& destination,
    const scfa::fastvector_n<T, N>& source
  )
  {
    destination = source;
  }

  moho::UnitAttributes* CopyUnitAttributesSnapshot(
    moho::UnitAttributes* const destination,
    const moho::UnitAttributes* const source
  )
  {
    destination->blueprint = source->blueprint;
    destination->restrictionCategory.mUniverse = source->restrictionCategory.mUniverse;
    destination->restrictionCategory.mBits.mFirstWordIndex = source->restrictionCategory.mBits.mFirstWordIndex;

    destination->restrictionCategory.mBits.mWords = source->restrictionCategory.mBits.mWords;

    destination->spawnElevationOffset = source->spawnElevationOffset;
    destination->moveSpeedMult = source->moveSpeedMult;
    destination->accelerationMult = source->accelerationMult;
    destination->turnMult = source->turnMult;
    destination->breakOffTriggerMult = source->breakOffTriggerMult;
    destination->breakOffDistanceMult = source->breakOffDistanceMult;
    destination->consumptionPerSecondEnergy = source->consumptionPerSecondEnergy;
    destination->consumptionPerSecondMass = source->consumptionPerSecondMass;
    destination->productionPerSecondEnergy = source->productionPerSecondEnergy;
    destination->productionPerSecondMass = source->productionPerSecondMass;
    destination->buildRate = source->buildRate;
    destination->regenRate = source->regenRate;
    destination->commandCapsMask = source->commandCapsMask;
    destination->toggleCapsMask = source->toggleCapsMask;
    destination->mReclaimable = source->mReclaimable;
    destination->mCapturable = source->mCapturable;
    destination->unknown_006A = source->unknown_006A;
    destination->unknown_006B = source->unknown_006B;
    destination->unknown_006C = source->unknown_006C;
    return destination;
  }

  /**
   * Lazy reflected-type caches used by SSTIUnitVariableData::MemberDeserialize. EntId's distinct class RTTI is
   * represented by EntIdValue while runtime id fields retain their integer aliases.
   */
  [[nodiscard]] scfa::RType* CachedEntIdType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::RTypeOf<EntIdValue>();
    }
    return cached;
  }

  [[nodiscard]] scfa::RType* CachedUnitWeaponInfoVectorType()
  {
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::RTypeOf<scfa::fastvector<UnitWeaponInfo>>();
    }
    return cached;
  }
} // namespace

/**
 * Loads the full reflected unit variable-data payload from one archive in the serializer's field order.
 * mCommands/mBuildQueue are runtime command queues and are deliberately not serialized.
 */
void SSTIUnitVariableData::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};

  archive->Read(CachedEntIdType(), &mCreator, ownerRef);
  archive->ReadInt(&mCreationTick);
  archive->ReadBool(&mAutoMode);
  archive->ReadBool(&mAutoSurfaceMode);
  archive->ReadBool(&mIsBusy);
  archive->ReadFloat(&mFuelRatio);
  archive->ReadFloat(&mShieldRatio);
  archive->ReadInt(&mStunTicks);
  archive->ReadBool(&mIsPaused);
  archive->ReadBool(&mIsValidTarget);
  archive->ReadBool(&mRepeatQueue);
  // These enum values include reflected archive framing around the integer.
  EJobType jobType{};
  archive->Read(scfa::RTypeOf<EJobType>(), &jobType, ownerRef);
  mJobType = static_cast<int>(jobType);
  EFireState fireState{};
  archive->Read(scfa::RTypeOf<EFireState>(), &fireState, ownerRef);
  mFireState = static_cast<int>(fireState);
  archive->ReadFloat(&mWorkProgress);

  // Binary emits a 2-iteration, stride-4 interleaved loop over the tactical/
  // nuke silo-count pairs (reads cursor-8 / cursor / cursor+8 each
  // iteration). That yields the exact stream order below.
  archive->ReadInt(&mTacticalSiloBuildCount);
  archive->ReadInt(&mTacticalSiloStorageCount);
  archive->ReadInt(&mTacticalSiloMaxStorageCount);
  archive->ReadInt(&mNukeSiloBuildCount);
  archive->ReadInt(&mNukeSiloStorageCount);
  archive->ReadInt(&mNukeSiloMaxStorageCount);

  archive->Read(CachedEntIdType(), &mSelectionInheritorId, ownerRef);
  archive->ReadString(&mCustomName);

  archive->Read(scfa::RTypeOf<SEconValue>(), &mProduced, ownerRef);
  archive->Read(scfa::RTypeOf<SEconValue>(), &mResourcesSpent, ownerRef);
  archive->Read(scfa::RTypeOf<SEconValue>(), &mMaintainenceCost, ownerRef);

  archive->Read(CachedEntIdType(), &mFocusUnit, ownerRef);
  archive->Read(CachedEntIdType(), &mGuardedUnit, ownerRef);
  archive->Read(CachedEntIdType(), &mTargetBlip, ownerRef);

  archive->ReadPointerShared(&mPriorSharedPose, &ownerRef);
  archive->ReadPointerShared(&mSharedPose, &ownerRef);

  archive->Read(
    CachedUnitWeaponInfoVectorType(), static_cast<scfa::core::FastVectorInline<UnitWeaponInfo>*>(&mWeaponInfo), ownerRef
  );
  archive->Read(scfa::RTypeOf<UnitAttributes>(), &mAttributes, ownerRef);

  {
    int value{};
    archive->ReadInt(&value);
    mScriptbits = static_cast<decltype(mScriptbits)>(value);
  }
  {
    __int64 value{};
    archive->ReadInt64(&value);
    moho::SIM_SharedWrite(mUnitStates, static_cast<decltype(mUnitStates)>(value));
  }
  archive->ReadBool(&mDidRefresh);
  archive->ReadBool(&mOverchargePaused);
}

/**
 * Write mirror of MemberDeserialize. Emits the full reflected unit variable-data payload into one archive,
 * field-for-field and in the same order the deserializer reads.
 */
void SSTIUnitVariableData::MemberSerialize(
  scfa::WriteArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};

  archive->Write(CachedEntIdType(), &mCreator, ownerRef);
  archive->WriteInt(mCreationTick);
  archive->WriteBool(mAutoMode);
  archive->WriteBool(mAutoSurfaceMode);
  archive->WriteBool(mIsBusy);
  archive->WriteFloat(mFuelRatio);
  archive->WriteFloat(mShieldRatio);
  archive->WriteInt(mStunTicks);
  archive->WriteBool(mIsPaused);
  archive->WriteBool(mIsValidTarget);
  archive->WriteBool(mRepeatQueue);
  const EJobType jobType = static_cast<EJobType>(mJobType);
  archive->Write(scfa::RTypeOf<EJobType>(), &jobType, ownerRef);
  const EFireState fireState = static_cast<EFireState>(mFireState);
  archive->Write(scfa::RTypeOf<EFireState>(), &fireState, ownerRef);
  archive->WriteFloat(mWorkProgress);

  // The tactical/nuke silo-count pairs are interleaved: the stream order is
  // Build/Storage/Max for tactical, then the same three for nuke.
  archive->WriteInt(mTacticalSiloBuildCount);
  archive->WriteInt(mTacticalSiloStorageCount);
  archive->WriteInt(mTacticalSiloMaxStorageCount);
  archive->WriteInt(mNukeSiloBuildCount);
  archive->WriteInt(mNukeSiloStorageCount);
  archive->WriteInt(mNukeSiloMaxStorageCount);

  archive->Write(CachedEntIdType(), &mSelectionInheritorId, ownerRef);
  archive->WriteString(&mCustomName);

  archive->Write(scfa::RTypeOf<SEconValue>(), &mProduced, ownerRef);
  archive->Write(scfa::RTypeOf<SEconValue>(), &mResourcesSpent, ownerRef);
  archive->Write(scfa::RTypeOf<SEconValue>(), &mMaintainenceCost, ownerRef);

  archive->Write(CachedEntIdType(), &mFocusUnit, ownerRef);
  archive->Write(CachedEntIdType(), &mGuardedUnit, ownerRef);
  archive->Write(CachedEntIdType(), &mTargetBlip, ownerRef);

  // Two SHARED tracked animation-pose pointers: prior pose then current pose,
  // each wrapped via scfa::RRef_CAniPose and emitted through WriteRawPointer
  // with TrackedPointerState::Shared.
  scfa::RRef poseRef{};
  poseRef = scfa::MakeRRef<moho::CAniPose>(mPriorSharedPose.get());
  scfa::WriteRawPointer(archive, poseRef, scfa::TrackedPointerState::Shared, ownerRef);

  poseRef = scfa::MakeRRef<moho::CAniPose>(mSharedPose.get());
  scfa::WriteRawPointer(archive, poseRef, scfa::TrackedPointerState::Shared, ownerRef);

  archive->Write(
    CachedUnitWeaponInfoVectorType(),
    static_cast<const scfa::core::FastVectorInline<UnitWeaponInfo>*>(&mWeaponInfo),
    ownerRef
  );
  archive->Write(scfa::RTypeOf<UnitAttributes>(), &mAttributes, ownerRef);

  archive->WriteInt(static_cast<int>(mScriptbits));
  archive->WriteInt64(static_cast<std::int64_t>(mUnitStates));
  archive->WriteBool(mDidRefresh);
  archive->WriteBool(mOverchargePaused);
}

/**
 * Initializes one unit variable-data payload to default sim-sync values.
 */
#pragma clang diagnostic push
// Every initialiser is a constant or a copy, so the order changes nothing.
#pragma clang diagnostic ignored "-Wreorder-ctor"
SSTIUnitVariableData::SSTIUnitVariableData()
  : mCreator(static_cast<EntId>(0xF0000000u))
  , mCreationTick(0)
  , mAutoMode(false)
  , mAutoSurfaceMode(false)
  , mIsBusy(false)
  , mFuelRatio(-1.0f)
  , mShieldRatio(0.0f)
  , mStunTicks(0)
  , mIsPaused(false)
  , mIsValidTarget(true)
  , mRepeatQueue(false)
  , mJobType(0)
  , mFireState(0)
  , mWorkProgress(0.0f)
  , mTacticalSiloBuildCount(0)
  , mNukeSiloBuildCount(0)
  , mTacticalSiloStorageCount(0)
  , mNukeSiloStorageCount(0)
  , mTacticalSiloMaxStorageCount(0)
  , mNukeSiloMaxStorageCount(0)
  , mSelectionInheritorId(static_cast<EntId>(0xF0000000u))
  , mCustomName()
  , mProduced{0.0f, 0.0f}
  , mResourcesSpent{0.0f, 0.0f}
  , mMaintainenceCost{0.0f, 0.0f}
  , mFocusUnit(static_cast<EntId>(0xF0000000u))
  , mGuardedUnit(static_cast<EntId>(0xF0000000u))
  , mTargetBlip(static_cast<EntId>(0xF0000000u))
  , mPriorSharedPose()
  , mSharedPose()
  , mCommands()
  , mBuildQueue()
  , mWeaponInfo(0)
  , mAttributes{}
  , mScriptbits(0)
  , mUnitStates(0)
  , mDidRefresh(true)
  , mOverchargePaused(false)
#pragma clang diagnostic pop
{
  mCustomName.tidy(false, 0U);

  mAttributes.blueprint = nullptr;
  mAttributes.unknown_0004 = 0;
  mAttributes.spawnElevationOffset = std::numeric_limits<float>::infinity();
  mAttributes.moveSpeedMult = 1.0f;
  mAttributes.accelerationMult = 1.0f;
  mAttributes.turnMult = 1.0f;
  mAttributes.breakOffTriggerMult = 1.0f;
  mAttributes.breakOffDistanceMult = 1.0f;
  mAttributes.consumptionPerSecondEnergy = 0.0f;
  mAttributes.consumptionPerSecondMass = 0.0f;
  mAttributes.productionPerSecondEnergy = 0.0f;
  mAttributes.productionPerSecondMass = 0.0f;
  mAttributes.buildRate = 1.0f;
  mAttributes.regenRate = 0.0f;
  mAttributes.commandCapsMask = 0U;
  mAttributes.toggleCapsMask = 0U;
  mAttributes.mReclaimable = true;
  mAttributes.mCapturable = true;
  mAttributes.unknown_006A = 0;
  mAttributes.unknown_006B = 0;
  mAttributes.unknown_006C = 0U;
}

/**
 * Releases dynamic sync lanes through member dtors (`string`, `shared_ptr`, and fastvector_n payloads) and clears the
 * weapon-info fastvector lane back to inline storage.
 */
SSTIUnitVariableData::~SSTIUnitVariableData()
{
  mWeaponInfo.ResetStorageToInline();
}

SSTIUnitVariableData::SSTIUnitVariableData(
  const SUnfilled
)
  : mAutoMode(false)
  , mAutoSurfaceMode(false)
  , mIsBusy(false)
  , mIsPaused(false)
  , mIsValidTarget(true)
  , mRepeatQueue(false)
  , mWeaponInfo(0)
{
  mDidRefresh = true;
  mOverchargePaused = false;
  mAttributes.unknown_0004 = 0;
  mAttributes.mReclaimable = true;
  mAttributes.mCapturable = true;
}

SSTIUnitVariableData::SSTIUnitVariableData(
  const SSTIUnitVariableData& other
)
  : SSTIUnitVariableData(SUnfilled{})
{
  AssignFrom(other);
}

SSTIUnitVariableData& SSTIUnitVariableData::operator=(
  const SSTIUnitVariableData& other
)
{
  return AssignFrom(other);
}

/**
 * Copies one unit variable-data payload, including shared-pose and command/
 * build queue snapshots.
 */
SSTIUnitVariableData& SSTIUnitVariableData::AssignFrom(
  const SSTIUnitVariableData& other
)
{
  if (this == &other) {
    return *this;
  }

  mCreator = other.mCreator;
  mCreationTick = other.mCreationTick;
  mAutoMode = other.mAutoMode;
  mAutoSurfaceMode = other.mAutoSurfaceMode;
  mIsBusy = other.mIsBusy;
  mFuelRatio = other.mFuelRatio;
  mShieldRatio = other.mShieldRatio;
  mStunTicks = other.mStunTicks;
  mIsPaused = other.mIsPaused;
  mIsValidTarget = other.mIsValidTarget;
  mRepeatQueue = other.mRepeatQueue;
  mJobType = other.mJobType;
  mFireState = other.mFireState;
  mWorkProgress = other.mWorkProgress;
  mTacticalSiloBuildCount = other.mTacticalSiloBuildCount;
  mNukeSiloBuildCount = other.mNukeSiloBuildCount;
  mTacticalSiloStorageCount = other.mTacticalSiloStorageCount;
  mNukeSiloStorageCount = other.mNukeSiloStorageCount;
  mTacticalSiloMaxStorageCount = other.mTacticalSiloMaxStorageCount;
  mNukeSiloMaxStorageCount = other.mNukeSiloMaxStorageCount;
  mSelectionInheritorId = other.mSelectionInheritorId;
  mCustomName = other.mCustomName;
  mProduced = other.mProduced;
  mResourcesSpent = other.mResourcesSpent;
  mMaintainenceCost = other.mMaintainenceCost;
  mFocusUnit = other.mFocusUnit;
  mGuardedUnit = other.mGuardedUnit;
  mTargetBlip = other.mTargetBlip;
  mPriorSharedPose = other.mPriorSharedPose;
  mSharedPose = other.mSharedPose;
  CopyUnitCommandSnapshotVector(mCommands, other.mCommands);
  CopyUnitCommandSnapshotVector(mBuildQueue, other.mBuildQueue);
  CopyFastVectorN(mWeaponInfo, other.mWeaponInfo);
  (void)CopyUnitAttributesSnapshot(&mAttributes, &other.mAttributes);
  mScriptbits = other.mScriptbits;
  moho::SIM_SharedWrite(mUnitStates, other.mUnitStates);
  mDidRefresh = other.mDidRefresh;
  mOverchargePaused = other.mOverchargePaused;
  return *this;
}

#if SCFA_ARCH_64BIT
namespace moho
{
  bool sim_SyncUnitDelta = true;
  TConVar<bool> gTConVar_sim_SyncUnitDelta(
    "sim_SyncUnitDelta",
    "A unit whose name, orders, build queue, weapon infos, attributes, silo counts and linked ids did not change since "
    "its last whole sync record sends only the rest (same client state, 64-bit).",
    &sim_SyncUnitDelta
  );
  bool sim_SyncUnitDeltaCheck = false;
  TConVar<bool> gTConVar_sim_SyncUnitDeltaCheck(
    "sim_SyncUnitDeltaCheck",
    "Check for sim_SyncUnitDelta: logs every short unit record whose unsent members differ from the last whole one.",
    &sim_SyncUnitDeltaCheck
  );

  namespace
  {
    std::atomic<bool> sSyncUnitDeltaBlocked{false};
  }

  void BlockSyncUnitDelta() noexcept
  {
    sSyncUnitDeltaBlocked.store(true, std::memory_order_relaxed);
  }

  bool SyncUnitDeltaBlocked() noexcept
  {
    return sSyncUnitDeltaBlocked.load(std::memory_order_relaxed);
  }

  void SSTIUnitHotData::CaptureFrom(
    const SSTIUnitVariableData& data
  )
  {
    SIM_SharedWrite(mUnitStates, data.mUnitStates);
    mScriptbits = data.mScriptbits;
    mCreationTick = data.mCreationTick;
    mFuelRatio = data.mFuelRatio;
    mShieldRatio = data.mShieldRatio;
    mStunTicks = data.mStunTicks;
    mJobType = data.mJobType;
    mFireState = data.mFireState;
    mWorkProgress = data.mWorkProgress;
    mSelectionInheritorId = data.mSelectionInheritorId;
    mProduced = data.mProduced;
    mResourcesSpent = data.mResourcesSpent;
    mMaintainenceCost = data.mMaintainenceCost;
    mAutoMode = data.mAutoMode;
    mAutoSurfaceMode = data.mAutoSurfaceMode;
    mIsBusy = data.mIsBusy;
    mIsPaused = data.mIsPaused;
    mIsValidTarget = data.mIsValidTarget;
    mRepeatQueue = data.mRepeatQueue;
    mOverchargePaused = data.mOverchargePaused;
    mPriorSharedPose = data.mPriorSharedPose;
    mSharedPose = data.mSharedPose;
  }

  void SSTIUnitHotData::ApplyTo(
    SSTIUnitVariableData& data
  ) const
  {
    SIM_SharedWrite(data.mUnitStates, mUnitStates);
    data.mScriptbits = mScriptbits;
    data.mCreationTick = mCreationTick;
    data.mFuelRatio = mFuelRatio;
    data.mShieldRatio = mShieldRatio;
    data.mStunTicks = mStunTicks;
    data.mJobType = mJobType;
    data.mFireState = mFireState;
    data.mWorkProgress = mWorkProgress;
    data.mSelectionInheritorId = mSelectionInheritorId;
    data.mProduced = mProduced;
    data.mResourcesSpent = mResourcesSpent;
    data.mMaintainenceCost = mMaintainenceCost;
    data.mAutoMode = mAutoMode;
    data.mAutoSurfaceMode = mAutoSurfaceMode;
    data.mIsBusy = mIsBusy;
    data.mIsPaused = mIsPaused;
    data.mIsValidTarget = mIsValidTarget;
    data.mRepeatQueue = mRepeatQueue;
    data.mOverchargePaused = mOverchargePaused;
    data.mDidRefresh = false;
    data.mPriorSharedPose = mPriorSharedPose;
    data.mSharedPose = mSharedPose;
  }
} // namespace moho
#endif

void SSTIUnitVariableData::AssignHeapMembersFrom(
  const SSTIUnitVariableData& other
)
{
  mCustomName = other.mCustomName;
  CopyUnitCommandSnapshotVector(mCommands, other.mCommands);
  CopyUnitCommandSnapshotVector(mBuildQueue, other.mBuildQueue);
  CopyFastVectorN(mWeaponInfo, other.mWeaponInfo);
  EntityCategorySet& restriction = mAttributes.restrictionCategory;
  const EntityCategorySet& sourceRestriction = other.mAttributes.restrictionCategory;
  restriction.mUniverse = sourceRestriction.mUniverse;
  restriction.mBits.mFirstWordIndex = sourceRestriction.mBits.mFirstWordIndex;
  restriction.mBits.mWords = sourceRestriction.mBits.mWords;
}

void SSTIUnitVariableData::AssignInlineMembersFrom(
  const SSTIUnitVariableData& other
)
{
  mCreator = other.mCreator;
  mCreationTick = other.mCreationTick;
  mAutoMode = other.mAutoMode;
  mAutoSurfaceMode = other.mAutoSurfaceMode;
  mIsBusy = other.mIsBusy;
  mFuelRatio = other.mFuelRatio;
  mShieldRatio = other.mShieldRatio;
  mStunTicks = other.mStunTicks;
  mIsPaused = other.mIsPaused;
  mIsValidTarget = other.mIsValidTarget;
  mRepeatQueue = other.mRepeatQueue;
  mJobType = other.mJobType;
  mFireState = other.mFireState;
  mWorkProgress = other.mWorkProgress;
  mTacticalSiloBuildCount = other.mTacticalSiloBuildCount;
  mNukeSiloBuildCount = other.mNukeSiloBuildCount;
  mTacticalSiloStorageCount = other.mTacticalSiloStorageCount;
  mNukeSiloStorageCount = other.mNukeSiloStorageCount;
  mTacticalSiloMaxStorageCount = other.mTacticalSiloMaxStorageCount;
  mNukeSiloMaxStorageCount = other.mNukeSiloMaxStorageCount;
  mSelectionInheritorId = other.mSelectionInheritorId;
  mProduced = other.mProduced;
  mResourcesSpent = other.mResourcesSpent;
  mMaintainenceCost = other.mMaintainenceCost;
  mFocusUnit = other.mFocusUnit;
  mGuardedUnit = other.mGuardedUnit;
  mTargetBlip = other.mTargetBlip;
  mPriorSharedPose = other.mPriorSharedPose;
  mSharedPose = other.mSharedPose;

  // CopyUnitAttributesSnapshot without the restriction category (AssignHeapMembersFrom's).
  UnitAttributes& attributes = mAttributes;
  const UnitAttributes& source = other.mAttributes;
  attributes.blueprint = source.blueprint;
  attributes.spawnElevationOffset = source.spawnElevationOffset;
  attributes.moveSpeedMult = source.moveSpeedMult;
  attributes.accelerationMult = source.accelerationMult;
  attributes.turnMult = source.turnMult;
  attributes.breakOffTriggerMult = source.breakOffTriggerMult;
  attributes.breakOffDistanceMult = source.breakOffDistanceMult;
  attributes.consumptionPerSecondEnergy = source.consumptionPerSecondEnergy;
  attributes.consumptionPerSecondMass = source.consumptionPerSecondMass;
  attributes.productionPerSecondEnergy = source.productionPerSecondEnergy;
  attributes.productionPerSecondMass = source.productionPerSecondMass;
  attributes.buildRate = source.buildRate;
  attributes.regenRate = source.regenRate;
  attributes.commandCapsMask = source.commandCapsMask;
  attributes.toggleCapsMask = source.toggleCapsMask;
  attributes.mReclaimable = source.mReclaimable;
  attributes.mCapturable = source.mCapturable;
  attributes.unknown_006A = source.unknown_006A;
  attributes.unknown_006B = source.unknown_006B;
  attributes.unknown_006C = source.unknown_006C;

  mScriptbits = other.mScriptbits;
  SIM_SharedWrite(mUnitStates, other.mUnitStates);
  mDidRefresh = other.mDidRefresh;
  mOverchargePaused = other.mOverchargePaused;
}

/**
 * FAF build: always returns 1.0f.
 */
float Unit::CalcTransportLoadFactor() const
{
  return 1.0f;
}

/**
 * Reads tracked owned `CEconomyEvent*` lanes until a null terminator is read, unlinking each loaded event node from its
 * prior ring and linking it into this unit's event-list head.
 */
void Unit::SerEconomyEvents(
  scfa::ReadArchive& archive,
  const int
)
{
  CEconomyEvent* economyEvent = nullptr;
  scfa::RRef ownerRef{};
  archive.ReadPointerOwned(&economyEvent, &ownerRef);

  while (economyEvent != nullptr) {
    mEconomyEventListHead.push_back(economyEvent);
#if SCFA_ARCH_64BIT
    NoteEconomyEvent(); // sim_EconomyEventHint
#endif
    economyEvent = nullptr;
    ownerRef = scfa::RRef{};
    archive.ReadPointerOwned(&economyEvent, &ownerRef);
  }
}

/**
 * Serializes unit-owned economy-event pointer lanes as tracked owned pointers,
 * then writes a null terminator pointer lane.
 */
void Unit::SerEconomyEvents(
  scfa::WriteArchive& archive,
  const int
) const
{
  for (auto* node = mEconomyEventListHead.mNext; node != &mEconomyEventListHead; node = node->mNext) {
    scfa::RRef eventOwnerRef{};
    archive.WritePointer<moho::CEconomyEvent>(node->Get(), scfa::TrackedPointerState::Owned, eventOwnerRef);
  }

  scfa::RRef tailOwnerRef{};
  archive.WritePointer<moho::CEconomyEvent*>(nullptr, scfa::TrackedPointerState::Owned, tailOwnerRef);
}
namespace moho
{
  namespace
  {
    /**
     * Reflection type-descriptor cache used by the runtime `Unit` member serializer pair.
     */
    template <class TReflected>
    [[nodiscard]] scfa::RType* ResolveUnitSerializerType()
    {
      static scfa::RType* sType = nullptr;
      if (!sType) {
        sType = scfa::LookupRType(typeid(TReflected));
      }
      return sType;
    }

  } // namespace

  /**
   * Serializes every runtime `Unit` state lane, in declaration order, into the write archive: the `Entity` base
   * sub-object, the constant/variable unit data payloads.
   */
  void Unit::MemberSerialize(
    scfa::WriteArchive* const archive,
    const int version
  )
  {
    if (version < 1) {
      throw scfa::SerializationError("unrecognized version");
    }

    const scfa::RRef ownerRef{};
    const scfa::RRef unowned{};

    // Entity base sub-object.
    archive->Write(ResolveUnitSerializerType<Entity>(), static_cast<const Entity*>(this), ownerRef);

    // Constant / variable unit-data payloads.
    archive->Write(ResolveUnitSerializerType<SSTIUnitConstantData>(), &mConstDat, ownerRef);
    archive->Write(ResolveUnitSerializerType<SSTIUnitVariableData>(), &VarDat(), ownerRef);

    // Owned AI / motion / command sidecar pointers (tracked OWNED lanes).
    {
      archive->WritePointer<moho::IAiSteering>(AiSteering, scfa::TrackedPointerState::Owned, unowned);
    }
    {
      archive->WritePointer<moho::CUnitMotion>(UnitMotion, scfa::TrackedPointerState::Owned, unowned);
    }
    {
      archive->WritePointer<moho::CUnitCommandQueue>(CommandQueue, scfa::TrackedPointerState::Owned, unowned);
    }

    // Weak-reference lanes.
    archive->Write(ResolveUnitSerializerType<WeakPtr<Unit>>(), &CreatorRef, ownerRef);
    archive->Write(ResolveUnitSerializerType<WeakPtr<Unit>>(), &TransportedByRef, ownerRef);
    archive->Write(ResolveUnitSerializerType<WeakPtr<Unit>>(), &AssignedTransportRef, ownerRef);
    archive->Write(ResolveUnitSerializerType<WeakPtr<Entity>>(), &FocusEntityRef, ownerRef);
    archive->Write(ResolveUnitSerializerType<WeakPtr<Entity>>(), &TargetBlipEntityRef, ownerRef);
    archive->Write(ResolveUnitSerializerType<WeakPtr<Unit>>(), &GuardedUnitRef, ownerRef);

    // Guarded-position vector and guarded-by unit set.
    archive->Write(ResolveUnitSerializerType<moho::math::Vector3f>(), &GuardedPos, ownerRef);
    archive->Write(ResolveUnitSerializerType<EntitySetTemplate<Unit>>(), &GuardedByList, ownerRef);

    // Owned formation instance.
    {
      scfa::RRef ref{};
      scfa::RRef_IFormationInstance(&ref, GuardFormation);
      scfa::WriteRawPointer(archive, ref, scfa::TrackedPointerState::Owned, unowned);
    }

    archive->WriteBool(mNeedsKillCleanup);
    archive->WriteInt(mCreationTick);

    // Owned extra economy storage.
    {
      archive->WritePointer<moho::CEconStorage>(mExtraStorage, scfa::TrackedPointerState::Owned, unowned);
    }

    archive->WriteInt(PriorityBoost);

    // Owned consumption (upkeep) request.
    {
      archive->WritePointer<moho::CEconRequest>(mConsumptionData, scfa::TrackedPointerState::Owned, unowned);
    }

    archive->WriteBool(ConsumptionActive);
    archive->WriteBool(ProductionActive);
    archive->WriteFloat(ResourceConsumed);

    // Owned animation actor.
    {
      archive->WritePointer<moho::CAniActor>(AniActor, scfa::TrackedPointerState::Owned, unowned);
    }

    // Owned AI implementation lanes.
    {
      archive->WritePointer<moho::IAiAttacker>(AiAttacker, scfa::TrackedPointerState::Owned, unowned);
    }
    {
      archive->WritePointer<moho::IAiCommandDispatch>(AiCommandDispatch, scfa::TrackedPointerState::Owned, unowned);
    }
    {
      archive->WritePointer<moho::IAiNavigator>(AiNavigator, scfa::TrackedPointerState::Owned, unowned);
    }
    {
      archive->WritePointer<moho::IAiBuilder>(AiBuilder, scfa::TrackedPointerState::Owned, unowned);
    }
    {
      archive->WritePointer<moho::IAiSiloBuild>(AiSiloBuild, scfa::TrackedPointerState::Owned, unowned);
    }
    {
      archive->WritePointer<moho::IAiTransport>(AiTransport, scfa::TrackedPointerState::Owned, unowned);
    }

    archive->WriteBool(FootprintDown);
    archive->WriteFloat(TransportLoadFactor);

    // Armor-multiplier map (`std::map<std::string,float>` reflection lane).
    archive->Write(ResolveUnitSerializerType<std::map<std::string, float>>(), &ArmorMultipliers, ownerRef);

    // Owned economy-event pointer list terminated by a null lane.
    SerEconomyEvents(*archive, version);

    archive->WriteUByte(CurrentTerrainType);
    archive->WriteBool(mDebugAIStates);

    archive->Write(ResolveUnitSerializerType<SInfoCache>(), &mInfoCache, ownerRef);
    archive->Write(ResolveUnitSerializerType<scfa::Rect2i>(), &mReservedOgridRect, ownerRef);
    archive->Write(ResolveUnitSerializerType<scfa::fastvector<WeakPtr<Entity>>>(), &mBlipsInRange, ownerRef);

    archive->WriteUInt(static_cast<unsigned int>(mBlipLastUpdateTick));
    archive->WriteBool(mIsNotPod);
    archive->WriteBool(mIsEngineer);
    archive->WriteBool(mIsNaval);
    archive->WriteBool(mIsAir);
    archive->WriteBool(mIsMelee);
    archive->WriteBool(mUsesGridBasedMotion);
    archive->WriteInt(CaptorCount);

    archive->Write(ResolveUnitSerializerType<scfa::fastvector<ReconBlip*>>(), &mReconBlips, ownerRef);

    // A keyframe keeps the published ids as they stand: refreshing them on load would replace one of
    // a creator that is gone, or a command that has ended, which the game keeps publishing until the
    // unit next changes.
    if (gSimExactArchive.load()) {
      archive->WriteBool(NeedSyncGameData);
      SSTIUnitVariableData& published = VarDat();
      for (const scfa::fastvector_n<CmdId, 8>* const ids : {&published.mCommands, &published.mBuildQueue}) {
        archive->WriteInt(static_cast<int>(ids->size()));
        for (const CmdId id : *ids) {
          archive->WriteInt(static_cast<int>(id));
        }
      }
      archive->WriteBool(CommandQueue != nullptr && CommandQueue->mNeedsRefresh);
      archive->WriteBool(AiBuilder != nullptr && AiBuilder->BuilderIsFactoryQueueDirty());
    }
  }

  /**
   * Mirror of `MemberSerialize`: reads every runtime `Unit` state lane back in declaration order, destroying any
   * pre-existing owned sidecar object as each owned pointer lane is replaced.
   */
  void Unit::MemberDeserialize(
    scfa::ReadArchive* const archive,
    const int version
  )
  {
    if (version < 1) {
      throw scfa::SerializationError("unrecognized version");
    }

    const scfa::RRef ownerRef{};

    // Entity base sub-object.
    archive->Read(ResolveUnitSerializerType<Entity>(), static_cast<Entity*>(this), ownerRef);

    // Constant / variable unit-data payloads.
    archive->Read(ResolveUnitSerializerType<SSTIUnitConstantData>(), &mConstDat, ownerRef);
    archive->Read(ResolveUnitSerializerType<SSTIUnitVariableData>(), &VarDat(), ownerRef);

    // Steering: read new owned pointer, swap in, release prior instance.
    {
      IAiSteering* steering = nullptr;
      archive->ReadPointerOwned(&steering, &ownerRef);
      IAiSteering* const prior = AiSteering;
      AiSteering = steering;
      delete prior;
    }

    // Unit motion.
    {
      CUnitMotion* motion = nullptr;
      archive->ReadPointerOwned(&motion, &ownerRef);
      CUnitMotion* const prior = UnitMotion;
      UnitMotion = motion;
      delete prior;
    }

    // Command queue.
    {
      CUnitCommandQueue* queue = nullptr;
      archive->ReadPointerOwned(&queue, &ownerRef);
      CUnitCommandQueue* const prior = CommandQueue;
      CommandQueue = queue;
      delete prior;
    }

    // Weak-reference lanes.
    archive->Read(ResolveUnitSerializerType<WeakPtr<Unit>>(), &CreatorRef, ownerRef);
    archive->Read(ResolveUnitSerializerType<WeakPtr<Unit>>(), &TransportedByRef, ownerRef);
    archive->Read(ResolveUnitSerializerType<WeakPtr<Unit>>(), &AssignedTransportRef, ownerRef);
    archive->Read(ResolveUnitSerializerType<WeakPtr<Entity>>(), &FocusEntityRef, ownerRef);
    archive->Read(ResolveUnitSerializerType<WeakPtr<Entity>>(), &TargetBlipEntityRef, ownerRef);
    archive->Read(ResolveUnitSerializerType<WeakPtr<Unit>>(), &GuardedUnitRef, ownerRef);

    // Guarded-position vector and guarded-by unit set.
    archive->Read(ResolveUnitSerializerType<moho::math::Vector3f>(), &GuardedPos, ownerRef);
    archive->Read(ResolveUnitSerializerType<EntitySetTemplate<Unit>>(), &GuardedByList, ownerRef);
#if SCFA_ARCH_64BIT
    mGuardedByHint = 1u; // sim_HotHints
#endif

    // Formation instance (deleted through the reflection deleting-destructor slot).
    {
      IFormationInstance* formation = nullptr;
      archive->ReadPointerOwned(&formation, &ownerRef);
      IFormationInstance* const prior = GuardFormation;
      GuardFormation = static_cast<CAiFormationInstance*>(formation);
      delete prior;
    }

    archive->ReadBool(&mNeedsKillCleanup);
    archive->ReadInt(&mCreationTick);

    // Extra economy storage: detach from its economy then free raw storage.
    {
      CEconStorage* storage = nullptr;
      archive->ReadPointerOwned(&storage, &ownerRef);
      CEconStorage* const prior = mExtraStorage;
      mExtraStorage = storage;
      if (prior) {
        if (prior->mEconomy) {
          prior->Chng(-1);
        }
        ::operator delete(prior);
      }
    }

    archive->ReadInt(&PriorityBoost);

    // Consumption (upkeep) request: unlink its intrusive node then free storage.
    {
      CEconRequest* request = nullptr;
      archive->ReadPointerOwned(&request, &ownerRef);
      CEconRequest* const prior = mConsumptionData;
      mConsumptionData = request;
      if (prior) {
        prior->mNode.ListUnlink();
        ::operator delete(prior);
      }
    }

    archive->ReadBool(&ConsumptionActive);
    archive->ReadBool(&ProductionActive);
    archive->ReadFloat(&ResourceConsumed);

    // Animation actor.
    {
      CAniActor* actor = nullptr;
      archive->ReadPointerOwned(&actor, &ownerRef);
      CAniActor* const prior = AniActor;
      AniActor = actor;
      delete prior;
    }

    // AI implementation lanes.
    {
      IAiAttacker* attacker = nullptr;
      archive->ReadPointerOwned(&attacker, &ownerRef);
      CAiAttackerImpl* const prior = AiAttacker;
      AiAttacker = static_cast<CAiAttackerImpl*>(attacker);
      delete prior;
    }
    {
      IAiCommandDispatch* dispatch = nullptr;
      archive->ReadPointerOwned(&dispatch, &ownerRef);
      IAiCommandDispatchImpl* const prior = AiCommandDispatch;
      AiCommandDispatch = static_cast<IAiCommandDispatchImpl*>(dispatch);
      delete prior;
    }
    {
      IAiNavigator* navigator = nullptr;
      archive->ReadPointerOwned(&navigator, &ownerRef);
      IAiNavigator* const prior = AiNavigator;
      AiNavigator = navigator;
      delete prior;
    }
    {
      IAiBuilder* builder = nullptr;
      archive->ReadPointerOwned(&builder, &ownerRef);
      IAiBuilder* const prior = AiBuilder;
      AiBuilder = builder;
      delete prior;
    }
    {
      IAiSiloBuild* siloBuild = nullptr;
      archive->ReadPointerOwned(&siloBuild, &ownerRef);
      CAiSiloBuildImpl* const prior = AiSiloBuild;
      AiSiloBuild = static_cast<CAiSiloBuildImpl*>(siloBuild);
      delete prior;
    }
    {
      IAiTransport* transport = nullptr;
      archive->ReadPointerOwned(&transport, &ownerRef);
      IAiTransport* const prior = AiTransport;
      AiTransport = transport;
      delete prior;
    }

    archive->ReadBool(&FootprintDown);
    archive->ReadFloat(&TransportLoadFactor);

    // Armor-multiplier map (`std::map<std::string,float>` reflection lane).
    archive->Read(ResolveUnitSerializerType<std::map<std::string, float>>(), &ArmorMultipliers, ownerRef);

    // Owned economy-event pointer list terminated by a null lane.
    SerEconomyEvents(*archive, version);

    archive->ReadUByte(&CurrentTerrainType);
    archive->ReadBool(&mDebugAIStates);

    archive->Read(ResolveUnitSerializerType<SInfoCache>(), &mInfoCache, ownerRef);
    archive->Read(ResolveUnitSerializerType<scfa::Rect2i>(), &mReservedOgridRect, ownerRef);
    archive->Read(ResolveUnitSerializerType<scfa::fastvector<WeakPtr<Entity>>>(), &mBlipsInRange, ownerRef);

    {
      unsigned int value{};
      archive->ReadUInt(&value);
      mBlipLastUpdateTick = static_cast<decltype(mBlipLastUpdateTick)>(value);
    }
    archive->ReadBool(&mIsNotPod);
    archive->ReadBool(&mIsEngineer);
    archive->ReadBool(&mIsNaval);
    archive->ReadBool(&mIsAir);
    archive->ReadBool(&mIsMelee);
    archive->ReadBool(&mUsesGridBasedMotion);
    archive->ReadInt(&CaptorCount);

    archive->Read(ResolveUnitSerializerType<scfa::fastvector<ReconBlip*>>(), &mReconBlips, ownerRef);

    bool needSyncGameData = true;
    if (gSimExactArchive.load()) {
      archive->ReadBool(&needSyncGameData); // see MemberSerialize
      SSTIUnitVariableData& published = VarDat();
      for (scfa::fastvector_n<CmdId, 8>* const ids : {&published.mCommands, &published.mBuildQueue}) {
        int count = 0;
        archive->ReadInt(&count);
        ids->ResetStorageToInline();
        for (int index = 0; index < count; ++index) {
          int id = 0;
          archive->ReadInt(&id);
          ids->push_back(static_cast<CmdId>(id));
        }
      }
      bool queueRefresh = false;
      archive->ReadBool(&queueRefresh);
      if (CommandQueue != nullptr) {
        CommandQueue->mNeedsRefresh = queueRefresh;
      }
      bool factoryDirty = false;
      archive->ReadBool(&factoryDirty);
      if (AiBuilder != nullptr) {
        AiBuilder->BuilderSetFactoryQueueDirty(factoryDirty);
      }
#if SCFA_ARCH_64BIT
      mQueueHint = 15u; // Added in our engine implementation (sim_QueueHint, sim_EconomyEventHint): a loaded unit
                        // starts like a new one
#endif
    }

    // Post-load fixups: re-occupy ground, re-mark the occupation rect on the
    // O-grid when it is non-degenerate, then refresh collision when present.
    if (FootprintDown) {
      ExecuteOccupyGround();
    }

    if (!IsCollisionRectEquivalentToZero(mReservedOgridRect)) {
      if (SimulationRef && SimulationRef->mOGrid) {
        SimulationRef->mOGrid->OccupyRect(mReservedOgridRect);
      }
    }

    NeedSyncGameData = needSyncGameData;

    if (CollisionExtents) {
      UpdateCollision();
    }
  }
} // namespace moho
