// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/VisibilityOracle.h"

#include <algorithm>
#include <bit>

#include "moho/ai/IAiReconDB.h"
#include "moho/entity/EVisibilityModeTypeInfo.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityDb.h"
#include "moho/math/GridPos.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CIntelGrid.h"
#include "moho/sim/EAllianceTypeInfo.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/Unit.h"

// Added in our engine implementation, server mode: see VisibilityOracle.h. Each step
// cites the function it reproduces; every write those functions make to the entity is a
// local value here.

namespace scfa::remote
{
  namespace
  {
    [[nodiscard]] const moho::CArmyImpl* ArmyAt(
      const moho::Sim& sim,
      const std::int32_t armyIndex
    ) noexcept
    {
      const fa::vector<moho::CArmyImpl*>& armies = sim.mArmiesList;
      if (armyIndex < 0 || static_cast<std::uint32_t>(armyIndex) >= armies.size()) {
        return nullptr;
      }
      return armies[static_cast<std::size_t>(armyIndex)];
    }

    /**
     * `Entity::UpdateVisibility` with `viewArmy` as the sync focus: the viz channel for
     * the view's relation to the entity's army, and whether that channel publishes.
     */
    [[nodiscard]] SViewVisibility ResolveEntityChannel(
      const moho::Sim& sim,
      const std::int32_t viewArmy,
      const SEntityFacts& facts
    )
    {
      SViewVisibility result;

      // No owning army, the neutral channel, published whatever it is.
      if (facts.army == nullptr) {
        result.mode = static_cast<moho::EUserEntityVisibilityMode>(facts.vizToNeutrals);
        result.published = true;
        return result;
      }

      std::int32_t viz = 0;
      if (viewArmy == facts.armyIndex || viewArmy == -1) {
        viz = facts.vizToFocusPlayer;
      } else {
        // By the alliance of the entity's army with the view's army (null when
        // the index is outside the army list).
        switch (facts.army->GetAllianceWith(ArmyAt(sim, viewArmy))) {
        case moho::ALLIANCE_Neutral:
          viz = facts.vizToNeutrals;
          break;
        case moho::ALLIANCE_Ally:
          viz = facts.vizToAllies;
          break;
        case moho::ALLIANCE_Enemy:
        default:
          viz = facts.vizToEnemies;
          break;
        }
      }

      result.mode = static_cast<moho::EUserEntityVisibilityMode>(viz);
      result.published = viz != moho::VIZMODE_Never;
      return result;
    }

    /**
     * Units and blips: a `UserUnit` on the client, which never tests the grid.
     */
    [[nodiscard]] bool IsClientUnit(
      const SEntityFacts& facts
    ) noexcept
    {
      return facts.kind == SEntityFacts::EKind::Unit || facts.kind == SEntityFacts::EKind::Blip;
    }

    constexpr std::uint32_t kReconSeenNow = 0x08u;
    constexpr std::uint32_t kReconSeenEver = 0x10u;
    constexpr std::uint32_t kUnitReconFlags = 28u;  // `Unit::SyncInterface`: every unit update

    /**
     * The recon flags the client's `UserUnit` holds: the unit's fixed word, or the blip's record.
     */
    [[nodiscard]] std::uint32_t ClientReconFlags(
      const std::int32_t viewArmy,
      moho::Entity& entity
    )
    {
      const moho::ReconBlip* const blip = entity.IsReconBlip();
      if (blip == nullptr) {
        return kUnitReconFlags;
      }
      if (viewArmy < 0 || static_cast<std::uint32_t>(viewArmy) >= blip->mReconDat.size()) {
        return 0u;
      }
      return blip->mReconDat[static_cast<std::size_t>(viewArmy)].mReconFlags;
    }

    /**
     * `UserUnit::IsMobile` on the blueprint the client unit was created with (the entity's own,
     * `ReconBlip::CreateInterface` / `Unit::CreateInterface`): motion types Land through AmphibiousFloating.
     */
    [[nodiscard]] bool IsClientMobile(
      const moho::Entity& entity
    )
    {
      const auto* const blueprint = static_cast<const moho::RUnitBlueprint*>(entity.BluePrint);
      if (blueprint == nullptr) {
        return false;
      }
      const auto motionType = static_cast<std::uint32_t>(blueprint->Physics.MotionType);
      return (motionType - 1u) <= (static_cast<std::uint32_t>(moho::RULEUMT_AmphibiousFloating) - 1u);
    }
  } // namespace

