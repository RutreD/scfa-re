// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/PartSlab.h"
#include <cstddef>
#include <cstdint>

#include "legacy/containers/Vector.h"
#include "moho/ai/IAiSiloBuild.h"
#include "moho/misc/CEconomyEvent.h"

namespace scfa
{
  class RType;
  class ReadArchive;
  class WriteArchive;
  class SerConstructResult;
} // namespace scfa

namespace moho
{
  class Unit;
  class UnitWeapon;

  enum ESiloBuildStage : std::int32_t
  {
    SBS_Idle = 0,
    SBS_Prepare = 1,
    SBS_Active = 2,
    SBS_Finish = 3,
  };

  struct SSiloBuildInfo
  {
    static scfa::RType* sType;

    /**
     * Loads one silo slot payload from archive lanes.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves one silo slot payload into archive lanes.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    UnitWeapon* mWeapon;
    std::int32_t mAmmo;
    std::int32_t mMaxStorageCount;
  };

  /**
   * The queued silo types: an `fa::list` of `ESiloType` -- the same instantiation the reflection side
   * (`CAiSiloBuildImplTypeInfo.cpp`) already names.
   */
  using SSiloTypeList = fa::list<ESiloType>;

  class CAiSiloBuildImpl : public IAiSiloBuild
  {
  public:
    /**
     * Added in our engine implementation (sim_UnitParts, 64-bit): one made for a unit while its part scope is
     * open sits in the block behind the unit (moho/core/PartSlab.h).
     */
    SCFA_PART_SLAB_ALLOCATED
    /**
     * Constructs an empty silo-build implementation for archive load paths.
     */
    CAiSiloBuildImpl();

    /**
     * Initializes silo slots/queue state and refreshes linked weapon info.
     */
    explicit CAiSiloBuildImpl(Unit* unit);

    ~CAiSiloBuildImpl() override;

    void SiloUpdateProjectileBlueprint() override;

    [[nodiscard]]
    bool SiloIsBusy(ESiloType type) const override;

    [[nodiscard]]
    bool SiloIsFull(ESiloType type) const override;

    [[nodiscard]]
    std::int32_t SiloGetBuildCount(ESiloType type) const override;

    [[nodiscard]]
    std::int32_t SiloGetStorageCount(ESiloType type) const override;

    [[nodiscard]]
    std::int32_t SiloGetMaxStorageCount(ESiloType type) const override;

    void SiloAdjustStorageCount(ESiloType type, std::int32_t delta) override;

    [[nodiscard]]
    bool SiloAddBuild(ESiloType type) override;

    void SiloTick() override;

    void SiloAssistWithResource(const SEconValue& value) override;

    void SiloStopBuild() override;

    /**
     * Allocates one silo-build implementation object for serializer construct
     * callbacks and publishes it to the construct result.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Loads reflected silo-build implementation state from archive lanes.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves reflected silo-build implementation state into archive lanes.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  public:
    static scfa::RType* sType;

    Unit* mUnit;
    SSiloBuildInfo mSiloInfo[2];
    SSiloTypeList mSiloTypes;
    CEconRequest* mRequest;
    ESiloBuildStage mState;
    SEconValue mSegmentCost;
    SEconValue mSegmentSpent;
    float mSegments;
    /**
     * The FAF hot-patches that replace SiloAssistWithResource and SiloTick's
     * SBS_Active arm, plus GiveNukeSiloAmmo's segment setter, all read and
     * write it as a float of fractional
     * segments. The unpatched serializers still move it with ReadInt/WriteInt.
     */
    float mCurSegments;
  };
} // namespace moho
