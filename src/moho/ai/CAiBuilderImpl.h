// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/PartSlab.h"
#include <cstddef>
#include <cstdint>

#include "legacy/containers/Map.h"
#include "moho/ai/IAiBuilder.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace scfa
{
  class ReadArchive;
  class RRef;
  class SerConstructResult;
} // namespace scfa

namespace moho
{
  class Unit;

  /**
   * The rebuild queue: encoded cell position (`x * 10000 + z`) -> the blueprint
   * to rebuild there.
   */
  using SBuilderRebuildMap = fa::map<std::uint32_t, const RUnitBlueprint*>;

  class CAiBuilderImpl : public IAiBuilder
  {
  public:
    /**
     * Added in our engine implementation (sim_UnitParts, 64-bit): one made for a unit while its part scope is
     * open sits in the block behind the unit (moho/core/PartSlab.h).
     */
    SCFA_PART_SLAB_ALLOCATED
    CAiBuilderImpl();

    explicit CAiBuilderImpl(Unit* unit);

    ~CAiBuilderImpl() override;

    /**
     * Builds a new `CAiBuilderImpl` for an archive load and hands it back unowned; its
     * members are loaded over it afterwards.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Reads serialized builder state lanes and marks the factory queue dirty.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Writes serialized builder state lanes.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    [[nodiscard]]
    bool BuilderIsFactory() const override;

    void BuilderSetIsFactory(bool isFactory) override;

    void BuilderSetUpInitialRally() override;

    void BuilderValidateFactoryCommandQueue() override;

    [[nodiscard]]
    bool BuilderIsFactoryQueueEmpty() const override;

    [[nodiscard]]
    bool BuilderIsFactoryQueueDirty() const override;

    void BuilderSetFactoryQueueDirty(bool dirty) override;
    /**
     * `mFactoryQueueDirty = 1`, and the owner unit's queue hint (added in our engine
     * implementation, sim_QueueHint).
     */
    void MarkFactoryQueueDirty() noexcept;

    [[nodiscard]]
    fa::vector<WeakPtr<CUnitCommand>>& BuilderGetFactoryCommandQueue() override;

    [[nodiscard]]
    bool BuilderIsBusy() const override;

    void BuilderAddFactoryCommand(CUnitCommand* command, int index) override;

    [[nodiscard]]
    bool BuilderContainsCommand(CUnitCommand* command) override;

    [[nodiscard]]
    CUnitCommand* BuilderGetFactoryCommand(int index) override;

    void BuilderRemoveFactoryCommand(CUnitCommand* command) override;

    void BuilderClearFactoryCommandQueue() override;

    void BuilderSetAimTarget(moho::math::Vector3f target) override;

    [[nodiscard]]
    moho::math::Vector3f BuilderGetAimTarget() const override;

    void BuilderSetOnTarget(bool onTarget) override;

    [[nodiscard]]
    bool BuilderGetOnTarget() const override;

    void BuilderAddRebuildStructure(const SOCellPos& cellPos, const RUnitBlueprint* blueprint) override;

    void BuilderRemoveRebuildStructure(const SOCellPos& cellPos) override;

    void BuilderClearRebuildStructure() override;

    [[nodiscard]]
    const RUnitBlueprint* BuilderGetNextRebuildStructure(SOCellPos& outCellPos) override;

  public:
    static scfa::RType* sType;

    std::uint8_t mIsFactory;
    std::uint8_t mIsOnTarget;
    std::uint8_t mFactoryQueueDirty;
    moho::math::Vector3f mAimTarget;
    Unit* mOwnerUnit;
    SBuilderRebuildMap mRebuildStructures;
    fa::vector<WeakPtr<CUnitCommand>> mFactoryCommands;
  };
} // namespace moho