  /**
   * `UserArmy::CanSeeCell` on the sim's grids: the view's own vision (or water) grid, then every other army that counts
   * the view as an ally, where an ally without the grid counts as seeing.
   */
  [[nodiscard]] bool ViewCanSeeCell(
    const moho::Sim& sim,
    const moho::CArmyImpl& view,
    const std::int32_t x,
    const std::int32_t z,
    const bool underwater
  )
  {
    const moho::SSTIArmyConstantData& own = view.mConstDat;
    const moho::CIntelGrid* const ownGrid = underwater ? own.mWaterReconGrid.get() : own.mVisionReconGrid.get();
    if (ownGrid != nullptr && ownGrid->IsVisible(x, z)) {
      return true;
    }

    // Every army of the list but the view itself.
    const std::uint32_t viewIndex = static_cast<std::uint32_t>(own.mArmyIndex);
    for (const moho::CArmyImpl* const ally : sim.mArmiesList) {
      if (ally == nullptr || ally == &view || !ally->mVarDat.mAllies.Contains(viewIndex)) {
        continue;
      }
      const moho::CIntelGrid* const allyGrid =
        underwater ? ally->mConstDat.mWaterReconGrid.get() : ally->mConstDat.mVisionReconGrid.get();
      if (allyGrid == nullptr || allyGrid->IsVisible(x, z)) {
        return true;
      }
    }
    return false;
  }

  std::int32_t BlipRecordArmy(
    const SEntityFacts& facts,
    const std::uint32_t armies
  ) noexcept
  {
    const std::uint32_t holders = armies & static_cast<std::uint32_t>(facts.blipNeedsFlush);
    return holders != 0u ? std::countr_zero(holders) : -1;
  }

  std::uint32_t ViewsSeeingUnit(
    const SEntityFacts& facts,
    const bool decoy,
    const std::span<const moho::SPerArmyReconInfo> records,
    const std::span<const SBlipViewer> viewers
  ) noexcept
  {
    std::uint32_t seeing = 0u;
    if (decoy || facts.destroyed) {
      return seeing;
    }
    for (const SBlipViewer& viewer : viewers) {
      const std::int32_t army = BlipRecordArmy(facts, viewer.armies);
      if (
        army >= 0 &&
        (records[static_cast<std::size_t>(army)].mReconFlags & static_cast<std::uint32_t>(moho::RECON_LOSNow)) != 0u
      ) {
        seeing |= std::uint32_t{1} << viewer.slot;
      }
    }
    return seeing;
  }

  SEntityFacts ReadEntityFacts(
    moho::Entity& entity
  )
  {
    SEntityFacts facts;
    facts.army = entity.ArmyRef;
    facts.armyIndex = entity.GetArmyIndex();
    facts.vizToFocusPlayer = entity.mVizToFocusPlayer;
    facts.vizToAllies = entity.mVizToAllies;
    facts.vizToEnemies = entity.mVizToEnemies;
    facts.vizToNeutrals = entity.mVizToNeutrals;
    facts.pos = entity.mVarDat.mCurTransform.pos_;
    facts.destroyed = entity.mOnDestroyDispatched != 0u;
    facts.underwater = entity.mVarDat.UsesUnderwaterReconGrid();
    // The order `ResolveViewVisibility` decides in: a prop as a prop, then units, then blips.
    if (entity.IsProp() != nullptr) {
      facts.kind = SEntityFacts::EKind::Prop;
    } else if (entity.IsUnit() != nullptr) {
      facts.kind = SEntityFacts::EKind::Unit;
    } else if (const moho::ReconBlip* const blip = entity.IsReconBlip(); blip != nullptr) {
      facts.kind = SEntityFacts::EKind::Blip;
      facts.blip = blip;
      const std::size_t count = std::min<std::size_t>(blip->mReconDat.size(), 64u);
      for (std::size_t army = 0; army < count; ++army) {
        if (blip->mReconDat[army].mNeedsFlush != 0u) {
          facts.blipNeedsFlush |= std::uint64_t{1} << army;
        }
      }
    }
    return facts;
  }

  SViewVisibility ResolveViewVisibility(
    const moho::Sim& sim,
    const std::int32_t viewArmy,
    moho::Entity& entity
  )
  {
    return ResolveViewVisibility(sim, viewArmy, ReadEntityFacts(entity));
  }

