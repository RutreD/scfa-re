// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/SimArchiveMode.h"
#include "moho/entity/SSTIEntityVariableData.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/utils/Global.h"
#include "moho/audio/CSndParams.h"
#include "moho/command/SSTITarget.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityId.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/resource/RScmResource.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "moho/sim/SimSharedField.h"

namespace
{
  constexpr std::uint32_t kAttachmentParentSentinel = moho::ToRaw(moho::EEntityIdSentinel::Invalid);
  constexpr moho::EUserEntityVisibilityMode kDefaultVisibilityMode = moho::EUserEntityVisibilityMode::MapPlayableRect;

  class SSTIEntityAttachInfoTypeInfo final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override
    {
      return "SSTIEntityAttachInfo";
    }

    void Init() override
    {
      size_ = sizeof(moho::SSTIEntityAttachInfo);
      scfa::RType::Init();
      Finish();
    }
  };

  class EntityAttributesTypeInfo final : public scfa::RType
  {
  public:
    [[nodiscard]] const char* GetName() const override
    {
      return "EntityAttributes";
    }

    void Init() override
    {
      size_ = sizeof(moho::SSTIIntelAttributes);
      scfa::RType::Init();
      Finish();
    }
  };

  constexpr const char* kSerializationHeaderPath = __FILE__;

  /**
   * Defined further below (needs ResolveTypeByAnyName, defined later still); forward-declared so
   * `EntityAttributesSerializerHelper::Init` below can call it -- inline member bodies are a complete-class context.
   */
  [[nodiscard]] scfa::RType* ResolveEntityAttributesType();

  struct EntityAttributesSerializerHelper : public scfa::SerHelperBase
  {
    /**
     * Default-constructs the `scfa::SerHelperBase` base and binds the load/save
     * callback fields.
     */
    EntityAttributesSerializerHelper();

    ~EntityAttributesSerializerHelper();

    /**
     * Binds this helper's already-cited load/save callbacks (`DeserializeEntityAttributesSerializerCallback` /
     * `SerializeEntityAttributesSerializerCallback`) onto `EntityAttributes`'s reflected type descriptor.
     */
    void Init() override
    {
      scfa::RType* const type = ResolveEntityAttributesType();
      SCFA_ASSERT(type != nullptr);
      SCFA_ASSERT(type->serLoadFunc_ == nullptr);
      type->serLoadFunc_ = mLoadCallback;
      SCFA_ASSERT(type->serSaveFunc_ == nullptr);
      type->serSaveFunc_ = mSaveCallback;
    }

    scfa::RType::load_func_t mLoadCallback = nullptr;
    scfa::RType::save_func_t mSaveCallback = nullptr;
  };

  EntityAttributesSerializerHelper gEntityAttributesSerializer;

  /**
   * Same SerHelperBase-derived shape as `EntityAttributesSerializerHelper`
   * above (vtable + `moho::TDatListItem` link pair + load/save callback
   * lanes) but binds a different reflected type, so it needs its own `Init`
   * override -- kept as a distinct type instead of reusing
   * `EntityAttributesSerializerHelper` for a second serializer global.
   */
  struct SSTIEntityAttachInfoSerializerHelper : public scfa::SerHelperBase
  {
    /**
     * Default-constructs the `scfa::SerHelperBase` base and binds the
     * load/save callback fields.
     */
    SSTIEntityAttachInfoSerializerHelper();

    ~SSTIEntityAttachInfoSerializerHelper();

    /**
     * Resolves reflected type metadata for `SSTIEntityAttachInfo` and binds
     * this helper's load/save callback lanes into that RTTI entry.
     */
    void Init() override
    {
      scfa::RType* type = moho::SSTIEntityAttachInfo::sType;
      if (type == nullptr) {
        type = scfa::LookupRType(typeid(moho::SSTIEntityAttachInfo));
        moho::SSTIEntityAttachInfo::sType = type;
      }

      if (type->serLoadFunc_ != nullptr) {
        scfa::HandleAssertFailure("invariant broken: !type->mSerLoadFunc", 84, kSerializationHeaderPath);
      }

      const bool saveWasNull = type->serSaveFunc_ == nullptr;
      type->serLoadFunc_ = mLoadCallback;

      if (!saveWasNull) {
        scfa::HandleAssertFailure("invariant broken: !type->mSerSaveFunc", 87, kSerializationHeaderPath);
      }

      type->serSaveFunc_ = mSaveCallback;
    }

    scfa::RType::load_func_t mLoadCallback = nullptr;
    scfa::RType::save_func_t mSaveCallback = nullptr;
  };

  SSTIEntityAttachInfoSerializerHelper gSSTIEntityAttachInfoSerializer;

  /**
   * It is not `SSTIEntityAttachInfo::sType` (the helper's Init): sharing that one wrote the attach info as itself, and
   * a save recursed until the stack ran out.
   */
  [[nodiscard]] scfa::RType* CachedEntIdType()
  {
    static scfa::RType* sEntIdType = nullptr;
    if (sEntIdType == nullptr) {
      // `moho::EntId` is still an int typedef here; `EntIdValue` holds the class descriptor.
      sEntIdType = scfa::RTypeOf<moho::EntIdValue>();
    }
    return sEntIdType;
  }

  /**
   * Reads one `SSTIEntityAttachInfo` (a raw `EntId`) from the archive
   * through `moho::EntId`'s reflected type.
   */
  void DeserializeSSTIEntityAttachInfoSerializerCallback(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef*
  )
  {
    const scfa::RRef entIdRef{};
    archive->Read(CachedEntIdType(), objectPtr, entIdRef);
  }

  /**
   * Writes one `SSTIEntityAttachInfo` (a raw `EntId`) to the archive through
   * `moho::EntId`'s reflected type.
   */
  void SerializeSSTIEntityAttachInfoSerializerCallback(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef*
  )
  {
    const scfa::RRef entIdRef{};
    archive->Write(CachedEntIdType(), static_cast<const void*>(objectPtr), entIdRef);
  }

  SSTIEntityAttachInfoSerializerHelper::SSTIEntityAttachInfoSerializerHelper()
    : mLoadCallback(&DeserializeSSTIEntityAttachInfoSerializerCallback)
    , mSaveCallback(&SerializeSSTIEntityAttachInfoSerializerCallback)
  {}

  SSTIEntityAttachInfoSerializerHelper::~SSTIEntityAttachInfoSerializerHelper() = default;

  void DeserializeEntityAttributesSerializerCallback(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef*
  )
  {
    static_cast<moho::EntityAttributes*>(objectPtr)->MemberDeserialize(archive);
  }

  void SerializeEntityAttributesSerializerCallback(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef*
  )
  {
    static_cast<const moho::EntityAttributes*>(objectPtr)->MemberSerialize(archive);
  }

  EntityAttributesSerializerHelper::EntityAttributesSerializerHelper()
    : mLoadCallback(&DeserializeEntityAttributesSerializerCallback)
    , mSaveCallback(&SerializeEntityAttributesSerializerCallback)
  {}

  EntityAttributesSerializerHelper::~EntityAttributesSerializerHelper() = default;

  [[nodiscard]] scfa::RType* ResolveEntIdType()
  {
    static scfa::RType* sType = nullptr;
    if (!sType) {
      sType = scfa::RTypeOf<moho::EntIdValue>();
    }
    return sType;
  }

  [[nodiscard]] scfa::RType* ResolveAttachInfoVectorType()
  {
    return scfa::RTypeOf<scfa::fastvector<moho::SSTIEntityAttachInfo>>();
  }

  [[nodiscard]] scfa::RType* ResolveVisibilityModeType()
  {
    static scfa::RType* sType = nullptr;
    if (!sType) {
      sType = scfa::REF_FindFirstTypeNamed({"EVisibilityMode", "Moho::EVisibilityMode"});
      if (!sType) {
        sType = scfa::LookupRType(typeid(int));
      }
    }
    return sType;
  }

  [[nodiscard]] scfa::RType* ResolveLayerType()
  {
    static scfa::RType* sType = nullptr;
    if (!sType) {
      sType = scfa::REF_FindFirstTypeNamed({"ELayer", "Moho::ELayer"});
      if (!sType) {
        sType = scfa::LookupRType(typeid(int));
      }
    }
    return sType;
  }

  [[nodiscard]] scfa::RType* ResolveEntityAttributesType()
  {
    static scfa::RType* sType = nullptr;
    if (!sType) {
      sType = scfa::REF_FindFirstTypeNamed({"EntityAttributes", "Moho::EntityAttributes", "SSTIIntelAttributes"});
      if (!sType) {
        sType = moho::preregister_EntityAttributesTypeInfo();
      }
    }
    return sType;
  }

  template <typename TObject>
  [[nodiscard]] scfa::RRef MakeObjectRef(
    TObject* const object,
    scfa::RType* const type
  )
  {
    scfa::RRef ref{};
    ref.mObj = object;
    ref.mType = type;
    return ref;
  }

  void ReadBoolByte(
    scfa::ReadArchive* const archive,
    std::uint8_t& value
  )
  {
    bool loaded = false;
    archive->ReadBool(&loaded);
    value = loaded ? 1u : 0u;
  }

} // namespace

