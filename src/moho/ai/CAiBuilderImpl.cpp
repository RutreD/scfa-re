// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiBuilderImpl.h"

#include <utility>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <map>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "legacy/containers/Vector.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/SerializationError.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/containers/BVSet.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityDb.h"
#include "moho/math/QuaternionMath.h"
#include "moho/render/camera/VTransform.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/Sim.h"
#include "moho/sim/STIMap.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/UnitTickStamps.h"

using namespace moho;

namespace
{
  using RebuildMapStorage = std::map<unsigned int, const RUnitBlueprint*>;
  using FactoryCommandQueueStorage = fa::vector<WeakPtr<CUnitCommand>>;

  [[nodiscard]] scfa::RType* CachedRebuildMapType()
  {
    static scfa::RType* type = nullptr;
    if (!type) {
      type = scfa::LookupRType(typeid(RebuildMapStorage));
      if (!type) {
        type = scfa::REF_FindFirstTypeNamed(
          {"std::map<unsigned int,Moho::RUnitBlueprint const *>", "map<unsigned int,Moho::RUnitBlueprint const *>"}
        );
      }
    }
    return type;
  }

  [[nodiscard]] scfa::RType* CachedFactoryCommandQueueType()
  {
    static scfa::RType* type = nullptr;
    if (!type) {
      type = scfa::LookupRType(typeid(FactoryCommandQueueStorage));
      if (!type) {
        type = scfa::REF_FindFirstTypeNamed(
          {"std::vector<Moho::WeakPtr<Moho::CUnitCommand>>", "vector<WeakPtr<CUnitCommand>>"}
        );
      }
    }
    return type;
  }

  [[nodiscard]] scfa::RRef MakeUnitRef(
    Unit* unit
  )
  {
    scfa::RRef out{};
    scfa::RType* const staticType = scfa::RTypeOf<Unit>();
    out.mObj = nullptr;
    out.mType = staticType;
    if (!unit || !staticType) {
      out.mObj = unit;
      return out;
    }

    scfa::RType* dynamicType = staticType;
    try {
      dynamicType = scfa::LookupRType(typeid(*unit));
    } catch (...) {
      dynamicType = staticType;
    }

    std::int32_t baseOffset = 0;
    const bool isDerived = dynamicType != nullptr && dynamicType->IsDerivedFrom(staticType, &baseOffset);
    if (!isDerived) {
      out.mObj = unit;
      out.mType = dynamicType ? dynamicType : staticType;
      return out;
    }

    out.mObj = scfa::CompleteObject(unit, baseOffset);
    out.mType = dynamicType;
    return out;
  }

  [[nodiscard]] Unit* ReadPointerUnit(
    scfa::ReadArchive* const archive,
    const scfa::RRef& ownerRef
  )
  {
    if (!archive) {
      return nullptr;
    }

    const scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    scfa::RType* const expectedType = scfa::RTypeOf<Unit>();
    if (!expectedType || !tracked.type) {
      return static_cast<Unit*>(tracked.object);
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;

    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, expectedType);
    if (upcast.mObj) {
      return static_cast<Unit*>(upcast.mObj);
    }

    const char* const expected = expectedType->GetName();
    const char* const actual = source.GetTypeName();
    const fa::string message = scfa::STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expected ? expected : "Unit",
      actual ? actual : "null"
    );
    throw scfa::SerializationError(message.c_str());
  }

  void WritePointerUnit(
    scfa::WriteArchive* const archive,
    Unit* const unit,
    const scfa::RRef& ownerRef
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef objectRef = MakeUnitRef(unit);
    scfa::WriteRawPointer(archive, objectRef, scfa::TrackedPointerState::Unowned, ownerRef);
  }

  [[nodiscard]] std::uint32_t EncodeRebuildKey(
    const SOCellPos& cellPos
  ) noexcept
  {
    const int x = static_cast<int>(cellPos.x);
    const int z = static_cast<int>(cellPos.z);
    return static_cast<std::uint32_t>(x * 10000 + z);
  }

  [[nodiscard]] SOCellPos DecodeRebuildKey(
    const std::uint32_t key
  ) noexcept
  {
    const int signedKey = static_cast<std::int32_t>(key);
    SOCellPos cellPos{};
    cellPos.x = static_cast<std::int16_t>(signedKey / 10000);
    cellPos.z = static_cast<std::int16_t>(signedKey % 10000);
    return cellPos;
  }

  [[nodiscard]] bool HasSeabedOccupancy(
    const SFootprint& footprint
  ) noexcept
  {
    const auto mask = std::to_underlying(footprint.mOccupancyCaps);
    return (mask & std::to_underlying(EOccupancyCaps::OC_SEABED)) != 0u;
  }

  [[nodiscard]] bool IsTransportTargetEntityAllowed(
    const Entity* entity
  )
  {
    if (!entity) {
      return false;
    }

    return entity->IsInCategory("FERRYBEACON") || entity->IsInCategory("TRANSPORTATION") ||
      entity->IsInCategory("AIRSTAGINGPLATFORM");
  }

} // namespace

