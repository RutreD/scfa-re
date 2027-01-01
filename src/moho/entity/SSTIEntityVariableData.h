// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/entity/EntityAttributes.h"
#include "moho/render/camera/VTransform.h"
#include "moho/math/Vector2.h"
#include "moho/math/Vector3.h"

namespace moho
{
  class CD3DBatchTexture;
  class CSndParams;
  struct RMeshBlueprint;
  struct REntityBlueprint;
  class RScmResource;

  /**
   * The create packet the sim hands to every UI-side entity constructor.
   * `SCreateUnitParams` (SimDriver.h) extends it with the unit constant
   * data, which is why this lives here rather than next to `UserEntity`:
   * both headers already include this one.
   */
  struct SCreateEntityParams
  {
    std::uint32_t mEntityId = 0;
    const REntityBlueprint* mBlueprint = nullptr;
    std::uint32_t mTickCreated = 0;
  };

  /**
   * Attachment entity-id record for `moho::SSTIEntityAttachInfo`, used by
   * `scfa::RRef_SSTIEntityAttachInfo` and the
   * `scfa::fastvector<SSTIEntityAttachInfo>` lane embedded in
   * `SSTIEntityVariableData`. The serializer passes the record address to EntId
   * serialization; the indexed vector uses a four-byte element stride.
   *
   * Resolved: `SSTIEntityAttachInfoSerializer::Deserialize`/`::Serialize` pass
   * this struct's address directly as the object pointer to
   * `scfa::ReadArchive::Read`/`scfa::WriteArchive::Write` against `moho::EntId`'s
   * reflected type -- the whole 4-byte struct IS an `EntId` (the entity this
   * info is attached to). Stored as the raw `std::int32_t` underlying type
   * rather than `moho::EntId` itself to avoid including `Entity.h` here, which
   * already includes this header.
   */
  struct SSTIEntityAttachInfo
  {
    static scfa::RType* sType;
    std::int32_t mAttachedEntityId{};
  };

  enum class EUserEntityVisibilityMode : std::int32_t
  {
    Hidden = 1,
    MapPlayableRect = 2,
    ReconGrid = 4
  };

  inline constexpr std::uint32_t kUserEntityUnderwaterLayerMaskBits = 0x6u;

  /**
   * shape for replicated user-entity variable payload. Constructor/dtor/copy
   * are lifted from:
   */
  struct SSTIEntityVariableData
  {
    static scfa::RType* sType;

    /**
     * Seeds default replicated variable state for new entities.
     */
    SSTIEntityVariableData();

    /**
     * Added in our engine implementation: asks for a payload whose plain fields are left for an
     * assignment to write.
     */
    struct SUnfilled
    {};
    explicit SSTIEntityVariableData(SUnfilled);

    /**
     * Releases shared refs and frees dynamic aux-value storage.
     */
    ~SSTIEntityVariableData();

    /**
     * Copy-constructs one replicated variable payload, giving the copy its own aux-value buffer. `mAuxValueVector` has
     * one inline element.
     */
    SSTIEntityVariableData(const SSTIEntityVariableData& rhs);

    /**
     * Copies replicated variable payload including aux-value buffer.
     */
    SSTIEntityVariableData& operator=(const SSTIEntityVariableData& rhs);

    /**
     * Deserializes replicated variable payload lanes using reflection RTTI.
     * Rejects serializer versions older than 2.
     */
    void MemberDeserialize(scfa::ReadArchive* archive, int version);

    /**
     * Serializes replicated variable payload lanes using reflection RTTI.
     * Rejects serializer versions older than 2.
     */
    void MemberSerialize(scfa::WriteArchive* archive, int version);

    [[nodiscard]] bool UsesUnderwaterReconGrid() const noexcept;