namespace moho
{
  scfa::RType* SSTIEntityVariableData::sType = nullptr;

  // Every initialiser is a constant or a copy, so the order changes nothing.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wreorder-ctor"
  SSTIEntityVariableData::SSTIEntityVariableData()
    : mScmResource()
    , mMeshBlueprint(nullptr)
    , mScale{1.0f, 1.0f, 1.0f}
    , mHealth(0.0f)
    , mMaxHealth(0.0f)
    , mIsBeingBuilt(0)
    , mIsDead(0)
    , mRequestRefreshUI(0)
    , mDestroyedByKill(0)
    , mCurTransform()
    , mLastTransform()
    , mCurImpactValue(1.0f)
    , mFractionComplete(1.0f)
    , mAttachmentParentRef(kAttachmentParentSentinel)
    , mAuxValueVector()
    , mScrollBeatStart{0.0f, 0.0f}
    , mScrollBeatEnd{0.0f, 0.0f}
    , mAmbientSound(nullptr)
    , mRumbleSound(nullptr)
    , mVisibilityHidden(0)
    , mVisibilityMode(kDefaultVisibilityMode)
    , mLayerMask(LAYER_None)
    , mUsingAltFootprint(0)
    , mUsingAltFootprintSecondary(0)
    , mUnderlayTexture()
    , mIntelAttributes{0, 0, 0, 0, 0, 0, 0, 0}
  {}