scfa::RType* CAiBuilderImpl::sType = nullptr;

CAiBuilderImpl::CAiBuilderImpl()
  : mOwnerUnit(nullptr)
  , mIsFactory(0)
  , mIsOnTarget(1)
  , mFactoryQueueDirty(1)
  , mAimTarget(moho::math::Vector3f::Zero())
  , mRebuildStructures{}
  , mFactoryCommands()
{}

CAiBuilderImpl::CAiBuilderImpl(
  Unit* const unit
)
  : mOwnerUnit(unit)
  , mIsFactory(0)
  , mIsOnTarget(1)
  , mFactoryQueueDirty(0)
  , mAimTarget(moho::math::Vector3f::Zero())
  , mRebuildStructures{}
  , mFactoryCommands()
{}

CAiBuilderImpl::~CAiBuilderImpl()
{
  BuilderClearFactoryCommandQueue();
  // `mRebuildStructures`' teardown is `~map()`, which MSVC emits for the member.
}

/**
 * Reads builder runtime state from archive lanes and marks the command queue
 * dirty for post-load revalidation.
 */
void CAiBuilderImpl::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  mOwnerUnit = ReadPointerUnit(archive, owner);

  bool value = false;
  archive->ReadBool(&value);
  mIsFactory = value ? 1u : 0u;
  archive->ReadBool(&value);
  mIsOnTarget = value ? 1u : 0u;

  if (scfa::RType* const vector3Type = scfa::RTypeOf<moho::math::Vector3f>()) {
    archive->Read(vector3Type, &mAimTarget, owner);
  }

  if (scfa::RType* const rebuildMapType = CachedRebuildMapType()) {
    archive->Read(rebuildMapType, &mRebuildStructures, owner);
  }

  if (scfa::RType* const commandQueueType = CachedFactoryCommandQueueType()) {
    archive->Read(commandQueueType, &mFactoryCommands, owner);
  }

  MarkFactoryQueueDirty();
}

// `CAiBuilderImplSerializer::Deserialize` (CAiBuilderImplSerializer.cpp, wired
// via that class's ctor) already calls `CAiBuilderImpl::MemberDeserialize`
// directly.

/**
 * Writes builder runtime state to archive lanes.
 */
void CAiBuilderImpl::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  WritePointerUnit(archive, mOwnerUnit, owner);
  archive->WriteBool(mIsFactory != 0u);
  archive->WriteBool(mIsOnTarget != 0u);

  if (scfa::RType* const vector3Type = scfa::RTypeOf<moho::math::Vector3f>()) {
    archive->Write(vector3Type, &mAimTarget, owner);
  }

  if (scfa::RType* const rebuildMapType = CachedRebuildMapType()) {
    archive->Write(rebuildMapType, &mRebuildStructures, owner);
  }

  if (scfa::RType* const commandQueueType = CachedFactoryCommandQueueType()) {
    archive->Write(commandQueueType, &mFactoryCommands, owner);
  }
}

