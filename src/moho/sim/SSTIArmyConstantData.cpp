// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "SSTIArmyConstantData.h"

#include <cstdint>
#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "moho/sim/CIntelGrid.h"
#include "moho/command/SSTITarget.h"
#include "scfa/core/reflection/Reflection.h"

namespace
{
  /**
   * Resolve the distinct class RTTI key used by the original helper;
   * integer aliases at other callsites must not redirect it to int's type.
   */
  [[nodiscard]] scfa::RType* CachedEntIdType()
  {
    static scfa::RType* sCachedType = nullptr;
    if (!sCachedType) {
      sCachedType = scfa::RTypeOf<moho::EntIdValue>();
    }
    return sCachedType;
  }

} // namespace

namespace moho
{
  scfa::RType* SSTIArmyConstantData::sType = nullptr;

  /**
   * Initializes fixed army identity lanes, clears civilian flag padding, and
   * nulls all tracked intel-grid shared pointers.
   */
  SSTIArmyConstantData::SSTIArmyConstantData()
    : mArmyIndex(0)
    , mArmyName()
    , mPlayerName()
    , mIsCivilian(0)
    , mVisionReconGrid()
    , mWaterReconGrid()
    , mRadarReconGrid()
    , mSonarReconGrid()
    , mOmniReconGrid()
    , mRciReconGrid()
    , mSciReconGrid()
    , mVciReconGrid()
  {}

  /**
   * Clones fixed identity/string lanes and all eight tracked shared
   * `CIntelGrid` pointer lanes from one source payload.
   */
  SSTIArmyConstantData::SSTIArmyConstantData(
    const SSTIArmyConstantData& other
  )
    : mArmyIndex(other.mArmyIndex)
    , mArmyName(other.mArmyName)
    , mPlayerName(other.mPlayerName)
    , mIsCivilian(other.mIsCivilian)
    , mVisionReconGrid(other.mVisionReconGrid)
    , mWaterReconGrid(other.mWaterReconGrid)
    , mRadarReconGrid(other.mRadarReconGrid)
    , mSonarReconGrid(other.mSonarReconGrid)
    , mOmniReconGrid(other.mOmniReconGrid)
    , mRciReconGrid(other.mRciReconGrid)
    , mSciReconGrid(other.mSciReconGrid)
    , mVciReconGrid(other.mVciReconGrid)
  {}

  /**
   * Runs reverse-order member teardown for intel-grid shared pointers and army
   * identity strings.
   */
  SSTIArmyConstantData::~SSTIArmyConstantData() = default;

  /**
   * Serializes fixed army identity lanes and all eight tracked shared
   * `CIntelGrid` pointer lanes to a write archive.
   */
  void SSTIArmyConstantData::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->WriteUInt(static_cast<std::uint32_t>(mArmyIndex));
    archive->WriteString(const_cast<fa::string*>(&mArmyName));
    archive->WriteString(const_cast<fa::string*>(&mPlayerName));
    archive->WriteBool(mIsCivilian != 0u);

    const auto writeSharedGridPointer = [archive, &ownerRef](const std::shared_ptr<CIntelGrid>& gridPointer) {
      scfa::RRef gridRef{};
      (void)scfa::RRef_CIntelGrid(&gridRef, const_cast<CIntelGrid*>(gridPointer.get()));
      scfa::WriteRawPointer(archive, gridRef, scfa::TrackedPointerState::Shared, ownerRef);
    };

    writeSharedGridPointer(mVisionReconGrid);
    writeSharedGridPointer(mWaterReconGrid);
    writeSharedGridPointer(mRadarReconGrid);
    writeSharedGridPointer(mSonarReconGrid);
    writeSharedGridPointer(mOmniReconGrid);
    writeSharedGridPointer(mRciReconGrid);
    writeSharedGridPointer(mSciReconGrid);
    writeSharedGridPointer(mVciReconGrid);
  }

  /**
   * Reads army identity lanes (`mArmyIndex` as uint, `mArmyName`, `mPlayerName`, `mIsCivilian` as bool) followed by
   * eight tracked-shared `CIntelGrid` pointers in declaration order via `ReadPointerShared<CIntelGrid>`.
   */
  void SSTIArmyConstantData::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    {
      std::uint32_t value{};
      archive->ReadUInt(&value);
      mArmyIndex = static_cast<decltype(mArmyIndex)>(value);
    }
    archive->ReadString(&mArmyName);
    archive->ReadString(&mPlayerName);
    bool isCivilian = false;
    archive->ReadBool(&isCivilian);
    mIsCivilian = static_cast<std::uint8_t>(isCivilian ? 1 : 0);

    // Eight tracked-shared grid pointers, in the same order MemberSerialize
    // writes them, each owned by nothing.
    const scfa::RRef ownerRef{};
    archive->ReadPointerShared(&mVisionReconGrid, &ownerRef);
    archive->ReadPointerShared(&mWaterReconGrid, &ownerRef);
    archive->ReadPointerShared(&mRadarReconGrid, &ownerRef);
    archive->ReadPointerShared(&mSonarReconGrid, &ownerRef);
    archive->ReadPointerShared(&mOmniReconGrid, &ownerRef);
    archive->ReadPointerShared(&mRciReconGrid, &ownerRef);
    archive->ReadPointerShared(&mSciReconGrid, &ownerRef);
    archive->ReadPointerShared(&mVciReconGrid, &ownerRef);
  }

  /**
   * Assigns one `SSTIArmyConstantData` payload from `source` into `destination` — index, both names, the civilian flag
   * and all eight tracked intel-grid shared lanes — and returns the destination pointer.
   */
  SSTIArmyConstantData* AssignArmyConstantData(
    const SSTIArmyConstantData& source,
    SSTIArmyConstantData* const destination
  )
  {
    if (destination == nullptr) {
      return nullptr;
    }

    *destination = source;
    return destination;
  }

  /**
   * Default-constructs the `scfa::SerHelperBase` base and binds the
   * load/save callback fields.
   */
  EntIdSerializer::EntIdSerializer()
    : mLoadCallback(&EntIdSerializer::Deserialize)
    , mSaveCallback(&EntIdSerializer::Serialize)
  {}

  EntIdSerializer::~EntIdSerializer() = default;

  /**
   * Reflection load-callback facade for `EntId`. Reads the raw id value
   * directly through the archive.
   */
  void EntIdSerializer::Deserialize(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef*
  )
  {
    auto* const object = static_cast<std::uint32_t*>(objectPtr);
    archive->ReadUInt(object);
  }

  /**
   * Reflection save-callback facade for `EntId`. Writes the raw id value
   * directly through the archive.
   */
  void EntIdSerializer::Serialize(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef*
  )
  {
    const auto* const object = static_cast<const std::uint32_t*>(objectPtr);
    archive->WriteUInt(*object);
  }

  void EntIdSerializer::Init()
  {
    scfa::RType* const type = CachedEntIdType();
    SCFA_ASSERT(type->serLoadFunc_ == nullptr);
    type->serLoadFunc_ = mLoadCallback;
    SCFA_ASSERT(type->serSaveFunc_ == nullptr);
    type->serSaveFunc_ = mSaveCallback;
  }
} // namespace moho

namespace
{

  moho::EntIdSerializer gEntIdSerializer;
} // namespace

namespace moho
{
  struct SSTIArmyConstantDataSerializer : scfa::SerSaveLoadHelper<SSTIArmyConstantData>
  {};
} // namespace moho

namespace
{
  moho::SSTIArmyConstantDataSerializer gSSTIArmyConstantDataSerializer;
} // namespace