  SSTIEntityVariableData::SSTIEntityVariableData(
    const SUnfilled
  )
    : mDestroyedByKill(0)
  {}

  /**
   * see header.
   */
  SSTIEntityVariableData::SSTIEntityVariableData(
    const SSTIEntityVariableData& rhs
  )
    : mScmResource(rhs.mScmResource)
    , mMeshBlueprint(rhs.mMeshBlueprint)
    , mScale(rhs.mScale)
    , mHealth(rhs.mHealth)
    , mMaxHealth(rhs.mMaxHealth)
    , mIsBeingBuilt(rhs.mIsBeingBuilt)
    , mIsDead(rhs.mIsDead)
    , mRequestRefreshUI(rhs.mRequestRefreshUI)
    , mDestroyedByKill(0)
    , mCurTransform(rhs.mCurTransform)
    , mLastTransform(rhs.mLastTransform)
    , mCurImpactValue(rhs.mCurImpactValue)
    , mFractionComplete(rhs.mFractionComplete)
    , mAttachmentParentRef(rhs.mAttachmentParentRef)
    , mAuxValueVector(rhs.mAuxValueVector)
    , mScrollBeatStart(rhs.mScrollBeatStart)
    , mScrollBeatEnd(rhs.mScrollBeatEnd)
    , mAmbientSound(rhs.mAmbientSound)
    , mRumbleSound(rhs.mRumbleSound)
    , mVisibilityHidden(rhs.mVisibilityHidden)
    , mVisibilityMode(rhs.mVisibilityMode)
    , mLayerMask(rhs.mLayerMask)
    , mUsingAltFootprint(rhs.mUsingAltFootprint)
    , mUsingAltFootprintSecondary(rhs.mUsingAltFootprintSecondary)
    , mUnderlayTexture(rhs.mUnderlayTexture)
    , mIntelAttributes(rhs.mIntelAttributes)
  {}
#pragma clang diagnostic pop