bool CAiBuilderImpl::BuilderIsFactory() const
{
  return mIsFactory != 0;
}

void CAiBuilderImpl::BuilderSetIsFactory(
  const bool isFactory
)
{
  mIsFactory = static_cast<std::uint8_t>(isFactory);
}

/**
 * `QuatToMatrix` pre-doubles one factor of each product instead, which rounds
 * differently once a product is denormal.
 */
void CAiBuilderImpl::BuilderSetUpInitialRally()
{
  if (!mOwnerUnit || !mOwnerUnit->SimulationRef) {
    return;
  }

  const RUnitBlueprint* const blueprint = mOwnerUnit->GetBlueprint();
  if (!blueprint) {
    return;
  }

  const VTransform& transform = mOwnerUnit->GetTransform();
  const moho::math::Quaternionf& q = transform.orient_;
  const moho::math::Vector3f forward = QuatForwardAxis(q);
  const moho::math::Vector3f right{
    1.0f - (((q.z * q.z) + (q.y * q.y)) * 2.0f),
    ((q.y * q.x) + (q.z * q.w)) * 2.0f,
    ((q.z * q.x) - (q.y * q.w)) * 2.0f,
  };
  const moho::math::Vector3f rotatedRally =
    (forward * blueprint->Economy.InitialRallyZ) + (right * blueprint->Economy.InitialRallyX);
  const moho::math::Vector3f rallyWorldPos = transform.pos_ + rotatedRally;

  // Sim-internal issue, not the ICommandSink one. Routing it through
  // `Sim::IssueFactoryCommand` instead put it behind `ValidateNewCommandId`,
  // which reads the network command id this payload never carries: the rally
  // point was rejected every time with "ignoring issue of cmd id 0xffffffff ...
  // the id's source (255) is wrong (should be 0)", so a new factory came up
  // with no rally point at all.
  EntitySetTemplate<Unit> factorySet{};
  (void)factorySet.Add(mOwnerUnit);

  SSTICommandIssueData issueData(EUnitCommandType::UNITCOMMAND_Move);
  issueData.mTarget.mType = EAiTargetType::AITARGET_Ground;
  issueData.mTarget.mEntityId = 0xF0000000u;
  issueData.mTarget.mPos = rallyWorldPos;

  (void)IssueFactoryCommandToSelectedUnits(mOwnerUnit->SimulationRef, factorySet, issueData, true);
  MarkFactoryQueueDirty();
}

/**
 * Drops queued transport-load orders whose target is no longer something a factory can ferry to (a ferry beacon, a
 * transport or an air staging platform), then re-rallies when the queue is left empty.
 */
void CAiBuilderImpl::BuilderValidateFactoryCommandQueue()
{
  if (mIsFactory == 0) {
    return;
  }

  for (WeakPtr<CUnitCommand>* it = mFactoryCommands.begin(); it != mFactoryCommands.end();) {
    CUnitCommand* const command = it->GetObjectPtr();
    if (command == nullptr) {
      continue;
    }

    if (
      command->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_TransportLoadUnits &&
      !IsTransportTargetEntityAllowed(command->mTarget.targetEntity.GetObjectPtr())
    ) {
      command->RemoveUnit(mOwnerUnit);
      it = mFactoryCommands.erase(it);
      MarkFactoryQueueDirty();
      continue;
    }

    ++it;
  }

  if (mFactoryCommands.empty()) {
    BuilderSetUpInitialRally();
  }
}

bool CAiBuilderImpl::BuilderIsFactoryQueueEmpty() const
{
  return mFactoryCommands.empty();
}

bool CAiBuilderImpl::BuilderIsFactoryQueueDirty() const
{
  return mFactoryQueueDirty != 0;
}

void CAiBuilderImpl::BuilderSetFactoryQueueDirty(
  const bool dirty
)
{
  if (dirty) {
    MarkFactoryQueueDirty();
  } else {
    mFactoryQueueDirty = 0u;
  }
}

