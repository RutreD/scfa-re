// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/CDecalTypes.h"

#include <cstdlib>
#include <cstddef>
#include <cstdint>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/RListType.h"
#include "legacy/containers/Vector.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "moho/entity/CTextureScroller.h"

namespace
{

  /**
   * `ArchiveSerialization.cpp`'s `InstallMohoSDecalInfoSerializerCallbacks`
   * coincidentally cites this same Init() address via the generic by-type-name
   * `InstallSerSaveLoadHelperCallbacksByTypeName` dispatch, but that whole
   * citation family is already flagged elsewhere in this codebase as unreliable
   * (the real body does a typeid/RTTI-pointer `LookupRType`, not a by-name
   * string lookup); left untouched here.
   */
  struct SDecalInfoSerializer : scfa::SerSaveLoadHelper<moho::SDecalInfo>
  {};

  /**
   * compiler-generated dynamic initializer for this global runs the real
   * `scfa::SerSaveLoadHelper<SDecalInfo>` ctor and registers the real destructor
   * via `atexit`.
   */
  SDecalInfoSerializer gSDecalInfoSerializer;

  // `DestroySDecalInfoRange`/`DestroySDecalInfoRangeThiscallAdapter`/`ClearSDecalInfoVectorUsedRange`
  // formerly lived here as free functions with no source-level caller anywhere
  // in `src/**` (`DestroySDecalInfoRangeThiscallAdapter` was
  // `[[maybe_unused]]`; `ClearSDecalInfoVectorUsedRange` was defined but never
  // called at all). Removed in favor of the real citations on those template
  // members in `legacy/containers/Vector.h`.

} // namespace

/**
 * Constructs the `scfa::RListType<moho::SDecalInfo>` static, which preregisters it for
 * `typeid(fa::list<moho::SDecalInfo>)`, and returns it.
 */
[[nodiscard]] scfa::RType* preregister_RListType_SDecalInfo()
{
  static scfa::RListType<moho::SDecalInfo> sInstance;
  return &sInstance;
}

namespace moho
{
  scfa::RType* SDecalInfo::sType = nullptr;

  /**
   * Releases one decal-info payload.
   */
  SDecalInfo::~SDecalInfo() = default;

  /**
   * Initializes one default decal payload with empty textures/type and
   * default fidelity.
   */
  SDecalInfo::SDecalInfo()
    : mPos{}
    , mSize{}
    , mRot{}
    , mTexName1()
    , mTexName2()
    , mIsSplat(0)
    , mLODParam(0.0f)
    , mStartTick(0)
    , mType()
    , mObj(0)
    , mArmy(0)
    , mFidelity(1)
  {}

  /**
   * Copies position/size/rotation + texture/type strings and seeds runtime
   * decal metadata fields.
   */
  SDecalInfo::SDecalInfo(
    const moho::math::Vector3f& size,
    const moho::math::Vector3f& position,
    const moho::math::Vector3f& rotation,
    const fa::string& textureNamePrimary,
    const fa::string& textureNameSecondary,
    const bool isSplat,
    const float lodParam,
    const std::uint32_t startTick,
    const fa::string& typeName,
    const std::uint32_t armyIndex,
    const std::uint32_t fidelity
  )
    : mPos(position)
    , mSize(size)
    , mRot(rotation)
    , mTexName1(textureNamePrimary)
    , mTexName2(textureNameSecondary)
    , mIsSplat(isSplat ? 1u : 0u)
    , mLODParam(lodParam)
    , mStartTick(startTick)
    , mType(typeName)
    , mObj(0)
    , mArmy(armyIndex)
    , mFidelity(fidelity)
  {}

  /**
   * Loads decal position/size/rotation vectors plus texture/type lanes and
   * runtime metadata fields from archive payload.
   */
  void SDecalInfo::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    scfa::RType* const vector3fType = scfa::RTypeOf<moho::math::Vector3<float>>();
    scfa::RRef ownerRef{};
    archive->Read(vector3fType, &mPos, ownerRef);
    archive->Read(vector3fType, &mSize, ownerRef);
    archive->Read(vector3fType, &mRot, ownerRef);

    archive->ReadString(&mTexName1);
    archive->ReadString(&mTexName2);

    bool isSplat = false;
    archive->ReadBool(&isSplat);
    mIsSplat = isSplat ? 1u : 0u;

    archive->ReadFloat(&mLODParam);
    archive->ReadUInt(&mStartTick);
    archive->ReadString(&mType);

    std::int32_t objectId = 0;
    std::int32_t armyIndex = 0;
    std::int32_t fidelity = 0;
    archive->ReadInt(&objectId);
    archive->ReadInt(&armyIndex);
    archive->ReadInt(&fidelity);
    mObj = static_cast<std::uint32_t>(objectId);
    mArmy = static_cast<std::uint32_t>(armyIndex);
    mFidelity = static_cast<std::uint32_t>(fidelity);
  }

  /**
   * Saves decal position/size/rotation vectors plus texture/type lanes and
   * runtime metadata fields to archive payload.
   */
  void SDecalInfo::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    scfa::RType* const vector3fType = scfa::RTypeOf<moho::math::Vector3<float>>();
    scfa::RRef ownerRef{};
    archive->Write(vector3fType, &mPos, ownerRef);
    archive->Write(vector3fType, &mSize, ownerRef);
    archive->Write(vector3fType, &mRot, ownerRef);

    archive->WriteString(const_cast<fa::string*>(&mTexName1));
    archive->WriteString(const_cast<fa::string*>(&mTexName2));
    archive->WriteBool(mIsSplat != 0u);
    archive->WriteFloat(mLODParam);
    archive->WriteUInt(mStartTick);
    archive->WriteString(const_cast<fa::string*>(&mType));
    archive->WriteInt(static_cast<int>(mObj));
    archive->WriteInt(static_cast<int>(mArmy));
    archive->WriteInt(static_cast<int>(mFidelity));
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_RListType_SDecalInfo_874f42,
  preregister_RListType_SDecalInfo
)