  SSTIEntityVariableData::~SSTIEntityVariableData() = default;

  SSTIEntityVariableData& SSTIEntityVariableData::operator=(
    const SSTIEntityVariableData& rhs
  )
  {
    if (this == &rhs) {
      return *this;
    }

    mScmResource = rhs.mScmResource;
    mMeshBlueprint = rhs.mMeshBlueprint;
    mScale = rhs.mScale;
    mHealth = rhs.mHealth;
    mMaxHealth = rhs.mMaxHealth;
    mIsBeingBuilt = rhs.mIsBeingBuilt;
    mIsDead = rhs.mIsDead;
    mRequestRefreshUI = rhs.mRequestRefreshUI;
    mCurTransform = rhs.mCurTransform;
    mLastTransform = rhs.mLastTransform;
    mCurImpactValue = rhs.mCurImpactValue;
    mFractionComplete = rhs.mFractionComplete;
    mAttachmentParentRef = rhs.mAttachmentParentRef;
    mAuxValueVector.AssignFrom(rhs.mAuxValueVector);
    mScrollBeatStart = rhs.mScrollBeatStart;
    mScrollBeatEnd = rhs.mScrollBeatEnd;
    mAmbientSound = rhs.mAmbientSound;
    mRumbleSound = rhs.mRumbleSound;
    mVisibilityHidden = rhs.mVisibilityHidden;
    mVisibilityMode = rhs.mVisibilityMode;
    mLayerMask = rhs.mLayerMask;
    SIM_SharedWrite(mUsingAltFootprint, rhs.mUsingAltFootprint);
    // FAF FA-Binary-Patches #134: the copy moves the whole footprint-flags word, so
    // FAF's forced-alt-footprint byte reaches the copy too.
    SIM_SharedWrite(mUsingAltFootprintSecondary, rhs.mUsingAltFootprintSecondary);
    mUnderlayTexture = rhs.mUnderlayTexture;
    mIntelAttributes = rhs.mIntelAttributes;
    return *this;
  }

  namespace
  {
    /**
     * The first FAF game version whose exe carries FA-Binary-Patches #134 (the alt-footprint flags as an int).
     */
    constexpr int kFafGameVersionFootprintWord = 3840;

    /**
     * Whether the alt-footprint flags go into the archive as an int (FA-Binary-Patches #134) rather than the one bool
     * byte the 3835 exe reads and writes (vtable slot 0x38): sessions of game version 3840 and later, and keyframes.
     */
    [[nodiscard]] bool UsesFootprintWord()
    {
      return gSimExactArchive.load(std::memory_order_relaxed) ||
        SCFA_GetSessionGameVersion() >= kFafGameVersionFootprintWord;
    }
  } // namespace