  SViewVisibility ResolveViewVisibility(
    const moho::Sim& sim,
    const std::int32_t viewArmy,
    const SEntityFacts& facts
  )
  {
    SViewVisibility result = ResolveEntityChannel(sim, viewArmy, facts);

    if (facts.kind == SEntityFacts::EKind::Prop) {
      // `Prop::Sync` keeps a prop's interface until its destroy pass, whatever
      // its visibility flag says.
      result.published = !facts.destroyed;
      return result;
    }

    if (facts.kind == SEntityFacts::EKind::Unit) {
      // `Unit::UpdateVisibility`: published to its own army, or with no focus.
      result.published = viewArmy == -1 || viewArmy == facts.armyIndex;
    } else if (facts.kind == SEntityFacts::EKind::Blip) {
      // `ReconBlip::UpdateVisibility`: published while the view's recon record
      // needs a flush, never with no focus.
      result.published = false;
      if (viewArmy >= 0 && viewArmy < 64) {
        result.published = (facts.blipNeedsFlush >> viewArmy & 1u) != 0u;
      } else if (viewArmy != -1 && static_cast<std::uint32_t>(viewArmy) < facts.blip->mReconDat.size()) {
        result.published = facts.blip->mReconDat[static_cast<std::size_t>(viewArmy)].mNeedsFlush != 0u;
      }
    }

    // `Entity::Sync`: an entity in its destroy pass loses its interface.
    if (facts.destroyed) {
      result.published = false;
    }
    return result;
  }

  bool ViewCanSeePoint(
    const moho::Sim& sim,
    const std::int32_t viewArmy,
    const moho::math::Vector3f& pos,
    const bool underwater
  )
  {
    // `UserEntity::UpdateVisibility`: no focus army, nothing is fogged.
    const moho::CArmyImpl* const view = ArmyAt(sim, viewArmy);
    if (view == nullptr) {
      return true;
    }

    // `UserArmy::CanSeePoint`: no vision grid sees everything; the cell comes
    // from the vision grid's size whichever grid is then tested.
    const moho::CIntelGrid* const visionGrid = view->mConstDat.mVisionReconGrid.get();
    if (visionGrid == nullptr) {
      return true;
    }
    moho::math::Vector3f cellPos = pos;
    const moho::GridPos cell(&cellPos, static_cast<int>(visionGrid->mGridSize));
    return ViewCanSeeCell(sim, *view, cell.x, cell.z, underwater);
  }

  bool CanViewSee(
    const moho::Sim& sim,
    const std::int32_t viewArmy,
    moho::Entity& entity
  )
  {
    return CanViewSee(sim, viewArmy, ReadEntityFacts(entity));
  }

  bool CanViewSee(
    const moho::Sim& sim,
    const std::int32_t viewArmy,
    const SEntityFacts& facts
  )
  {
    const SViewVisibility visibility = ResolveViewVisibility(sim, viewArmy, facts);
    if (!visibility.published) {
      return false;
    }
    if (visibility.mode != moho::EUserEntityVisibilityMode::ReconGrid || IsClientUnit(facts)) {
      return true;
    }
    return ViewCanSeePoint(sim, viewArmy, facts.pos, facts.underwater);
  }

  std::uint32_t ViewsThatSee(
    const moho::Sim& sim,
    const std::size_t viewCount,
    const SEntityFacts& facts
  )
  {
    const std::uint32_t all = viewCount >= 32u ? ~std::uint32_t{0} : (std::uint32_t{1} << viewCount) - 1u;
    // Units and blips are sent whenever published (`CanViewSee`): to the own army, or by recon record.
    if (IsClientUnit(facts)) {
      if (facts.destroyed) {
        return 0u;
      }
      if (facts.kind == SEntityFacts::EKind::Blip) {
        return static_cast<std::uint32_t>(facts.blipNeedsFlush) & all;
      }
      return facts.armyIndex >= 0 && facts.armyIndex < 32 ? (std::uint32_t{1} << facts.armyIndex) & all : 0u;
    }
    if (facts.destroyed && facts.kind != SEntityFacts::EKind::Prop) {
      return 0u; // a prop in its destroy pass stays kept, see `CViewPackets::ViewsKeeping`
    }
    // One channel for every view and no grid to test: the answer is the same for all of them.
    if (ViewsFollowFactsAlone(facts)) {
      const bool published =
        facts.army == nullptr || facts.kind == SEntityFacts::EKind::Prop || facts.vizToNeutrals != moho::VIZMODE_Never;
      return published ? all : 0u;
    }
    std::uint32_t views = 0;
    for (std::size_t view = 0; view < viewCount && view < 32u; ++view) {
      if (CanViewSee(sim, static_cast<std::int32_t>(view), facts)) {
        views |= std::uint32_t{1} << view;
      }
    }
    return views;
  }