    /**
     * Changed in our engine implementation: every member the short sync record reads
     * (SSTIEntityHotData) sits in the first 152 bytes. The field x phase recording (109-mfp) showed the sync step
     * reading a line of its own only for the scroll lanes and the attachment-id list: with those moved in front, a
     * step's sync of an unattached entity reads fewer cache lines.
     */
    ELayer mLayerMask;
    std::uint8_t mUsingAltFootprint;
    /**
     * A script forces the second footprint (`Unit:ForceAltFootprint`). Changed in our engine implementation: every copy
     * of the record takes it along.
     */
    std::uint8_t mUsingAltFootprintSecondary;
    std::uint8_t mVisibilityHidden;
    VTransform mCurTransform;
    VTransform mLastTransform;
    std::uint32_t mAttachmentParentRef;
    float mHealth;
    std::shared_ptr<CD3DBatchTexture> mUnderlayTexture;
    const RMeshBlueprint* mMeshBlueprint;
    float mMaxHealth;
    std::uint8_t mIsBeingBuilt;
    std::uint8_t mIsDead;
    std::uint8_t mRequestRefreshUI;
    /**
     * Would tell a kill from an ordinary death. Nothing sets it, so a copy of the record starts with 0 too.
     */
    std::uint8_t mDestroyedByKill;
    float mFractionComplete;
    float mCurImpactValue;
    EUserEntityVisibilityMode mVisibilityMode;
    moho::math::Vector3f mScale;
    /**
     * Texture-scroll UV at the start and at the end of the beat.
     * `UserEntity::GetInterpolatedScroll` renders
     * `start + (end - start) * alpha`, which is why every `Entity` mutator
     * shifts the end lane into the start lane before writing a new end.
     */
    moho::math::Vector2f mScrollBeatStart;
    moho::math::Vector2f mScrollBeatEnd;
    std::shared_ptr<RScmResource> mScmResource;
    scfa::fastvector_n<SSTIEntityAttachInfo, 1> mAuxValueVector;
    CSndParams* mAmbientSound;
    CSndParams* mRumbleSound;
    EntityAttributes mIntelAttributes;
  };

#if SCFA_ARCH_64BIT
  /**
   * In 64-bit builds the short record's members fit in the first 152 bytes.
   */
  static_assert(offsetof(SSTIEntityVariableData, mScrollBeatEnd) + sizeof(moho::math::Vector2f) <= 152);
#endif

#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (sim_SyncEntityDelta, 64-bit): every member of `SSTIEntityVariableData` that
   * its assignment copies, except the seven that change only through the paths that clear
   * `Entity::mEntityColdSent`: the mesh and its blueprint, the underlay texture, the attachment ids, the two sounds
   * and the intel attributes. A record made of the client's copy with these applied over it is the record a whole
   * one would have been.
   */
  struct SSTIEntityHotData
  {
    VTransform mCurTransform;
    VTransform mLastTransform;
    moho::math::Vector3f mScale;
    float mHealth = 0.0f;
    float mMaxHealth = 0.0f;
    float mCurImpactValue = 0.0f;
    float mFractionComplete = 0.0f;
    std::uint32_t mAttachmentParentRef = 0;
    moho::math::Vector2f mScrollBeatStart;
    moho::math::Vector2f mScrollBeatEnd;
    ELayer mLayerMask{};
    EUserEntityVisibilityMode mVisibilityMode{};
    std::uint8_t mIsBeingBuilt = 0;
    std::uint8_t mIsDead = 0;
    std::uint8_t mRequestRefreshUI = 0;
    std::uint8_t mVisibilityHidden = 0;
    std::uint8_t mUsingAltFootprint = 0;
    std::uint8_t mUsingAltFootprintSecondary = 0;

    void CaptureFrom(const SSTIEntityVariableData& data) noexcept;
    void ApplyTo(SSTIEntityVariableData& data) const noexcept;
  };
#endif

  class SSTIEntityVariableDataTypeInfo : public scfa::RType
  {
  public:
    ~SSTIEntityVariableDataTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  /**
   * Constructs/preregisters RTTI metadata for `SSTIEntityAttachInfo`.
   */
  [[nodiscard]] scfa::RType* preregister_SSTIEntityAttachInfoTypeInfo();

  /**
   * Constructs/preregisters RTTI metadata for `EntityAttributes`.
   */
  [[nodiscard]] scfa::RType* preregister_EntityAttributesTypeInfo();

  /**
   * Constructs/preregisters RTTI metadata for `SSTIEntityVariableData`.
   */
  [[nodiscard]] scfa::RType* preregister_SSTIEntityVariableDataTypeInfo();
} // namespace moho