void CAiBuilderImpl::MarkFactoryQueueDirty() noexcept
{
  mFactoryQueueDirty = 1u;
#if SCFA_ARCH_64BIT
  if (mOwnerUnit != nullptr) {
    mOwnerUnit->NoteFactoryQueueDirty(); // sim_QueueHint
  }
#endif
}

fa::vector<WeakPtr<CUnitCommand>>& CAiBuilderImpl::BuilderGetFactoryCommandQueue()
{
  return mFactoryCommands;
}

bool CAiBuilderImpl::BuilderIsBusy() const
{
  if (!mOwnerUnit || !mOwnerUnit->CommandQueue) {
    return false;
  }

  const CUnitCommandQueue* const queue = mOwnerUnit->CommandQueue;
  if (!queue || queue->mCommandVec.empty()) {
    return false;
  }

  const CUnitCommand* const command = queue->mCommandVec.front().GetObjectPtr();
  if (!command) {
    return false;
  }

  switch (command->mVarDat.mCmdType) {
  case EUnitCommandType::UNITCOMMAND_BuildFactory:
  case EUnitCommandType::UNITCOMMAND_BuildMobile:
  case EUnitCommandType::UNITCOMMAND_Script:
  case EUnitCommandType::UNITCOMMAND_Upgrade:
    return true;
  default:
    return false;
  }
}

void CAiBuilderImpl::BuilderAddFactoryCommand(
  CUnitCommand* const command,
  const int index
)
{
  if (!command) {
    return;
  }

  command->AddUnit(mOwnerUnit, mFactoryCommands, index);
  MarkFactoryQueueDirty();
}

bool CAiBuilderImpl::BuilderContainsCommand(
  CUnitCommand* const command
)
{
  if (!command) {
    return false;
  }

  for (std::size_t i = 0; i < mFactoryCommands.size(); ++i) {
    if (mFactoryCommands[i].GetObjectPtr() == command) {
      return true;
    }
  }
  return false;
}

CUnitCommand* CAiBuilderImpl::BuilderGetFactoryCommand(
  const int index
)
{
  if (index < 0) {
    return nullptr;
  }

  const std::size_t idx = static_cast<std::size_t>(index);
  if (idx >= mFactoryCommands.size()) {
    return nullptr;
  }

  return mFactoryCommands[idx].GetObjectPtr();
}

void CAiBuilderImpl::BuilderRemoveFactoryCommand(
  CUnitCommand* const command
)
{
  if (!command) {
    return;
  }

  command->RemoveUnit(mOwnerUnit, mFactoryCommands);
  MarkFactoryQueueDirty();
}

void CAiBuilderImpl::BuilderClearFactoryCommandQueue()
{
  while (!mFactoryCommands.empty()) {
    CUnitCommand* const command = mFactoryCommands.back().GetObjectPtr();
    if (!command) {
      mFactoryCommands.pop_back();
      continue;
    }

    command->RemoveUnit(mOwnerUnit, mFactoryCommands);
  }

  MarkFactoryQueueDirty();
}

void CAiBuilderImpl::BuilderSetAimTarget(
  const moho::math::Vector3f target
)
{
  mAimTarget = target;
  if (mOwnerUnit != nullptr) {
    UNIT_NoteOwnInput(*mOwnerUnit); // its arm turns to it
  }
  // `Vector3::CompareArrays` (a memcmp) against the zero vector -- a bitwise
  // "differs from zero" test, not a length test.
  if (mOwnerUnit && target != moho::math::Vector3f::Zero()) {
    mOwnerUnit->RunScript("OnPrepareArmToBuild");
  }
}

moho::math::Vector3f CAiBuilderImpl::BuilderGetAimTarget() const
{
  return mAimTarget;
}

void CAiBuilderImpl::BuilderSetOnTarget(
  const bool onTarget
)
{
  mIsOnTarget = static_cast<std::uint8_t>(onTarget);
  if (mOwnerUnit != nullptr) {
    UNIT_NoteOwnInput(*mOwnerUnit);
  }
}

