// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include <cstdint>
#include <cstdlib>
#include <new>
#include <typeinfo>
#include <utility>

#include "moho/sim/ReconBlip.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeakPtrReflection.h"
#include "scfa/core/reflection/Reflection.h"

namespace
{
  scfa::RType* gWeakPtrUnitType = nullptr;

  [[nodiscard]] scfa::RType* ResolveWeakPtrUnitType()
  {
    if (!gWeakPtrUnitType) {
      gWeakPtrUnitType = scfa::LookupRType(typeid(moho::WeakPtr<moho::Unit>));
      if (!gWeakPtrUnitType) {
        gWeakPtrUnitType = moho::register_WeakPtr_Unit_Type_00();
      }
    }
    return gWeakPtrUnitType;
  }

  // `ReconBlipSerializer::Deserialize`/`Serialize` below already call
  // `DeserializeReconBlipMembers`/`SerializeReconBlipMembers` above directly.
} // namespace

namespace moho
{
} // namespace moho

namespace
{

} // namespace

namespace moho
{
  /**
   * The blip orders these fields differently from SSTIUnitConstantData, so they go through a copy of that type.
   */
  void SaveReconBlipConstData(
    scfa::WriteArchive* const archive,
    const SReconBlipUnitConstData& data
  )
  {
    const SSTIUnitConstantData constDat(data.mBuildStateTag, data.mStatsRoot, data.mFake);
    archive->Write(scfa::RTypeOf<SSTIUnitConstantData>(), &constDat, scfa::RRef{});
  }

  void LoadReconBlipConstData(
    scfa::ReadArchive* const archive,
    SReconBlipUnitConstData& data
  )
  {
    SSTIUnitConstantData constDat(0u, nullptr, 0u);
    archive->Read(scfa::RTypeOf<SSTIUnitConstantData>(), &constDat, scfa::RRef{});
    data.mBuildStateTag = constDat.mBuildStateTag;
    data.mStatsRoot = std::move(constDat.mStatsRoot);
    data.mFake = constDat.mFake;
  }

  /**
   * Deserializes `ReconBlip` reflected member lanes in binary order.
   */
  void ReconBlip::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef ownerRef{};

    archive->Read(scfa::RTypeOf<moho::Entity>(), static_cast<moho::Entity*>(this), ownerRef);
    archive->Read(ResolveWeakPtrUnitType(), &mCreator, ownerRef);
    {
      bool value{};
      archive->ReadBool(&value);
      mDeleteWhenStale = static_cast<decltype(mDeleteWhenStale)>(value);
    }
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mJamOffset, ownerRef);
    LoadReconBlipConstData(archive, mUnitConstDat);
    archive->Read(scfa::RTypeOf<moho::SSTIUnitVariableData>(), &mUnitVarDat, ownerRef);
// GUARDED(sim-parity): equal results, shown by ReconRecords.HoldTheRecordsOfTheVector.
#if SCFA_ARCH_64BIT
    {
      fa::vector<moho::SPerArmyReconInfo> records;
      archive->Read(scfa::RTypeOf<fa::vector<moho::SPerArmyReconInfo>>(), &records, ownerRef);
      mReconDat.AssignFrom(records);
    }
#else
    archive->Read(scfa::RTypeOf<fa::vector<moho::SPerArmyReconInfo>>(), &mReconDat, ownerRef);
#endif
    RebuildKnownByArmies();
  }

  /**
   * Serializes `ReconBlip` reflected member lanes in binary order.
   */
  void ReconBlip::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef ownerRef{};

    archive->Write(scfa::RTypeOf<moho::Entity>(), static_cast<const moho::Entity*>(this), ownerRef);
    archive->Write(ResolveWeakPtrUnitType(), &mCreator, ownerRef);
    archive->WriteBool(mDeleteWhenStale != 0u);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mJamOffset, ownerRef);
    SaveReconBlipConstData(archive, mUnitConstDat);
    archive->Write(scfa::RTypeOf<moho::SSTIUnitVariableData>(), &mUnitVarDat, ownerRef);
// GUARDED(sim-parity): equal results, shown by ReconRecords.HoldTheRecordsOfTheVector.
#if SCFA_ARCH_64BIT
    {
      const fa::vector<moho::SPerArmyReconInfo> records = mReconDat.ToVector();
      archive->Write(scfa::RTypeOf<fa::vector<moho::SPerArmyReconInfo>>(), &records, ownerRef);
    }
#else
    archive->Write(scfa::RTypeOf<fa::vector<moho::SPerArmyReconInfo>>(), &mReconDat, ownerRef);
#endif
  }
} // namespace moho

namespace moho
{
  struct ReconBlipSerializer : scfa::SerSaveLoadHelper<ReconBlip>
  {};
} // namespace moho

namespace
{
  moho::ReconBlipSerializer gReconBlipSerializer;
} // namespace