  /**
   * Deserializes the version-2 reflected payload in the same field order used
   * by `MemberSerialize` and rejects older serializer versions.
   */
  void SSTIEntityVariableData::MemberDeserialize(
    scfa::ReadArchive* const archive,
    const int version
  )
  {
    if (version < 2) {
      throw scfa::SerializationError("Unsupported release.");
    }

    const scfa::RRef ownerRef{};

    archive->ReadPointerShared(&mScmResource, &ownerRef);

    RMeshBlueprint* meshBlueprint = const_cast<RMeshBlueprint*>(mMeshBlueprint);
    (void)archive->ReadPointer(&meshBlueprint, &ownerRef);
    mMeshBlueprint = meshBlueprint;

    scfa::RType* const vector3Type = scfa::RTypeOf<moho::math::Vector3f>();
    SCFA_ASSERT(vector3Type != nullptr);
    archive->Read(vector3Type, &mScale, ownerRef);
    archive->ReadFloat(&mHealth);
    archive->ReadFloat(&mMaxHealth);
    ReadBoolByte(archive, mIsBeingBuilt);
    ReadBoolByte(archive, mIsDead);
    ReadBoolByte(archive, mRequestRefreshUI);

    scfa::RType* const transformType = scfa::RTypeOf<moho::VTransform>();
    SCFA_ASSERT(transformType != nullptr);
    archive->Read(transformType, &mCurTransform, ownerRef);
    archive->Read(transformType, &mLastTransform, ownerRef);
    archive->ReadFloat(&mCurImpactValue);
    archive->ReadFloat(&mFractionComplete);

    scfa::RType* const entIdType = ResolveEntIdType();
    SCFA_ASSERT(entIdType != nullptr);
    archive->Read(entIdType, &mAttachmentParentRef, ownerRef);

    scfa::RType* const attachInfoType = ResolveAttachInfoVectorType();
    SCFA_ASSERT(attachInfoType != nullptr);
    archive->Read(attachInfoType, &mAuxValueVector, ownerRef);

    archive->ReadFloat(&mScrollBeatStart.x);
    archive->ReadFloat(&mScrollBeatStart.y);
    archive->ReadFloat(&mScrollBeatEnd.x);
    archive->ReadFloat(&mScrollBeatEnd.y);

    (void)archive->ReadPointer(&mAmbientSound, &ownerRef);
    (void)archive->ReadPointer(&mRumbleSound, &ownerRef);

    ReadBoolByte(archive, mVisibilityHidden);

    scfa::RType* const visibilityModeType = ResolveVisibilityModeType();
    SCFA_ASSERT(visibilityModeType != nullptr);
    archive->Read(visibilityModeType, &mVisibilityMode, ownerRef);

    scfa::RType* const layerType = ResolveLayerType();
    SCFA_ASSERT(layerType != nullptr);
    archive->Read(layerType, &mLayerMask, ownerRef);

    if (UsesFootprintWord()) {
      // FAF FA-Binary-Patches #134 (Serialize add patched entity var dat fields, game version 3840):
      // the footprint flags are one `int`: the alt-footprint byte, then FAF's forced-alt-footprint
      // byte. No writer puts anything in the upper two bytes.
      int footprintFlags = 0;
      archive->ReadInt(&footprintFlags);
      const auto footprintWord = static_cast<std::uint32_t>(footprintFlags);
      SIM_SharedWrite(mUsingAltFootprint, static_cast<std::uint8_t>(footprintWord));
      SIM_SharedWrite(mUsingAltFootprintSecondary, static_cast<std::uint8_t>(footprintWord >> 8));
    } else {
      // Game version 3835: the alt-footprint byte alone, as a bool.
      bool usingAltFootprint = false;
      archive->ReadBool(&usingAltFootprint);
      SIM_SharedWrite(mUsingAltFootprint, static_cast<std::uint8_t>(usingAltFootprint ? 1u : 0u));
    }

    scfa::RType* const attributesType = ResolveEntityAttributesType();
    SCFA_ASSERT(attributesType != nullptr);
    archive->Read(attributesType, &mIntelAttributes, ownerRef);
  }