bool CAiBuilderImpl::BuilderGetOnTarget() const
{
  return mIsOnTarget != 0;
}

void CAiBuilderImpl::BuilderAddRebuildStructure(
  const SOCellPos& cellPos,
  const RUnitBlueprint* const blueprint
)
{
  mRebuildStructures[EncodeRebuildKey(cellPos)] = blueprint;
}

void CAiBuilderImpl::BuilderRemoveRebuildStructure(
  const SOCellPos& cellPos
)
{
  (void)mRebuildStructures.erase(EncodeRebuildKey(cellPos));
}

void CAiBuilderImpl::BuilderClearRebuildStructure()
{
  mRebuildStructures.clear();
}

const RUnitBlueprint* CAiBuilderImpl::BuilderGetNextRebuildStructure(
  SOCellPos& outCellPos
)
{
  outCellPos = {0, 0};

  if (!mOwnerUnit || mRebuildStructures.empty()) {
    return nullptr;
  }

  const Sim* const sim = mOwnerUnit->SimulationRef;
  const STIMap* const mapData = sim ? sim->mMapData : nullptr;
  const CHeightField* const heightField = (mapData && mapData->mHeightField) ? mapData->mHeightField.get() : nullptr;
  const moho::math::Vector3f unitPos = mOwnerUnit->GetPosition();

  const RUnitBlueprint* bestBlueprint = nullptr;
  SOCellPos bestCell{0, 0};
  float bestDist = scfa::pInf;

  for (const auto& [encodedCell, blueprint] : mRebuildStructures) {
    if (!blueprint) {
      continue;
    }

    const SOCellPos cellPos = DecodeRebuildKey(encodedCell);
    const float centerX = static_cast<float>(cellPos.x) + static_cast<float>(blueprint->mFootprint.mSizeX) * 0.5f;
    const float centerZ = static_cast<float>(cellPos.z) + static_cast<float>(blueprint->mFootprint.mSizeZ) * 0.5f;

    float centerY = 0.0f;
    if (heightField) {
      centerY = heightField->GetElevation(centerX, centerZ);
      // Added in our engine implementation (water bodies): the level at the centre;
      // -10000 without water.
      const float waterElevation = mapData ? mapData->GetWaterElevationAt(centerX, centerZ) : -10000.0f;
      if (!HasSeabedOccupancy(blueprint->mFootprint) && mapData && waterElevation > centerY) {
        centerY = waterElevation;
      }
    }

    const float dx = centerX - unitPos.x;
    const float dy = centerY - unitPos.y;
    const float dz = centerZ - unitPos.z;
    // Summed `(dz*dz + dy*dy) + dx*dx`; `comiss best, dist` / `jbe` also skips
    // an unordered distance.
    const float distSq = ((dz * dz) + (dy * dy)) + (dx * dx);

    if (!(bestDist > distSq)) {
      continue;
    }

    if (!sim || !sim->mOGrid) {
      continue;
    }

    if (
      OCCUPY_FootprintFits(*sim->mOGrid, cellPos, blueprint->mFootprint, EOccupancyCaps::OC_ANY) ==
      static_cast<EOccupancyCaps>(0u)
    ) {
      continue;
    }

    bestDist = distSq;
    bestBlueprint = blueprint;
    bestCell = cellPos;
  }

  outCellPos = bestCell;
  return bestBlueprint;
}

namespace moho
{
  void CAiBuilderImpl::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CAiBuilderImpl()), 0u);
  }

  struct CAiBuilderImplConstruct : scfa::SerConstructHelper<CAiBuilderImpl>
  {};
} // namespace moho

namespace
{
  moho::CAiBuilderImplConstruct gCAiBuilderImplConstruct;
} // namespace

namespace moho
{
  struct CAiBuilderImplSerializer : scfa::SerSaveLoadHelper<CAiBuilderImpl>
  {};
} // namespace moho

namespace
{
  moho::CAiBuilderImplSerializer gCAiBuilderImplSerializer;
} // namespace
