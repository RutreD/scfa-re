// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiReconDBImplSerializer.h"

#include <cstdlib>
#include <cstdint>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/reflection/SerializationError.h"
#include "moho/ai/CAiReconDBImpl.h"
#include "moho/ai/CAiReconDBImplTypeInfo.h"
#include "moho/command/SSTITarget.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityFastVectorReflection.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CInfluenceMap.h"
#include "moho/sim/CIntelGrid.h"
#include "moho/sim/Sim.h"
#include "moho/sim/STIMap.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/reflection/Reflection.h"

using namespace moho;

namespace
{

  /**
   * Constructs the startup `SReconKeyTypeInfo` object and preregisters RTTI.
   */
  [[nodiscard]] scfa::RType* PreregisterSReconKeyTypeInfo()
  {
    static SReconKeyTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(SReconKey), &sInstance);
    return &sInstance;
  }

  // `CAiReconDBImplSerializer::Serialize` below already calls
  // `SerializeCAiReconDBImplMembers` above directly.

  // The real teardown paths are `SReconKeySerializer:: ~SReconKeySerializer` /
  // `CAiReconDBImplSerializer:: ~CAiReconDBImplSerializer` below, both
  // C++-guaranteed to run at static-duration teardown of their respective
  // globals and both already calling `ResetLinks()` directly.

  struct CAiReconDBSerializerBootstrap
  {
    CAiReconDBSerializerBootstrap()
    {
      moho::register_SReconKeyTypeInfo();
    }
  };

  [[maybe_unused]] CAiReconDBSerializerBootstrap gCAiReconDBSerializerBootstrap;
} // namespace

SReconKeyTypeInfo::~SReconKeyTypeInfo() = default;

const char* SReconKeyTypeInfo::GetName() const
{
  return "SReconKey";
}

void SReconKeyTypeInfo::Init()
{
  size_ = sizeof(SReconKey);
  scfa::RType::Init();
  Finish();
}

void SReconKey::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  const scfa::RRef ownerRef{};
  archive->Read(scfa::RTypeOf<WeakPtr<Entity>>(), &sourceEntity, ownerRef);
  archive->Read(scfa::RTypeOf<EntIdValue>(), &sourceEntityId, ownerRef);
}

void SReconKey::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  const scfa::RRef ownerRef{};
  archive->Write(scfa::RTypeOf<WeakPtr<Entity>>(), &sourceEntity, ownerRef);
  archive->Write(scfa::RTypeOf<EntIdValue>(), &sourceEntityId, ownerRef);
}

void moho::register_SReconKeyTypeInfo()
{
  (void)PreregisterSReconKeyTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_SReconKeyTypeInfo_e639f8,
  moho::register_SReconKeyTypeInfo
)

SCFA_PREREGISTER_INIT(
  PreregisterSReconKeyTypeInfo_e639f8,
  PreregisterSReconKeyTypeInfo
)

namespace moho
{
  struct SReconKeySerializer : scfa::SerSaveLoadHelper<SReconKey>
  {};
} // namespace moho

namespace
{
  moho::SReconKeySerializer gSReconKeySerializer;
} // namespace

namespace moho
{
  /**
   * Deserializes CAiReconDBImpl reflected member lanes in binary order.
   */
  void CAiReconDBImpl::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<ReconBlipMap>(), &mBlipMap, ownerRef);
    mBlipIndex.Drop(); // Added in our engine implementation, sim_ReconBlipIndex
    archive->Read(scfa::RTypeOf<fa::vector<ReconBlip*>>(), &mBblips, ownerRef);
    archive->Read(scfa::RTypeOf<fa::vector<ReconBlip*>>(), &mTempBlips, ownerRef);
    archive->ReadPointer(&mArmy, &ownerRef);
    archive->ReadPointer(&mMapData, &ownerRef);
    archive->ReadPointer(&mSim, &ownerRef);
    archive->ReadPointer(&mIMap, &ownerRef);
    archive->ReadPointerShared(&mVisionGrid, &ownerRef);
    archive->ReadPointerShared(&mWaterGrid, &ownerRef);
    archive->ReadPointerShared(&mRadarGrid, &ownerRef);
    archive->ReadPointerShared(&mSonarGrid, &ownerRef);
    archive->ReadPointerShared(&mOmniGrid, &ownerRef);
    archive->ReadPointerShared(&mRCIGrid, &ownerRef);
    archive->ReadPointerShared(&mSCIGrid, &ownerRef);
    archive->ReadPointerShared(&mVCIGrid, &ownerRef);
    {
      bool value{};
      archive->ReadBool(&value);
      mFogOfWar = static_cast<decltype(mFogOfWar)>(value);
    }
    archive->Read(scfa::RTypeOf<EntityCategorySet>(), &mVisibleToReconCategory, ownerRef);
  }

  /**
   * Serializes CAiReconDBImpl reflected member lanes in binary order.
   */
  void CAiReconDBImpl::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<ReconBlipMap>(), &mBlipMap, ownerRef);
    archive->Write(scfa::RTypeOf<fa::vector<ReconBlip*>>(), &mBblips, ownerRef);
    archive->Write(scfa::RTypeOf<fa::vector<ReconBlip*>>(), &mTempBlips, ownerRef);
    archive->WritePointer(mArmy, scfa::TrackedPointerState::Unowned, ownerRef);
    archive->WritePointer(mMapData, scfa::TrackedPointerState::Unowned, ownerRef);
    archive->WritePointer(mSim, scfa::TrackedPointerState::Unowned, ownerRef);
    archive->WritePointer(mIMap, scfa::TrackedPointerState::Unowned, ownerRef);
    archive->WritePointer(mVisionGrid.get(), scfa::TrackedPointerState::Shared, ownerRef);
    archive->WritePointer(mWaterGrid.get(), scfa::TrackedPointerState::Shared, ownerRef);
    archive->WritePointer(mRadarGrid.get(), scfa::TrackedPointerState::Shared, ownerRef);
    archive->WritePointer(mSonarGrid.get(), scfa::TrackedPointerState::Shared, ownerRef);
    archive->WritePointer(mOmniGrid.get(), scfa::TrackedPointerState::Shared, ownerRef);
    archive->WritePointer(mRCIGrid.get(), scfa::TrackedPointerState::Shared, ownerRef);
    archive->WritePointer(mSCIGrid.get(), scfa::TrackedPointerState::Shared, ownerRef);
    archive->WritePointer(mVCIGrid.get(), scfa::TrackedPointerState::Shared, ownerRef);
    archive->WriteBool(mFogOfWar != 0u);
    archive->Write(scfa::RTypeOf<EntityCategorySet>(), &mVisibleToReconCategory, ownerRef);
  }
} // namespace moho

namespace moho
{
  struct CAiReconDBImplSerializer : scfa::SerSaveLoadHelper<CAiReconDBImpl>
  {};
} // namespace moho

namespace
{
  moho::CAiReconDBImplSerializer gCAiReconDBImplSerializer;
} // namespace