  void SSTIEntityVariableData::MemberSerialize(
    scfa::WriteArchive* const archive,
    const int version
  )
  {
    if (version < 2) {
      throw scfa::SerializationError("Unsupported release.");
    }

    const scfa::RRef ownerRef{};

    // The reflected type has to be the one the reflection system registered
    // against `typeid(T)`, because that is the `RType` the load/save-construct
    // hooks were installed on -- resolving it by *name* can hand back a
    // different descriptor, and then the reader silently falls through to
    // default construction.
    archive->WritePointer<moho::RScmResource>(
      const_cast<RScmResource*>(mScmResource.get()), scfa::TrackedPointerState::Shared, ownerRef
    );

    archive->WritePointer<moho::RMeshBlueprint>(
      const_cast<RMeshBlueprint*>(mMeshBlueprint), scfa::TrackedPointerState::Unowned, ownerRef
    );

    scfa::RType* const vector3Type = scfa::RTypeOf<moho::math::Vector3f>();
    SCFA_ASSERT(vector3Type != nullptr);
    archive->Write(vector3Type, &mScale, ownerRef);
    archive->WriteFloat(mHealth);
    archive->WriteFloat(mMaxHealth);
    archive->WriteBool(mIsBeingBuilt != 0u);
    archive->WriteBool(mIsDead != 0u);
    archive->WriteBool(mRequestRefreshUI != 0u);

    scfa::RType* const transformType = scfa::RTypeOf<moho::VTransform>();
    SCFA_ASSERT(transformType != nullptr);
    archive->Write(transformType, &mCurTransform, ownerRef);
    archive->Write(transformType, &mLastTransform, ownerRef);
    archive->WriteFloat(mCurImpactValue);
    archive->WriteFloat(mFractionComplete);

    scfa::RType* const entIdType = ResolveEntIdType();
    SCFA_ASSERT(entIdType != nullptr);
    archive->Write(entIdType, &mAttachmentParentRef, ownerRef);

    scfa::RType* const attachInfoType = ResolveAttachInfoVectorType();
    SCFA_ASSERT(attachInfoType != nullptr);
    archive->Write(attachInfoType, &mAuxValueVector, ownerRef);

    archive->WriteFloat(mScrollBeatStart.x);
    archive->WriteFloat(mScrollBeatStart.y);
    archive->WriteFloat(mScrollBeatEnd.x);
    archive->WriteFloat(mScrollBeatEnd.y);

    archive->WritePointer<moho::CSndParams>(mAmbientSound, scfa::TrackedPointerState::Unowned, ownerRef);

    archive->WritePointer<moho::CSndParams>(mRumbleSound, scfa::TrackedPointerState::Unowned, ownerRef);

    archive->WriteBool(mVisibilityHidden != 0u);

    scfa::RType* const visibilityModeType = ResolveVisibilityModeType();
    SCFA_ASSERT(visibilityModeType != nullptr);
    archive->Write(visibilityModeType, &mVisibilityMode, ownerRef);

    scfa::RType* const layerType = ResolveLayerType();
    SCFA_ASSERT(layerType != nullptr);
    archive->Write(layerType, &mLayerMask, ownerRef);

    // FAF FA-Binary-Patches #134 (Serialize add patched entity var dat fields, game version 3840):
    // written with `WriteInt` instead of `WriteBool`. The patch only swapped the call, so the
    // value is still the zero-extended alt-footprint byte.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      // Added in our engine implementation (replay keyframes): the second byte too; the patched
      // save above loses it.
      archive->WriteInt(static_cast<int>(mUsingAltFootprint) | (static_cast<int>(mUsingAltFootprintSecondary) << 8));
    } else if (UsesFootprintWord()) {
      archive->WriteInt(static_cast<int>(mUsingAltFootprint));
    } else {
      // Game version 3835: one bool byte, as that exe writes it (`WriteBool`).
      archive->WriteBool(mUsingAltFootprint != 0u);
    }

    scfa::RType* const attributesType = ResolveEntityAttributesType();
    SCFA_ASSERT(attributesType != nullptr);
    archive->Write(attributesType, &mIntelAttributes, ownerRef);
  }

  bool SSTIEntityVariableData::UsesUnderwaterReconGrid() const noexcept
  {
    return (mLayerMask & kUserEntityUnderwaterLayerMaskBits) != 0u;
  }

