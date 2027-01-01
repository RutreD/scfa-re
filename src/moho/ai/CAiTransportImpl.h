// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/PartSlab.h"
#include <cstddef>
#include <cstdint>

#include "legacy/containers/Vector.h"
#include "moho/ai/IFormationInstance.h"
#include "moho/ai/IAiTransport.h"
#include "moho/ai/SAiReservedTransportBone.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/misc/WeakPtr.h"
#include "moho/entity/Entity.h"
#include "moho/math/Quaternion.h"

namespace scfa
{
  class ReadArchive;
  class SerConstructResult;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  struct RUnitBlueprint;
  struct SCoordsVec2;
  struct SOCellPos;

  enum class ETransportClass : std::int32_t
  {
    TRANSPORTCLASS_1 = 1,
    TRANSPORTCLASS_2 = 2,
    TRANSPORTCLASS_3 = 3,
    TRANSPORTCLASS_4 = 4,
    TRANSPORTCLASS_SPECIAL = 5,
  };

  /**
   * Attach-point record used by transport slot assignment.
   */
  struct SAttachPoint
  {
    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    std::uint32_t index;
    moho::math::Vector3f localPos;
    float distSq;
  };

  struct STransportPickUpInfo
  {
    /**
     * Initializes fallback position/orientation lanes and resets pickup-unit
     * set storage to an empty inline-backed state.
     */
    STransportPickUpInfo();

    /**
     * Linear-scans pickup storage for `unit`, comparing owning-unit pointers
     * rather than binary-searching by entity id.
     */
    [[nodiscard]] bool HasUnit(const Unit* unit) const noexcept;

    /**
     * Removes one matching unit from pickup storage (if present) and clears the
     * `mHasSpace` flag when pickup storage becomes empty.
     */
    void RemoveUnit(Unit* unit) noexcept;

    /**
     * Reads `mFallbackPos` (SCoordsVec2), `mOri` (Quaternionf), `mPos` (Vector3f), `mUnits` (EntitySetTemplate<Unit>),
     * and `mHasSpace` (bool) from the archive via cached RType lookups.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Writes `mFallbackPos` (SCoordsVec2), `mOri` (Quaternionf), `mPos` (Vector3f), `mUnits` (EntitySetTemplate<Unit>),
     * and `mHasSpace` (bool) into the archive via cached RType lookups.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    EntitySetTemplate<Unit> mUnits;
    SCoordsVec2 mFallbackPos;
    moho::math::Quaternionf mOri;
    moho::math::Vector3f mPos;
    std::uint8_t mHasSpace;
  };

  class CAiTransportImpl : public IAiTransport
  {
  public:
    /**
     * Added in our engine implementation (sim_UnitParts, 64-bit): one made for a unit while its part scope is
     * open sits in the block behind the unit (moho/core/PartSlab.h).
     */
    SCFA_PART_SLAB_ALLOCATED
    /**
     * Initializes transport runtime lanes, and when `unit` is provided also
     * derives category flags, attach-point buckets, and entity-set registry links.
     */
    explicit CAiTransportImpl(Unit* unit = nullptr);

    /**
     * Allocates one `CAiTransportImpl` instance and publishes it via
     * `SerConstructResult::SetUnowned`.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Loads runtime transport state lanes from the read archive.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves runtime transport state lanes into the write archive.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Clears transport waiting-formation state and destroys live stored units
     * before regular member/base teardown.
     */
    ~CAiTransportImpl() override;

    bool TransportIsAirStagingPlatform() const override;

    bool TransportIsTeleporter() const override;

    EntitySetTemplate<Unit> TransportGetLoadedUnits(bool) const override;

    void TransportAddPickupUnits(const EntitySetTemplate<Unit>&, SCoordsVec2) override;

    void TransportRemovePickupUnit(Unit*, bool) override;

    void TransportRemoveUnitReservation(Unit*) override;

    unsigned int TransportGetPickupUnitCount() const override;

    EntitySetTemplate<Unit> TransportGetPickupUnits() override;

    bool TransportCanCarryUnit(Unit*) const override;

    bool TransportHasSpaceFor(const RUnitBlueprint*) override;

    bool TransportAssignSlot(Unit*, int) override;

    bool TransportAttachUnit(Unit*) override;

    bool TransportDetachUnit(Unit*) override;

    EntitySetTemplate<Unit> TransportDetachAllUnits(bool) override;

    bool TransportIsUnitAssignedForPickup(Unit*) const override;

    SOCellPos TransportGetPickupUnitPos(Unit*) const override;

    void TransportAtPickupPosition() override;