  bool ViewsFollowFactsAlone(
    const SEntityFacts& facts
  ) noexcept
  {
    if (IsClientUnit(facts) || facts.destroyed) {
      return true;
    }
    const std::int32_t viz = facts.vizToNeutrals;
    return (facts.army == nullptr ||
            (facts.vizToFocusPlayer == viz && facts.vizToAllies == viz && facts.vizToEnemies == viz)) &&
      static_cast<moho::EUserEntityVisibilityMode>(viz) != moho::EUserEntityVisibilityMode::ReconGrid;
  }

  bool ViewShowsMesh(
    const moho::Sim& sim,
    const std::int32_t viewArmy,
    moho::Entity& entity
  )
  {
    return ViewShowsMesh(sim, viewArmy, entity, ReadEntityFacts(entity));
  }

  std::uint32_t ViewsShowingUnitBlips(
    const moho::Sim& sim,
    const std::uint32_t views,
    const std::uint32_t unitId,
    std::array<std::int32_t, 32>* const blipIds
  )
  {
    moho::Entity* const entity = sim.mEntityDB != nullptr ? sim.mEntityDB->FindEntityById(unitId) : nullptr;
    moho::Unit* const unit = entity != nullptr ? entity->IsUnit() : nullptr;
    if (unit == nullptr) {
      return 0u;
    }
    std::uint32_t shown = 0u;
    for (moho::ReconBlip* const blip : unit->mReconBlips) {
      if (blip == nullptr) {
        continue;
      }
      const SEntityFacts facts = ReadEntityFacts(*blip); // once for every view
      for (std::uint32_t army = 0; army < 32u; ++army) {
        const std::uint32_t bit = std::uint32_t{1} << army;
        if (
          (views & bit) != 0u && (shown & bit) == 0u &&
          ViewShowsMesh(sim, static_cast<std::int32_t>(army), *blip, facts)
        ) {
          shown |= bit;
          if (blipIds != nullptr) {
            (*blipIds)[army] = static_cast<std::int32_t>(blip->id_);
          }
        }
      }
    }
    return shown;
  }

  bool ViewShowsMesh(
    const moho::Sim& sim,
    const std::int32_t viewArmy,
    moho::Entity& entity,
    const SEntityFacts& facts
  )
  {
    const SViewVisibility visibility = ResolveViewVisibility(sim, viewArmy, facts);
    if (!visibility.published) {
      return false;
    }

    const bool clientUnit = IsClientUnit(facts);
    switch (visibility.mode) {
    case moho::EUserEntityVisibilityMode::Hidden:
      return false;

    case moho::EUserEntityVisibilityMode::MapPlayableRect: {
      // `UserUnit::UpdateVisibility`: shown. `UserEntity::UpdateVisibility`:
      // the cell of the truncated position inside the playable rect,
      // `[min, max)`.
      if (clientUnit) {
        return true;
      }
      const scfa::Rect2i& rect = sim.mMapData->mPlayableRect;
      const auto cellX = static_cast<std::int32_t>(entity.mVarDat.mCurTransform.pos_.x);
      const auto cellZ = static_cast<std::int32_t>(entity.mVarDat.mCurTransform.pos_.z);
      return cellX >= rect.x0 && cellX < rect.x1 && cellZ >= rect.z0 && cellZ < rect.z1;
    }

    case moho::EUserEntityVisibilityMode::ReconGrid: {
      if (!clientUnit) {
        return ViewCanSeePoint(
          sim, viewArmy, entity.mVarDat.mCurTransform.pos_, entity.mVarDat.UsesUnderwaterReconGrid()
        );
      }
      // A mobile unit shows on "seen now", a structure on "seen ever".
      const std::uint32_t flags = ClientReconFlags(viewArmy, entity);
      return IsClientMobile(entity) ? (flags & kReconSeenNow) != 0u : (flags & kReconSeenEver) != 0u;
    }

    default:
      // Both client functions leave the mesh as it was for any other mode.
      return true;
    }
  }
} // namespace scfa::remote