#if SCFA_ARCH_64BIT // sim_SyncEntityDelta
  void SSTIEntityHotData::CaptureFrom(
    const SSTIEntityVariableData& data
  ) noexcept
  {
    mCurTransform = data.mCurTransform;
    mLastTransform = data.mLastTransform;
    mScale = data.mScale;
    mHealth = data.mHealth;
    mMaxHealth = data.mMaxHealth;
    mCurImpactValue = data.mCurImpactValue;
    mFractionComplete = data.mFractionComplete;
    mAttachmentParentRef = data.mAttachmentParentRef;
    mScrollBeatStart = data.mScrollBeatStart;
    mScrollBeatEnd = data.mScrollBeatEnd;
    mLayerMask = data.mLayerMask;
    mVisibilityMode = data.mVisibilityMode;
    mIsBeingBuilt = data.mIsBeingBuilt;
    mIsDead = data.mIsDead;
    mRequestRefreshUI = data.mRequestRefreshUI;
    mVisibilityHidden = data.mVisibilityHidden;
    SIM_SharedWrite(mUsingAltFootprint, data.mUsingAltFootprint);
    SIM_SharedWrite(mUsingAltFootprintSecondary, data.mUsingAltFootprintSecondary);
  }

  void SSTIEntityHotData::ApplyTo(
    SSTIEntityVariableData& data
  ) const noexcept
  {
    data.mCurTransform = mCurTransform;
    data.mLastTransform = mLastTransform;
    data.mScale = mScale;
    data.mHealth = mHealth;
    data.mMaxHealth = mMaxHealth;
    data.mCurImpactValue = mCurImpactValue;
    data.mFractionComplete = mFractionComplete;
    data.mAttachmentParentRef = mAttachmentParentRef;
    data.mScrollBeatStart = mScrollBeatStart;
    data.mScrollBeatEnd = mScrollBeatEnd;
    data.mLayerMask = mLayerMask;
    data.mVisibilityMode = mVisibilityMode;
    data.mIsBeingBuilt = mIsBeingBuilt;
    data.mIsDead = mIsDead;
    data.mRequestRefreshUI = mRequestRefreshUI;
    data.mVisibilityHidden = mVisibilityHidden;
    SIM_SharedWrite(data.mUsingAltFootprint, mUsingAltFootprint);
    SIM_SharedWrite(data.mUsingAltFootprintSecondary, mUsingAltFootprintSecondary);
  }
#endif

  /**
   * Constructs/preregisters RTTI metadata for `SSTIEntityAttachInfo`.
   */
  scfa::RType* preregister_SSTIEntityAttachInfoTypeInfo()
  {
    static SSTIEntityAttachInfoTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(SSTIEntityAttachInfo), &typeInfo);
    SSTIEntityAttachInfo::sType = &typeInfo;
    return &typeInfo;
  }

  /**
   * Constructs/preregisters RTTI metadata for `EntityAttributes`.
   */
  scfa::RType* preregister_EntityAttributesTypeInfo()
  {
    static EntityAttributesTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(SSTIIntelAttributes), &typeInfo);
    return &typeInfo;
  }

  /**
   * Constructs/preregisters RTTI metadata for `SSTIEntityVariableData`.
   */
  scfa::RType* preregister_SSTIEntityVariableDataTypeInfo()
  {
    static SSTIEntityVariableDataTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(SSTIEntityVariableData), &typeInfo);
    return &typeInfo;
  }

  SSTIEntityVariableDataTypeInfo::~SSTIEntityVariableDataTypeInfo() = default;

  const char* SSTIEntityVariableDataTypeInfo::GetName() const
  {
    return "SSTIEntityVariableData";
  }

  void SSTIEntityVariableDataTypeInfo::Init()
  {
    size_ = sizeof(SSTIEntityVariableData);
    scfa::RType::Init();
    version_ = 2;
    Finish();
  }

  /**
   * Cached reflected `SSTIEntityAttachInfo` lane.
   */
  scfa::RType* SSTIEntityAttachInfo::sType = nullptr;
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_SSTIEntityAttachInfoTypeInfo_a1a5ff,
  moho::preregister_SSTIEntityAttachInfoTypeInfo
)
SCFA_PREREGISTER_INIT(
  preregister_EntityAttributesTypeInfo_a1a5ff,
  moho::preregister_EntityAttributesTypeInfo
)
SCFA_PREREGISTER_INIT(
  preregister_SSTIEntityVariableDataTypeInfo_a1a5ff,
  moho::preregister_SSTIEntityVariableDataTypeInfo
)

namespace moho
{
  struct SSTIEntityVariableDataSerializer : scfa::SerSaveLoadHelper<SSTIEntityVariableData>
  {};
} // namespace moho

namespace
{
  moho::SSTIEntityVariableDataSerializer gSSTIEntityVariableDataSerializer;
} // namespace