    bool TransportIsReadyForUnit(Unit*) const override;

    int TransportGetAttachBone(Unit*) const override;

    SOCellPos TransportGetAttachPosition(Unit*) const override;

    moho::math::Vector3f TransportGetAttachBonePosition(Unit*) const override;

    VTransform TransportGetAttachBoneTransform(Unit*) const override;

    moho::math::Vector3f TransportGetAttachFacing(Unit*) const override;

    moho::math::Vector3f TransportGetPickupFacing() const override;

    void TransportAddToStorage(Unit*) override;

    void TransportRemoveFromStorage(Unit*, VTransform&) override;

    EntitySetTemplate<Unit> TransportGetStoredUnits() const override;

    bool TransportIsStoredUnit(Unit*) const override;

    bool TransportHasAvailableStorage() const override;

    int TransportReserveStorage(Unit*, moho::math::Vector3f&, moho::math::Vector3f&, float&) override;

    void TransportClearReservation(Unit*) override;

    void TransportResetReservation() override;

    void TransportUnreserveUnattachedSpots() override;

    void TransportRemoveFromWaitingList(Unit*) override;

    EntitySetTemplate<Unit> TransportGetUnitsWaitingForPickup() const override;

    IFormationInstance* TransportGetWaitingFormation() const override;

    void TransportGenerateWaitingFormationForUnits(const EntitySetTemplate<Unit>&) override;

    void TransportClearWaitingFormation() override;

    void TranspotSetTeleportDest(Unit*) override;

    moho::math::Vector3f TransportGetTeleportDest() const override;

    Unit* TransportGetTeleportBeacon() const override;

    bool TransportIsTeleportBeaconReady() const override;

  private:
    /**
     * Scans transport skeleton bones and buckets attach indices by bone-name
     * tag into launch/class/generic attach vectors.
     */
    void SetUpAttachPoints();

    const SAiReservedTransportBone* GetReservedBone(Unit*) const;

    /**
     * Returns the bone on the *carried unit* that it should hang by: the index of its own "AttachPoint" bone, else `0`
     * when the unit can fly, else `-1` for the blueprint centre-height anchor.
     */
    int GetBestAttachPoint(Unit*) const;

    void AttachUnitToBone(Unit* unit, unsigned int transportBoneIndex, unsigned int attachBoneIndex);

    bool TransportValidateType(const RUnitBlueprint*) const;

    void TransportFindAttachList(
      int unitClass,
      fa::vector<SAttachPoint>& attachPoints,
      fa::vector<SAttachPoint>& outAttachPoints,
      int& outAttachSize
    );

    /**
     * Rebuilds one destination attach-point vector from source lanes using the
     * same zero-init + resize + copy sequence as the VC8 helper constructor.
     */
    static fa::vector<SAttachPoint>*
    CopyAttachPointVector(const fa::vector<SAttachPoint>& source, fa::vector<SAttachPoint>& destination);

    fa::vector<int> GetClosestAttachPointsTo(fa::vector<SAttachPoint> attachPoints, int hookIndex, int attachSize);

    bool IsBoneReserved(fa::vector<int> boneIndices);

    void ReserveBone(
      unsigned int bestAttachBoneIndex,
      Unit* unit,
      unsigned int transportBoneIndex,
      fa::vector<int> boneIndices
    );

  public:
    static scfa::RType* sType;

    Unit* mUnit;
    EntitySetTemplate<Unit> mUnitSet30;
    EntitySetTemplate<Unit> mStoredUnits;
    EntitySetTemplate<Unit> mUnitSet80;
    STransportPickUpInfo mPickupInfo;
    WeakPtr<Unit> mTeleportBeacon;
    std::uint8_t mStagingPlatform;
    std::uint8_t mTeleportation;
    std::int32_t mAttachpoints;
    std::int32_t mNextGeneric;
    std::int32_t mLaunchAttachIndex;
    std::int32_t mGenericOverflow;
    fa::vector<SAiReservedTransportBone> mReservedBones;
    IFormationInstance* mWaitingFormation;
    moho::math::Vector3f mPickupFacing;
    fa::vector<SAttachPoint> mGenericAttachPoints;
    fa::vector<SAttachPoint> mClass1AttachPoints;
    fa::vector<SAttachPoint> mClass2AttachPoints;
    fa::vector<SAttachPoint> mClass3AttachPoints;
    fa::vector<SAttachPoint> mClass4AttachPoints;
    fa::vector<SAttachPoint> mClassSAttachPoints;
    fa::vector<SAttachPoint> mLaunchAttachPoints;
  };
} // namespace moho
