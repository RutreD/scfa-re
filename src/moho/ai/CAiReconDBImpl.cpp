// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiReconDBImpl.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "moho/ai/CAiBrain.h"
#include "moho/ai/ReconTickAhead.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/entity/EntityDb.h"
#include "moho/collision/CColPrimitiveBase.h"
#include "moho/console/CConCommand.h"
#include "moho/sim/SimThreadRole.h"
#include "moho/entity/intel/CIntel.h"
#include "moho/math/GridPos.h"
#include "moho/particles/SWorldBeam.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CIntelGrid.h"
#include "moho/sim/CInfluenceMap.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/Unit.h"

using namespace moho;

namespace
{

  [[nodiscard]] std::uint32_t GetSourceEntityId(
    const Unit* const source
  ) noexcept
  {
    return source ? static_cast<std::uint32_t>(source->id_) : 0u;
  }

  [[nodiscard]] SReconKey MakeReconProbeKey(
    const std::uint32_t sourceEntityId
  ) noexcept
  {
    SReconKey probe{};
    probe.sourceEntityId = sourceEntityId;
    return probe;
  }

  [[nodiscard]] SReconKey MakeReconMapKey(
    Unit* const sourceUnit
  ) noexcept
  {
    return SReconKey{WeakPtr<Entity>(sourceUnit), GetSourceEntityId(sourceUnit)};
  }

#if SCFA_ARCH_64BIT // sim_BlipHotFlags
  /**
   * Whether `blip` was made for `unit` and is still in its list, which `Unit::SetCustomName` walks.
   */
  [[nodiscard]] bool IsListedBlipOf(
    const Unit* const unit,
    const ReconBlip* const blip
  ) noexcept
  {
    if (blip->GetCreator() != unit) {
      return false;
    }
    for (const ReconBlip* const listed : unit->mReconBlips) {
      if (listed == blip) {
        return true;
      }
    }
    return false;
  }
#endif

  [[nodiscard]] std::pair<ReconBlipMap::iterator, ReconBlipMap::iterator> FindReconBlipRange(
    CAiReconDBImpl* const owner,
    Unit* const sourceUnit
  )
  {
    return owner->mBlipMap.equal_range(MakeReconProbeKey(GetSourceEntityId(sourceUnit)));
  }

  /**
   * Added in our engine implementation (`sim_ReconBlipIndex`): what the index finds for an id is the first map entry
   * with it. Called after every insert and erase; a clear or a load drops the index. Sim thread only.
   */
  void RefreshReconBlipIndex(
    CAiReconDBImpl* const owner,
    const std::uint32_t sourceEntityId
  )
  {
    if (!owner->mBlipIndex.IsBuilt()) {
      return;
    }
    const auto found = owner->mBlipMap.find(MakeReconProbeKey(sourceEntityId));
    owner->mBlipIndex.Set(sourceEntityId, found != owner->mBlipMap.end() ? found->second : nullptr);
  }

  /**
   * `mBlipMap.erase(node)`, keeping the blip index current.
   */
  void EraseReconBlipNode(
    CAiReconDBImpl* const owner,
    const ReconBlipMap::iterator node
  )
  {
    const std::uint32_t sourceEntityId = node->first.sourceEntityId;
    (void)owner->mBlipMap.erase(node);
    RefreshReconBlipIndex(owner, sourceEntityId);
  }

  /**
   * Four `comiss`/`ja` rejections, so a coordinate that compares unordered
   * (NaN) counts as inside.
   */
  [[nodiscard]] bool IsInsideRectXZ(
    const moho::Rect2<int>& rect,
    const moho::math::Vector3f& pos
  ) noexcept
  {
    return !(static_cast<float>(rect.x0) > pos.x) && !(pos.x > static_cast<float>(rect.x1)) &&
      !(static_cast<float>(rect.z0) > pos.z) && !(pos.z > static_cast<float>(rect.z1));
  }

  [[nodiscard]] EReconFlags MergeFlags(
    const EReconFlags lhs,
    const EReconFlags rhs
  ) noexcept
  {
    return static_cast<EReconFlags>(std::to_underlying(lhs) | std::to_underlying(rhs));
  }

  [[nodiscard]] EReconFlags ClearFlag(
    const EReconFlags value,
    const EReconFlags bit
  ) noexcept
  {
    return static_cast<EReconFlags>(std::to_underlying(value) & ~std::to_underlying(bit));
  }

  [[nodiscard]] bool HasFlag(
    const EReconFlags value,
    const EReconFlags bit
  ) noexcept
  {
    return (std::to_underlying(value) & std::to_underlying(bit)) != 0;
  }

  [[nodiscard]] bool UsesWaterSenseLane(
    const ELayer layer
  ) noexcept
  {
    constexpr std::int32_t kWaterSenseMask = std::to_underlying(LAYER_Sub) | std::to_underlying(LAYER_Water);
    return (std::to_underlying(layer) & kWaterSenseMask) != 0;
  }

  [[nodiscard]] const char* ReconSenseLexical(
    const EReconFlags sense
  ) noexcept
  {
    switch (sense) {
    case RECON_LOSNow:
      return "LOSNow";
    case RECON_Radar:
      return "Radar";
    case RECON_Sonar:
      return "Sonar";
    case RECON_Omni:
      return "Omni";
    default:
      return "Unknown";
    }
  }

  [[nodiscard]] bool IsAlliedOrSameArmy(
    const SimArmy* const viewer,
    const SimArmy* const owner
  ) noexcept
  {
    if (!viewer || !owner) {
      return false;
    }

    if (viewer == owner) {
      return true;
    }

    if (owner->mConstDat.mArmyIndex < 0) {
      return false;
    }

    return viewer->mVarDat.mAllies.Contains(static_cast<std::uint32_t>(owner->mConstDat.mArmyIndex));
  }

  [[nodiscard]] Unit* DecodeBlipSourceUnit(
    ReconBlip* const blip
  ) noexcept
  {
    return blip ? blip->GetSourceUnit() : nullptr;
  }

  [[nodiscard]] bool IsFakeBlip(
    ReconBlip* const blip
  ) noexcept
  {
    return blip && blip->IsFake();
  }

  [[nodiscard]] SPerArmyReconInfo* GetPerArmyReconSlot(
    ReconBlip* const blip,
    const std::int32_t armyIndex
  ) noexcept
  {
    return blip ? blip->GetPerArmyReconInfo(armyIndex) : nullptr;
  }

  [[nodiscard]] std::int32_t GetActiveJammerBlipCount(
    const Unit* const unit
  ) noexcept
  {
    if (!unit) {
      return 0;
    }

    const CIntel* const intel = unit->GetIntelManager();
    if (!intel || !intel->HasActiveJamming()) {
      return 0;
    }

    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    if (!blueprint) {
      return 0;
    }

    return static_cast<std::int32_t>(blueprint->Intel.JammerBlips);
  }

  /**
   * "Does the blip's own army count the viewer as an ally?" The direction matters and it is the opposite of
   * `IsAlliedOrSameArmy`. `ReconTick` loads the VIEWER's army index and tests it against the BLIP army's ally set.
   */
  [[nodiscard]] bool BlipArmyTreatsViewerAsAlly(
    CAiReconDBImpl* const owner,
    ReconBlip* const blip
  ) noexcept
  {
    if (!owner || !blip || !owner->mArmy) {
      return false;
    }

    const std::int32_t viewerArmyId = owner->mArmy->mConstDat.mArmyIndex;
    if (viewerArmyId == -1) {
      return false;
    }

    CArmyImpl* const blipArmy = static_cast<Entity*>(blip)->ArmyRef;
    if (!blipArmy) {
      return false;
    }

    return blipArmy->mVarDat.mAllies.Contains(static_cast<std::uint32_t>(viewerArmyId));
  }

  [[nodiscard]] moho::math::Vector3f BlipProbePosition(
    ReconBlip* const blip
  ) noexcept
  {
    if (!blip) {
      return {};
    }

    return static_cast<Entity*>(blip)->mPendingTransform.pos_;
  }

  [[nodiscard]] bool DoesBlipSourceCollideBox(
    ReconBlip* const blip,
    const moho::math::Box3f& box
  ) noexcept
  {
    Unit* const sourceUnit = DecodeBlipSourceUnit(blip);
    if (!sourceUnit) {
      return false;
    }

    CColPrimitiveBase* const collision = sourceUnit->CollisionExtents;
    if (!collision) {
      return false;
    }

    CollisionResult overlap{};
    return collision->CollideBox(&box, &overlap);
  }

  void RebuildBlipListFromMapAndOrphans(
    CAiReconDBImpl* const owner
  )
  {
    if (!owner) {
      return;
    }

    const std::size_t targetCount = owner->mBlipMap.size() + owner->mTempBlips.size();
    owner->mBblips.resize(targetCount, nullptr);

    std::size_t writeIndex = 0u;
    for (const auto& entry : owner->mBlipMap) {
      if (entry.second) {
        owner->mBblips.begin()[writeIndex] = entry.second;
        ++writeIndex;
      }
    }

    for (ReconBlip* const orphan : owner->mTempBlips) {
      if (orphan) {
        owner->mBblips.begin()[writeIndex] = orphan;
        ++writeIndex;
      }
    }

    owner->mBblips.resize(writeIndex, nullptr);
  }

  void ClearPerArmyRecon(
    CAiReconDBImpl* const owner,
    ReconBlip* const blip,
    const bool emitIntelEvents
  )
  {
    if (!owner || !owner->mArmy || !blip) {
      return;
    }

    const std::int32_t armyIndex = owner->mArmy->mConstDat.mArmyIndex;
    SPerArmyReconInfo* const recon = GetPerArmyReconSlot(blip, armyIndex);
    if (!recon) {
      return;
    }

    const int oldFlags = static_cast<int>(recon->mReconFlags);
    if (emitIntelEvents && oldFlags != 0) {
      owner->CheckIntelEvents(blip, oldFlags, 0);
    }
    recon->mNeedsFlush = 0u;
    blip->SetReconFlags(armyIndex, 0u);
  }

  /**
   * Appends one pending-new-blip request into the temporary generation vector. DB-integrity fix: `pending` was
   * previously typed `std::vector<SNewBlip>`, which does not match this binary, not the real STL's.
   */
  void AppendPendingNewBlip(
    fa::vector<CAiReconDBImpl::SNewBlip>& pending,
    Unit* const sourceUnit,
    const std::uint8_t fake,
    const EReconFlags detectedFlags
  )
  {
    pending.push_back(
      CAiReconDBImpl::SNewBlip{
        .sourceUnit = sourceUnit,
        .fake = fake,
        .detectedFlags = detectedFlags,
      }
    );
  }

  [[nodiscard]] EReconFlags ReconCanDetectEntity(
    const CAiReconDBImpl* const owner,
    Entity* const entity,
    const moho::math::Vector3f& pos,
    const EReconFlags oldFlags
  )
  {
    return owner ? owner->ReconCanDetect(entity, pos, oldFlags) : RECON_None;
  }

  [[nodiscard]] EReconFlags ReconTickQuery(const CAiReconDBImpl* db, Unit* unit, std::size_t index);
  void EndReconTickQueries(const CAiReconDBImpl* db);

  void TickAllReconGrids(
    CAiReconDBImpl* const owner,
    const int dTicks
  )
  {
    if (!owner) {
      return;
    }

    if (owner->mVisionGrid.get()) {
      owner->mVisionGrid.get()->Tick(dTicks);
    }
    if (owner->mWaterGrid.get()) {
      owner->mWaterGrid.get()->Tick(dTicks);
    }
    if (owner->mRadarGrid.get()) {
      owner->mRadarGrid.get()->Tick(dTicks);
    }
    if (owner->mSonarGrid.get()) {
      owner->mSonarGrid.get()->Tick(dTicks);
    }
    if (owner->mOmniGrid.get()) {
      owner->mOmniGrid.get()->Tick(dTicks);
    }
    if (owner->mRCIGrid.get()) {
      owner->mRCIGrid.get()->Tick(dTicks);
    }
    if (owner->mSCIGrid.get()) {
      owner->mSCIGrid.get()->Tick(dTicks);
    }
    if (owner->mVCIGrid.get()) {
      owner->mVCIGrid.get()->Tick(dTicks);
    }
  }
} // namespace

namespace moho
{
  /**
   * Additions made in our engine implementation (each live; same recon either way):
   * - sim_ReconProbeCellCache: a point probe builds each grid-size cell once (SReconPointProbe).
   * - sim_ReconSkipSelfAlly: GetReconFlags/GetDetection skip this army's own DB in the ally loop.
   * - sim_ReconBlipHandleAssign: RefreshBlip assigns mesh/pose handles from the fields directly.
   */
  bool sim_ReconProbeCellCache = true;
  TConVar<bool> gTConVar_sim_ReconProbeCellCache(
    "sim_ReconProbeCellCache",
    "Recon point probes compute each intel-grid cell once per grid size (same results).",
    &sim_ReconProbeCellCache
  );
  bool sim_ReconSkipSelfAlly = true;
  TConVar<bool> gTConVar_sim_ReconSkipSelfAlly(
    "sim_ReconSkipSelfAlly",
    "Recon flag merges skip the army's own recon database on its second, ally-loop visit (same results).",
    &sim_ReconSkipSelfAlly
  );
  /**
   * Added in our engine implementation: ReconRefresh walks `mBblips`, the map's blips in map order, loading what it
   * reads ahead of time.
   */
  bool sim_ReconFlatWalk = true;
  TConVar<bool> gTConVar_sim_ReconFlatWalk(
    "sim_ReconFlatWalk",
    "Recon refresh walks the blip list with prefetches instead of the blip tree (same blips, same order).",
    &sim_ReconFlatWalk
  );

  bool sim_ReconRefreshByBlip = true;
  TConVar<bool> gTConVar_sim_ReconRefreshByBlip(
    "sim_ReconRefreshByBlip",
    "Recon refresh reads each blip and its unit once for all armies instead of once per army (same records).",
    &sim_ReconRefreshByBlip
  );

  bool sim_ReconRefreshSkip = true;
  TConVar<bool> gTConVar_sim_ReconRefreshSkip(
    "sim_ReconRefreshSkip",
    "64-bit: the by-blip recon refresh skips an army's record when the source unit's health, build fraction, mesh "
    "and death are those the record already holds and nothing else wrote it (same records).",
    &sim_ReconRefreshSkip
  );
  std::uint32_t gReconSkipGeneration = 1u;

  /**
   * Added in our engine implementation: the game client reads one army's recon records, the focus army's
   * (`ReconBlip::SyncInterface`), so only those keep their units' pose handles. Every other army's record takes a
   * pose handle only for the poses x86 always holds (11 bones, `POSE_HoldClientHandles`), whose frees decide later
   * addresses there; the others' handles would only be counted up and down each step for a record nobody reads.
   * Off by default: a replay's viewer or an observer changes the focus army between steps, and the new army's records
   * are then read as they are. A building it only remembers would never get its last seen pose back.
   */
  bool sim_ReconPosesFocusOnly = false;
  TConVar<bool> gTConVar_sim_ReconPosesFocusOnly(
    "sim_ReconPosesFocusOnly",
    "In the game client, only the focus army's recon records keep their units' pose handles; other armies' records "
    "keep none (x86: only 11-bone poses). Off (the default): every army's records keep them, so units look right as "
    "soon as the viewed army changes. Never changes the game.",
    &sim_ReconPosesFocusOnly
  );

  /**
   * Added in our engine implementation: ReconTick's unit walk and the blip map are both in source-id order, so
   * one cursor that moves forward through the map finds every unit's blips, instead of one tree descent per unit
   * and army.
   */
  bool sim_ReconMergeWalk = true;
  TConVar<bool> gTConVar_sim_ReconMergeWalk(
    "sim_ReconMergeWalk",
    "The recon tick finds each unit's blips with a cursor that walks the id-ordered blip map along with the "
    "id-ordered unit walk, instead of a tree lookup per unit and army (same blips).",
    &sim_ReconMergeWalk
  );
  bool sim_ReconMergeCheck = false;
  TConVar<bool> gTConVar_sim_ReconMergeCheck(
    "sim_ReconMergeCheck",
    "With sim_ReconMergeWalk, also look every range up in the tree and log a RECONMERGE mismatch when they differ "
    "(slow; for tests).",
    &sim_ReconMergeCheck
  );
  /**
   * Bumped by every erase from a blip map that ReconTick's own walk doesn't make (Flush, ReconFlushBlipsInRect, which
   * Lua can reach from an intel callback during the walk): the cursor then finds its place again by a lookup.
   */
  std::uint64_t gReconMapOutsideErases = 0u;

  bool sim_BlipPoseHint = true;
  TConVar<bool> gTConVar_sim_BlipPoseHint(
    "sim_BlipPoseHint",
    "64-bit: the by-blip recon refresh reads an army's record pose handles only when the blip's per-army bit says "
    "a write may have filled them (same records).",
    &sim_BlipPoseHint
  );

  bool sim_ReconBlipHandleAssign = true;
  TConVar<bool> gTConVar_sim_ReconBlipHandleAssign(
    "sim_ReconBlipHandleAssign",
    "Blip refresh copies mesh and pose handles straight from the source fields, without temporaries (same results).",
    &sim_ReconBlipHandleAssign
  );
  bool sim_ReconBlipIndex = true;
  TConVar<bool> gTConVar_sim_ReconBlipIndex(
    "sim_ReconBlipIndex",
    "Find a unit's recon blip through a per-army id index instead of the blip map's tree (same blips).",
    &sim_ReconBlipIndex
  );

  /**
   * One `GetReconFlags` point probe: the probed entity and position.
   *
   * Every member is a pure function of `(entity, pos)` (`IsUnit` and
   * `IsReconBlip` return `this` or null, the layer is a field read, and
   * `GridPos` is arithmetic on `pos`), and nothing a probe runs mutates either.
   */
  struct SReconPointProbe
  {
    SReconPointProbe(
      Entity* const entity,
      const moho::math::Vector3f& pos
    ) noexcept
      : mPos(pos)
      , mUnit(entity ? entity->IsUnit() : nullptr)
    {
      // A unit's layer, else a recon blip's, decides whether sonar may see the
      // probe above the water line.
      ReconBlip* const blip = (entity && !mUnit) ? entity->IsReconBlip() : nullptr;
      if (mUnit) {
        mUsesWaterSenseLane = UsesWaterSenseLane(mUnit->mVarDat.mLayerMask);
      } else if (blip) {
        mUsesWaterSenseLane = UsesWaterSenseLane(blip->mVarDat.mLayerMask);
      }
    }

    /**
     * Point visibility against one intel grid. That overload builds `GridPos(pos, mGridSize)` and tests exactly one
     * cell.
     */
    [[nodiscard]] bool IsVisibleIn(
      const CIntelGrid* const grid
    ) const
    {
      if (grid == nullptr) {
        return false;
      }

      if (!sim_ReconProbeCellCache) {
        return grid->IsVisible(mPos);
      }

      const std::uint32_t gridSize = grid->mGridSize;
      for (std::size_t i = 0; i < mCachedCellCount; ++i) {
        if (mCachedCells[i].mGridSize == gridSize) {
          return grid->IsVisible(mCachedCells[i].mCell.x, mCachedCells[i].mCell.z);
        }
      }

      const GridPos cell(const_cast<moho::math::Vector3f*>(&mPos), static_cast<int>(gridSize));
      if (mCachedCellCount < mCachedCells.size()) {
        mCachedCells[mCachedCellCount++] = SCachedCell{gridSize, cell};
      }
      return grid->IsVisible(cell.x, cell.z);
    }

    const moho::math::Vector3f& mPos;
    Unit* const mUnit;
    bool mUsesWaterSenseLane = false;

  private:
    struct SCachedCell
    {
      std::uint32_t mGridSize;
      GridPos mCell;
    };

    mutable std::array<SCachedCell, 2> mCachedCells{};
    mutable std::size_t mCachedCellCount = 0;
  };
} // namespace moho

scfa::RType* SReconKey::sType = nullptr;
scfa::RType* CAiReconDBImpl::sType = nullptr;

/**
 * Builds an empty recon DB instance with no owning army and all recon grids
 * released.
 */
CAiReconDBImpl::CAiReconDBImpl()
  : CAiReconDBImpl(nullptr, false)
{}

/**
 * boost::shared_ptr<CIntelGrid>::operator=.
 */
CAiReconDBImpl::CAiReconDBImpl(
  SimArmy* const army,
  const bool fogOfWar
)
  : mBlipMap{}
  , mBblips{}
  , mTempBlips{}
  , mArmy(army)
  , mMapData(nullptr)
  , mSim(nullptr)
  , mIMap(nullptr)
  , mVisionGrid{}
  , mWaterGrid{}
  , mRadarGrid{}
  , mSonarGrid{}
  , mOmniGrid{}
  , mRCIGrid{}
  , mSCIGrid{}
  , mVCIGrid{}
  , mVisibleToReconCategory{}
  , mFogOfWar(static_cast<std::uint8_t>(fogOfWar ? 1u : 0u))
{

  if (!mArmy) {
    return;
  }

  mSim = mArmy->GetSim();
  mMapData = mSim ? mSim->mMapData : nullptr;
  mIMap = mArmy->GetIGrid();

  {
    const EntityCategorySet* const category =
      (mSim && mSim->mRules) ? mSim->mRules->GetEntityCategory("VISIBLETORECON") : nullptr;
    if (category) {
      mVisibleToReconCategory = *category;
    }
  }

  mRadarGrid.reset(MakeGrid(mMapData, kIntelGridCellSize));
  mSonarGrid.reset(MakeGrid(mMapData, kIntelGridCellSize));
  mOmniGrid.reset(MakeGrid(mMapData, kIntelGridCellSize));
  mRCIGrid.reset(MakeGrid(mMapData, kIntelGridCellSize));
  mSCIGrid.reset(MakeGrid(mMapData, kIntelGridCellSize));
  mVCIGrid.reset(MakeGrid(mMapData, kIntelGridCellSize));

  if (fogOfWar) {
    mVisionGrid.reset(MakeGrid(mMapData, kVisionGridCellSize));
    mWaterGrid.reset(MakeGrid(mMapData, kIntelGridCellSize));
  }
}

CAiReconDBImpl::~CAiReconDBImpl()
{
  mBblips.clear();
  mTempBlips.clear();

  mVCIGrid.reset();
  mSCIGrid.reset();
  mRCIGrid.reset();
  mOmniGrid.reset();
  mSonarGrid.reset();
  mRadarGrid.reset();
  mWaterGrid.reset();
  mVisionGrid.reset();

  mFogOfWar = 0;
  mArmy = nullptr;
  mMapData = nullptr;
  mSim = nullptr;
  mIMap = nullptr;
}

/**
 * Clears per-army recon state for orphan and mapped blips, emits intel-loss
 * notifications, destroys no-longer-used blips, then resets map/list storage.
 */
void CAiReconDBImpl::Flush()
{
  ++gReconMapOutsideErases; // Added in our engine implementation, sim_ReconMergeWalk
  for (ReconBlip* const blip : mTempBlips) {
    if (!blip) {
      continue;
    }
    ClearPerArmyRecon(this, blip, true);
    blip->DestroyIfUnused();
  }
  mTempBlips.clear();

  for (auto it = mBlipMap.begin(); it != mBlipMap.end(); ++it) {
    ReconBlip* const blip = it->second;
    if (!blip) {
      continue;
    }
    ClearPerArmyRecon(this, blip, true);
    blip->DestroyIfUnused();
  }

  mBlipMap.clear();
  mBlipIndex.Drop(); // Added in our engine implementation, sim_ReconBlipIndex
  mBblips.clear();
}

namespace
{
#if SCFA_ARCH_64BIT // sim_ReconTickAhead
  using ReconKind = CReconTickAhead::EKind;

  /**
   * Runs `visit(unit)` in its ordinary way and compares what it did with what was prepared for it (check mode).
   */
  template <class TVisit>
  void CheckPreparedUnit(
    CAiReconDBImpl& db,
    const CReconTickAhead::SBlock& block,
    const std::size_t place,
    const std::size_t kept, // its place among the block's packed words
    Unit& unit,
    const fa::vector<CAiReconDBImpl::SNewBlip>& pending,
    TVisit&& visit
  )
  {
    const ReconKind kind = block.mKinds[place];
    const bool holds = kind == ReconKind::Same || kind == ReconKind::Refresh;
    ReconBlip* const blip = holds ? block.mPlaces[kept].mBlip : nullptr;
    const std::int32_t army = db.mArmy->mConstDat.mArmyIndex;
    const SPerArmyReconInfo before = holds ? *blip->GetPerArmyReconInfo(army) : SPerArmyReconInfo{};
    const std::string nameBefore = holds ? std::string(blip->mUnitVarDat.mCustomName.c_str()) : std::string();
    const std::size_t entries = db.mBlipMap.size();
    const std::size_t asked = pending.size();
    scfa::MD5Context expected = db.mSim->mContext;
    visit(&unit);
    const auto wrote = [&](const std::span<const std::uint32_t> words) {
      expected.Update(words.data(), words.size_bytes());
      const scfa::MD5Digest left = expected.Digest();
      const scfa::MD5Digest right = db.mSim->mContext.Digest();
      return std::memcmp(&left, &right, sizeof(left)) == 0;
    };

    const char* wrong = nullptr;
    if (kind == ReconKind::Visit) {
      const auto [first, last] = FindReconBlipRange(&db, &unit);
      if (db.mBlipMap.size() == entries && pending.size() == asked && first != last && std::next(first) == last) {
        const std::uint32_t flags = first->second->GetPerArmyReconInfo(army)->mReconFlags;
        const std::array<std::uint32_t, 4u> words{4u, static_cast<std::uint32_t>(first->second->id_), flags, flags};
        gReconTickAhead.mCounts.mNeedless += wrote(words) ? 1u : 0u;
      }
      return;
    }
    if (db.mBlipMap.size() != entries || pending.size() != asked) {
      wrong = "a blip came or went";
    } else if (!wrote(std::span(block.mWords[kept]).first(holds ? CReconTickAhead::SBlock::kWords : 0u))) {
      wrong = "other checksum words";
    } else if (holds) {
      const SPerArmyReconInfo& after = *blip->GetPerArmyReconInfo(army);
      if (after.mReconFlags != before.mReconFlags || after.mNeedsFlush != before.mNeedsFlush) {
        wrong = "other flags";
      } else if (nameBefore != blip->mUnitVarDat.mCustomName.c_str()) {
        wrong = "another name";
      } else if (block.mPlaces[kept].mPosition != blip->mVarDat.mCurTransform.pos_) {
        wrong = "another position";
      } else if (
        kind == ReconKind::Same &&
        (after.mMaybeDead != before.mMaybeDead || after.mMeshTypeClassId != before.mMeshTypeClassId ||
         std::bit_cast<std::uint32_t>(after.mHealth) != std::bit_cast<std::uint32_t>(before.mHealth) ||
         std::bit_cast<std::uint32_t>(after.mMaxHealth) != std::bit_cast<std::uint32_t>(before.mMaxHealth) ||
         std::bit_cast<std::uint32_t>(after.mFractionComplete) !=
           std::bit_cast<std::uint32_t>(before.mFractionComplete) ||
         after.mMesh != before.mMesh || after.mPriorPose != before.mPriorPose || after.mPose != before.mPose)
      ) {
        wrong = "another value in the record";
      }
    }
    if (wrong != nullptr) {
      ++gReconTickAhead.mCounts.mWrong;
      scfa::Logf(
        "RECONAHEAD wrong: beat %u army %d unit 0x%08x: %s",
        static_cast<unsigned>(db.mSim->mCurTick),
        army,
        static_cast<unsigned>(unit.id_),
        wrong
      );
    }
  }

  /**
   * Asks for the lines that the ordinary turns of the Visit units `at` (in `units`) and their blips read first.
   */
  void PrefetchVisits(
    const CReconTickAhead::SBlock& block,
    const CEntityFlatList& units,
    const std::size_t at,
    const std::size_t count,
    const std::int32_t army
  ) noexcept
  {
    for (std::size_t i = 0u; i < count; ++i) {
      if (block.mKinds[i] != ReconKind::Visit) {
        continue;
      }
      if (const auto* const unit = static_cast<const Unit*>(units.At(at + i)); unit != nullptr) {
        __builtin_prefetch(&unit->DestroyQueuedFlag);
        __builtin_prefetch(&unit->mVarDat.mHealth);
        __builtin_prefetch(&unit->ArmyRef);
        __builtin_prefetch(&unit->AniActor);
      }
      if (const ReconBlip* const blip = block.mVisited[i]; blip != nullptr) {
        __builtin_prefetch(&blip->id_);
        __builtin_prefetch(&blip->mCreator);
        __builtin_prefetch(&blip->mUnitConstDat);
        __builtin_prefetch(&blip->mReconDat);
      }
    }
    for (std::size_t i = 0u; i < count; ++i) {
      if (const ReconBlip* const blip = block.mVisited[i]; block.mKinds[i] == ReconKind::Visit && blip != nullptr) {
        __builtin_prefetch(blip->GetPerArmyReconInfo(army));
      }
    }
  }

  /**
   * The units' turns as far as workers prepared them; returns the place in `units` where the ordinary walk goes on.
   */
  template <class TVisit>
  [[nodiscard]] std::size_t VisitUnitsAhead(
    CAiReconDBImpl& db,
    const CEntityFlatList& units,
    TVisit&& visit,
    const fa::vector<CAiReconDBImpl::SNewBlip>& pending,
    bool& cursorBehind
  )
  {
    CReconTickAhead& ahead = gReconTickAhead;
    const std::uint32_t version = ahead.UnitsVersion();
    if (!ahead.Serves(db) || units.Version() != version) {
      return 0u;
    }
    const std::size_t count = units.Size();
    for (std::size_t begin = 0u; begin < count; begin += CReconTickAhead::kBlockUnits) {
      const std::size_t end = std::min(begin + CReconTickAhead::kBlockUnits, count);
      const CReconTickAhead::SBlock* const block = ahead.TakeBlock(begin / CReconTickAhead::kBlockUnits);
      if (!ahead.Serves(db)) {
        return begin;
      }

      if (block != nullptr) {
        PrefetchVisits(*block, units, begin, end - begin, db.mArmy->mConstDat.mArmyIndex);
      }

      // The units from `first` on, up to `kept`, had no change: written together, before anything else runs. Their
      // places in the influence map only matter to a reader of it, so they wait for the block's end or a script.
      std::size_t first = 0u;
      std::size_t kept = 0u;
      const auto writeKept = [&] {
        if (first != kept) {
          db.mSim->mContext.Update(block->mWords[first].data(), (kept - first) * sizeof(block->mWords[0]));
          first = kept;
          ahead.KeepPlaces(db.mIMap, std::span(block->mPlaces).first(kept));
        }
      };
      for (std::size_t place = begin; place < end; ++place) {
        const std::size_t i = place - begin;
        const std::uint32_t id = units.IdAt(place);
        const ReconKind kind = block != nullptr ? block->mKinds[i] : ReconKind::Visit;
        ++(block != nullptr ? ahead.mCounts.mUnits[static_cast<std::size_t>(kind)] : ahead.mCounts.mOrdinary);
        if (sim_ReconTickAheadCheck && block != nullptr && units.At(place) != nullptr) {
          Unit& unit = *static_cast<Unit*>(units.At(place));
          CheckPreparedUnit(db, *block, i, kept, unit, pending, visit);
          kept += kind == ReconKind::Same || kind == ReconKind::Refresh ? 1u : 0u;
        } else if (kind == ReconKind::Nothing) {
          continue;
        } else if (kind != ReconKind::Visit) {
          if (kind == ReconKind::Refresh) {
            db.RefreshBlip(block->mPlaces[kept].mBlip, static_cast<Unit*>(units.At(place)));
          }
          ++kept;
          cursorBehind = true;
          continue;
        } else {
          writeKept();
          auto* const unit = static_cast<Unit*>(units.At(place));
          if (unit == nullptr) {
            return place; // where the ordinary walk ends
          }
          visit(unit, block != nullptr ? &block->mFlags[i] : nullptr);
        }
        if (!ahead.Serves(db) || units.Version() != version) {
          // A script ran: nothing prepared counts any more.
          ++ahead.mCounts.mStopped;
          ahead.Stop();
          return units.Version() == version ? place + 1u : units.PlaceAfter(id);
        }
      }
      if (!sim_ReconTickAheadCheck) {
        writeKept();
        ahead.WritePlaces();
      }
    }
    return count;
  }
#else
  template <class TVisit>
  [[nodiscard]] std::size_t VisitUnitsAhead(
    CAiReconDBImpl&,
    const CEntityFlatList&,
    TVisit&&,
    const fa::vector<CAiReconDBImpl::SNewBlip>&,
    bool&
  )
  {
    return 0u;
  }
#endif
} // namespace

void CAiReconDBImpl::ReconTick(
  const int dTicks
)
{
  if (!mArmy || !mSim) {
    TickAllReconGrids(this, dTicks);
    return;
  }

  // There is no map re-seed here; seeding belongs to the two entry points that
  // can be reached with an empty map, not to the per-tick path.
  mSim->Logf(
    "ReconTick for army %d: %s [%s]\n",
    mArmy->mConstDat.mArmyIndex,
    mArmy->mConstDat.mPlayerName.raw_data_unsafe(),
    mArmy->mConstDat.mArmyName.raw_data_unsafe()
  );

  for (auto it = mTempBlips.begin(); it != mTempBlips.end();) {
    ReconBlip* const blip = *it;
    const bool shouldDelete = BlipArmyTreatsViewerAsAlly(this, blip) ||
      (ReconCanDetectEntity(this, static_cast<Entity*>(blip), BlipProbePosition(blip), RECON_LOSNow) != RECON_None);
    if (shouldDelete) {
      // The orphan teardown logs the confirmation and feeds the sim checksum --
      // tag 2, then the blip id, four bytes each, the same shape UpdateBlip
      // uses with tag 4. Both writes were missing, so every orphan retirement
      // left this client's checksum one pair of words behind a client that ran
      // the real code: a desync, not a cosmetic gap.
      const std::uint32_t blipId = static_cast<std::uint32_t>(blip->id_);
      mSim->Logf("  orphan 0x%08x confirmed dead\n", blipId);
      std::uint32_t checksumTag = 2u;
      mSim->mContext.Update(&checksumTag, sizeof(checksumTag));
      checksumTag = blipId;
      mSim->mContext.Update(&checksumTag, sizeof(checksumTag));

      it = mTempBlips.erase(it);

      // The blip also owns an influence-map entry; leaving it behind keeps a
      // dead blip contributing threat to the AI's grid forever.
      if (mIMap) {
        mIMap->RemoveEntry(blipId);
      }

      ClearPerArmyRecon(this, blip, true);
      // Clearing the per-army record is only half the teardown -- the blip is
      // an Entity, and this army was holding it alive. Without the release it
      // stays in `sourceUnit->mReconBlips`, where `FindOrCreateBlip` finds it
      // again on a later tick, sets `mNeedsFlush` back to 1 and republishes it.
      // `ReconBlip::UpdateVisibility` gates sim visibility on exactly that
      // byte, so a blip nothing destroys is a ghost that keeps coming back.
      blip->DestroyIfUnused();
    } else {
      ++it;
    }
  }

  for (auto it = mBlipMap.begin(); it != mBlipMap.end();) {
    const auto node = it++;

    ReconBlip* const blip = node->second;
    if (!blip) {
      EraseReconBlipNode(this, node);
      continue;
    }

    // Falling back to `blip->GetSourceUnit()` here used to resurrect a source
    // the weak pointer had already given up on, so the entry never left the map
    // and its recon record never cleared -- a blip stranded visible forever.
    Entity* const source = node->first.sourceEntity.GetObjectPtr();

    if (!source || source->DestroyQueuedFlag != 0u) {
      // The dead entry leaves the map before any intel event or blip teardown
      // below runs.
      EraseReconBlipNode(this, node);

      // So a MOBILE source drops its blip outright, and a STRUCTURE keeps it as
      // a RECON_MaybeDead ghost until the viewer can prove the spot is empty.
      //
      // This tested `IsFakeBlip` (`mUnitConstDat.mFake`) instead, which
      // is a different field with an unrelated meaning: dead structures lost the
      // ghost they are supposed to leave behind, and dead jammers left permanent
      // decoy ghosts that nothing would ever clear.
      if (blip->mDeleteWhenStale != 0u) {
        ClearPerArmyRecon(this, blip, true);
        blip->DestroyIfUnused();
      } else {
        const bool shouldDeleteFake = BlipArmyTreatsViewerAsAlly(this, blip) ||
          (ReconCanDetectEntity(this, static_cast<Entity*>(blip), BlipProbePosition(blip), RECON_LOSNow) != RECON_None);
        if (shouldDeleteFake) {
          // Same influence-map release as the orphan arm. The stale-mobile arm
          // below deliberately has none.
          if (mIMap) {
            mIMap->RemoveEntry(static_cast<std::uint32_t>(blip->id_));
          }
          ClearPerArmyRecon(this, blip, true);
          blip->DestroyIfUnused();
        } else {
          SPerArmyReconInfo* const recon = GetPerArmyReconSlot(blip, mArmy->mConstDat.mArmyIndex);
          if (recon) {
            blip->SetReconFlags(
              mArmy->mConstDat.mArmyIndex, recon->mReconFlags | static_cast<std::uint32_t>(RECON_MaybeDead)
            );
          }
          // A plain `push_back` onto the orphan list -- no membership scan.
          mTempBlips.push_back(blip);
        }
      }
      continue;
    }
  }

  fa::vector<SNewBlip> pendingNewBlips{};
  std::size_t queryIndex = 0; // sim_ReconQueryCache: this unit's place among the queried ones
  // sim_ReconMergeWalk: the first map entry not below the last unit looked up. Only GenerateNewBlips, after the walk,
  // inserts; erases inside a unit's range leave the range's end alone (UpdateBlips relies on the same); any other
  // erase bumps gReconMapOutsideErases and the cursor is found again.
  const bool mergeWalk = sim_ReconMergeWalk;
  auto mergeCursor = mBlipMap.begin();
  std::uint64_t mergeErases = gReconMapOutsideErases;
  bool cursorBehind = false; // sim_ReconTickAhead: units with blips were passed without a lookup
  const auto findRange = [&](Unit* const unit) -> std::pair<ReconBlipMap::iterator, ReconBlipMap::iterator> {
    if (!mergeWalk) {
      return FindReconBlipRange(this, unit);
    }
    const std::uint32_t id = GetSourceEntityId(unit);
    if (mergeErases != gReconMapOutsideErases || cursorBehind) {
      cursorBehind = false;
      mergeCursor = mBlipMap.lower_bound(MakeReconProbeKey(id));
      mergeErases = gReconMapOutsideErases;
    }
    while (mergeCursor != mBlipMap.end() && mergeCursor->first.sourceEntityId < id) {
      ++mergeCursor;
    }
    const auto first = mergeCursor;
    while (mergeCursor != mBlipMap.end() && mergeCursor->first.sourceEntityId == id) {
      ++mergeCursor;
    }
    if (sim_ReconMergeCheck) {
      const auto tree = FindReconBlipRange(this, unit);
      if (tree.first != first || tree.second != mergeCursor) {
        scfa::Logf("RECONMERGE mismatch: army %d unit 0x%08x", mArmy->mConstDat.mArmyIndex, id);
        mergeCursor = tree.second;
        return tree;
      }
    }
    return {first, mergeCursor};
  };
  if (mSim->mEntityDB) {
    // `CUnitIterAllArmies(Sim*)` walks only the unit-family prefix of `mAllUnits`, in id order; blips, projectiles
    // and props never enter. Changed in our engine implementation (sim_ReconUnitFlatWalk): the units come from
    // EntityDB's flat id-ordered list instead of a walk of the tree, one node per unit; the walk stops at the first
    // entry without a unit, as the tree walk's `mCur != nullptr` does, and visits units added behind the current one,
    // as the tree walk does.
    // `known`: its detection query, when a worker made it (sim_ReconTickAhead).
    const auto visitUnit = [&](Unit* const unit, const EReconFlags* const known = nullptr) {
      if (unit->DestroyQueued()) {
        return;
      }
      if (!unit->BluePrint) {
        return;
      }
      // Allied units do get blips: that is how you see an ally's army at all,
      // and `ReconCanDetect` hands allied entities their incoming flags back
      // unchanged rather than re-deriving them from the grids. Skipping every
      // ally here made an ally's units invisible.
      if (unit->ArmyRef == mArmy) {
        return;
      }
      if (!mVisibleToReconCategory.ContainsBit(unit->BluePrint->mBlueprintOrdinal)) {
        return;
      }

      const EReconFlags detectFlags = known != nullptr ? *known : ReconTickQuery(this, unit, queryIndex++);
      auto [rangeBegin, rangeEnd] = findRange(unit);
      if (detectFlags != RECON_None) {
        if (rangeBegin == rangeEnd) {
          AppendPendingNewBlip(pendingNewBlips, unit, 0u, detectFlags);
        } else {
          UpdateBlips(rangeBegin, rangeEnd, unit, detectFlags, pendingNewBlips);
        }
        return;
      }

      if (rangeBegin != rangeEnd) {
        bool keepStaticLosBlip = false;
        SPerArmyReconInfo* const recon = GetPerArmyReconSlot(rangeBegin->second, mArmy->mConstDat.mArmyIndex);
        if (recon && (recon->mReconFlags & static_cast<std::uint32_t>(RECON_LOSEver)) != 0u && !unit->IsMobile()) {
          keepStaticLosBlip = true;
        }

        if (keepStaticLosBlip) {
          UpdateBlips(rangeBegin, rangeEnd, unit, RECON_None, pendingNewBlips);
        } else {
          DeleteBlips(rangeBegin, rangeEnd);
        }
      }
    };
#if SCFA_ARCH_64BIT
    const CEntityFlatList* const flat = sim_ReconUnitFlatWalk ? mSim->mEntityDB->FlatUnits() : nullptr;
#else
    const CEntityFlatList* const flat = nullptr;
#endif
    if (flat != nullptr) {
      flat->WalkFrom(
        VisitUnitsAhead(*this, *flat, visitUnit, pendingNewBlips, cursorBehind), [&](Entity* const entity) {
        if (entity == nullptr) {
          return false;
        }
        visitUnit(static_cast<Unit*>(entity));
        return true;
      }
      );
    } else {
      for (CUnitIterAllArmies iter(mSim); iter.mCur != nullptr; iter.Next()) {
        visitUnit(iter.mCur);
      }
    }
  }
  EndReconTickQueries(this); // Added in our engine implementation, sim_ReconQueryCache
#if SCFA_ARCH_64BIT
  gReconTickAhead.StopAndWait(); // sim_ReconTickAhead: what follows writes what its parts read
#endif

  GenerateNewBlips(pendingNewBlips);
  RebuildBlipListFromMapAndOrphans(this);

  // The per-army readout the `recon_debug` convar selects.
  if (recon_debug == mArmy->mConstDat.mArmyIndex) {
    scfa::Logf(
      "BlipMap: %i, Orphans: %i, Blip set: %i",
      static_cast<int>(mBlipMap.size()),
      static_cast<int>(mTempBlips.size()),
      static_cast<int>(mBblips.size())
    );
  }

  // Every recon tick feeds tag 3 into the sim checksum and traces the running
  // digest, before the intel grids advance.
  const std::uint32_t reconTickChecksumTag = 3u;
  mSim->mContext.Update(&reconTickChecksumTag, sizeof(reconTickChecksumTag));
  if (mSim->IsSyncLogOn()) {
    mSim->Logf("      %s\n", mSim->mContext.Digest().ToString().c_str());
  }

  TickAllReconGrids(this, dTicks);
}

namespace
{
  /**
   * Entries ahead of the walk: the blip first, then, once its cache line has arrived, what it points to.
   */
  constexpr std::size_t kBlipPrefetchFar = 12u;
  constexpr std::size_t kBlipPrefetchNear = 6u;

  void PrefetchBlipsAhead(
    ReconBlip* const* const blips,
    const std::size_t index,
    const std::size_t count,
    const std::int32_t armyIndex
  ) noexcept
  {
    if (index + kBlipPrefetchFar < count) {
      const ReconBlip* const blip = blips[index + kBlipPrefetchFar];
      __builtin_prefetch(&blip->mCreator);
      __builtin_prefetch(&blip->mReconDat);
    }
    if (index + kBlipPrefetchNear < count) {
      ReconBlip* const blip = blips[index + kBlipPrefetchNear];
      __builtin_prefetch(blip->GetPerArmyReconInfo(armyIndex));
      if (const Unit* const sourceUnit = blip->mCreator.GetObjectPtr(); sourceUnit != nullptr) {
        __builtin_prefetch(&sourceUnit->DestroyQueuedFlag);
        __builtin_prefetch(&sourceUnit->mVarDat.mHealth);
        __builtin_prefetch(&sourceUnit->AniActor);
      }
    }
  }

  /**
   * Calls `visit(blip, sourceUnit)` in map order for each mapped blip whose source unit lives.
   */
  template <class TVisit>
  void ForEachMappedBlipWithSource(
    CAiReconDBImpl& db,
    const std::int32_t armyIndex,
    TVisit&& visit
  )
  {
    const std::size_t count = db.mBlipMap.size();
    if (sim_ReconFlatWalk && db.mBblips.size() == count + db.mTempBlips.size()) {
      ReconBlip* const* const blips = db.mBblips.begin();
      for (std::size_t i = 0u; i < count; ++i) {
        PrefetchBlipsAhead(blips, i, count, armyIndex);
        ReconBlip* const blip = blips[i];
        Unit* const sourceUnit = blip->mCreator.GetObjectPtr();
        if (sourceUnit != nullptr && sourceUnit->DestroyQueuedFlag == 0u) {
          visit(blip, sourceUnit);
        }
      }
      return;
    }

    for (auto it = db.mBlipMap.begin(); it != db.mBlipMap.end(); ++it) {
      ReconBlip* const blip = it->second;
      if (!blip) {
        continue;
      }
      Unit* const sourceUnit = DecodeBlipSourceUnit(blip);
      if (sourceUnit != nullptr && sourceUnit->DestroyQueuedFlag == 0u) {
        visit(blip, sourceUnit);
      }
    }
  }
} // namespace

/**
 * Iterates current recon blips and refreshes per-army cached recon fields
 * from each live source unit.
 */
void CAiReconDBImpl::ReconRefresh()
{
  const std::int32_t armyIndex = mArmy != nullptr ? mArmy->mConstDat.mArmyIndex : -1;
  ForEachMappedBlipWithSource(*this, armyIndex, [this](ReconBlip* const blip, Unit* const sourceUnit) {
    RefreshBlip(blip, sourceUnit);
  });
}

/**
 * Emits one `OnIntelChange` script event for a single changed recon lane.
 */
void CAiReconDBImpl::CheckEvent(
  ReconBlip* const blip,
  const int newFlags,
  const EReconFlags changedFlag
)
{
  if (!mArmy || !blip) {
    return;
  }

  CAiBrain* const brain = mArmy->GetArmyBrain();
  if (!brain) {
    return;
  }

  const bool gained = (newFlags & static_cast<int>(changedFlag)) != 0;
  brain->RunScriptOnIntelChange(blip, ReconSenseLexical(changedFlag), gained);
}

/**
 * Diffs old/new recon masks and emits lane-specific intel-change callbacks.
 */
void CAiReconDBImpl::CheckIntelEvents(
  ReconBlip* const blip,
  const int oldFlags,
  const int newFlags
)
{
  if (oldFlags == newFlags) {
    return;
  }

  const int diff = oldFlags ^ newFlags;
  if ((diff & static_cast<int>(RECON_LOSNow)) != 0) {
    CheckEvent(blip, newFlags, RECON_LOSNow);
  }
  if ((diff & static_cast<int>(RECON_Radar)) != 0) {
    CheckEvent(blip, newFlags, RECON_Radar);
  }
  if ((diff & static_cast<int>(RECON_Sonar)) != 0) {
    CheckEvent(blip, newFlags, RECON_Sonar);
  }
  if ((diff & static_cast<int>(RECON_Omni)) != 0) {
    CheckEvent(blip, newFlags, RECON_Omni);
  }
}

/**
 * Materializes pending blips, updates per-army blip state, inserts them into the recon blip map and the influence map,
 * and fires `OnDetectedBy` on each detected unit.
 */
void CAiReconDBImpl::GenerateNewBlips(
  const fa::vector<SNewBlip>& pending
)
{
  for (const SNewBlip& candidate : pending) {
    ReconBlip* const blip = FindOrCreateBlip(candidate);
    if (!blip) {
      continue;
    }

    UpdateBlip(blip, candidate.sourceUnit, static_cast<std::uint32_t>(candidate.detectedFlags));
    (void)mBlipMap.insert({MakeReconMapKey(candidate.sourceUnit), blip});
    RefreshReconBlipIndex(
      this, GetSourceEntityId(candidate.sourceUnit)
    ); // Added in our engine implementation, sim_ReconBlipIndex

    // Register the new blip in the army's influence map at its current position
    // with its blueprint.
    if (mIMap) {
      mIMap->InsertEntry(static_cast<std::uint32_t>(blip->id_), blip->mVarDat.mCurTransform.pos_, blip->GetBlueprint());
    }

    // Tell the detected unit which army spotted it.
    if (Unit* const sourceUnit = candidate.sourceUnit; sourceUnit != nullptr) {
      sourceUnit->RunScriptInt("OnDetectedBy", mArmy->mConstDat.mArmyIndex + 1);
    }
  }
}

ReconBlip* CAiReconDBImpl::FindOrCreateBlip(
  const SNewBlip& candidate
)
{
  Unit* const sourceUnit = candidate.sourceUnit;
  if (!mArmy || !sourceUnit) {
    return nullptr;
  }

  const std::int32_t armyIndex = mArmy->mConstDat.mArmyIndex;
  if (armyIndex < 0) {
    return nullptr;
  }

  const bool wantFake = candidate.fake != 0u;
  for (ReconBlip* const existing : sourceUnit->mReconBlips) {
    if (!existing) {
      continue;
    }

    SPerArmyReconInfo* const perArmy = existing->GetPerArmyReconInfo(armyIndex);
    if (!perArmy || perArmy->mNeedsFlush != 0u) {
      continue;
    }

    if (existing->IsFake() == wantFake) {
      perArmy->mNeedsFlush = 1u;
      return existing;
    }
  }

  ReconBlip* const created = new ReconBlip(sourceUnit, mSim, wantFake);

  sourceUnit->mReconBlips.push_back(created);
  if (SPerArmyReconInfo* const perArmy = created->GetPerArmyReconInfo(armyIndex)) {
    perArmy->mNeedsFlush = 1u;
  }
  return created;
}

namespace
{
  /**
   * Whether the unit's poses are kept for a client at all (`POSE_HoldClientHandles`).
   */
  [[nodiscard]] bool UnitHoldsPoses(
    const Unit& unit // its AniActor is not null
  ) noexcept
  {
    return POSE_HoldClientHandles(*unit.AniActor);
  }

  /**
   * Whether the unit's current pose is one that is held whatever the client reads (x86: 11 bones).
   */
  [[nodiscard]] bool UnitPoseInBinaryLane(
    const Unit& unit // its AniActor is not null
  ) noexcept
  {
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
    (void)unit;
    return false;
#else
    const CAniPose* const pose = unit.AniActor->mPose.get();
    return pose != nullptr && pose->mBones.size() == CAniPoseBoneArray::kBinaryLaneBones;
#endif
  }

  /**
   * sim_ReconPosesFocusOnly: whether army `armyIndex`'s records take the unit's pose handles. Only the client keeps
   * them, and it reads the focus army's records alone; the others take only the poses that are always held.
   */
  [[nodiscard]] bool ArmyRecordTakesPoses(
    const std::int32_t armyIndex,
    const Unit& unit // its AniActor is not null
  ) noexcept
  {
    if (!sim_ReconPosesFocusOnly || !POSE_KeepClientHandles()) {
      return UnitHoldsPoses(unit);
    }
    const Sim* const sim = unit.SimulationRef;
    if (sim == nullptr || sim->mSyncFilter.focusArmy == armyIndex) {
      return true;
    }
    return UnitPoseInBinaryLane(unit);
  }

  /**
   * Whether this army's record of the unit holds its poses (`POSE_HoldClientHandles`). One it holds
   * from before the unit's skeleton changed is still replaced.
   */
  [[nodiscard]] bool BlipHoldsPoses(
    const SPerArmyReconInfo& perArmy,
    const Unit& unit, // its AniActor is not null
    const std::int32_t armyIndex
  ) noexcept
  {
    return ArmyRecordTakesPoses(armyIndex, unit) || perArmy.mPose.get() != nullptr ||
      perArmy.mPriorPose.get() != nullptr;
  }
} // namespace

void CAiReconDBImpl::RefreshBlip(
  ReconBlip* const blip,
  Unit* const sourceUnit
)
{
  if (!mArmy || !blip || !sourceUnit || blip->IsFake()) {
    return;
  }

  const std::int32_t armyIndex = mArmy->mConstDat.mArmyIndex;
  if (armyIndex < 0) {
    return;
  }

  SPerArmyReconInfo* const perArmy = blip->GetPerArmyReconInfo(armyIndex);
  if (!perArmy) {
    return;
  }
  blip->ClearReconSynced(armyIndex); // sim_ReconRefreshSkip: written outside the by-blip refresh

  if ((perArmy->mReconFlags & static_cast<std::uint32_t>(RECON_LOSNow)) != 0u) {
    perArmy->mMeshTypeClassId = sourceUnit->mVarDat.mMeshBlueprint;

    // `shared_ptr<RScmResource>`; the snapshot takes its own owner on the
    // control block and the temporary is released.
    //
    // This capture was missing. `ReconBlip::SyncInterface` ships `mMesh` to the
    // client in the entity-update record, and
    // `UserEntity::UpdateEntityData` only builds a mesh instance when the
    // incoming `mScmResource` is non-null -- so every recon blip arrived with no
    // scm resource and the client drew the unit's footprint and attached
    // effects but never its mesh.
    //
    // The three handles are copy-assigned straight from the fields that
    // `Entity::GetMesh`, `CAniActor::GetPriorPoseShared` and `GetPoseShared`
    // return copies of, with no by-value temporary in between. boost 1.34's
    // `shared_count::operator=` only touches reference counts when the control
    // blocks differ, so a blip whose source still holds the same mesh and poses
    // -- the common case, every tick, every army -- costs no interlocked
    // operation. When they differ, the new block is retained and the old one
    // released inside the assignment exactly as before; the temporary's extra
    // retain/release pair could never free anything, because the source field
    // keeps its own reference. Changed in our engine implementation
    // (sim_ReconBlipHandleAssign); off.
    const bool assignFromFields = sim_ReconBlipHandleAssign;
    if (!POSE_KeepClientHandles()) {
      // No client reads it (`POSE_SetKeepClientHandles`).
    } else if (assignFromFields) {
      perArmy->mMesh = sourceUnit->mVarDat.mScmResource;
    } else {
      perArmy->mMesh = sourceUnit->Entity::GetMesh();
    }

    // An animated source unit reseats both pose lanes from its actor; one
    // without an actor drops them instead.
    if (
      const CAniActor* const actor = sourceUnit->AniActor;
      actor != nullptr && !BlipHoldsPoses(*perArmy, *sourceUnit, armyIndex)
    ) {
      // No client reads them (`POSE_SetKeepClientHandles`).
    } else if (actor != nullptr) {
      blip->NotePoseMay(armyIndex); // sim_BlipPoseHint
      if (assignFromFields) {
        perArmy->mPriorPose = actor->mPriorPose;
        perArmy->mPose = actor->mPose;
      } else {
        perArmy->mPriorPose = actor->GetPriorPoseShared();
        perArmy->mPose = actor->GetPoseShared();
      }
    } else {
      perArmy->mPriorPose.reset();
      perArmy->mPose.reset();
    }

    perArmy->mHealth = sourceUnit->mVarDat.mHealth;
    perArmy->mMaxHealth = sourceUnit->mVarDat.mMaxHealth;
    perArmy->mFractionComplete = sourceUnit->mVarDat.mFractionComplete;
  }

  if ((perArmy->mReconFlags & static_cast<std::uint32_t>(RECON_AnySense)) != 0u) {
    perArmy->mMaybeDead = static_cast<std::uint8_t>(sourceUnit->IsDead() ? 1u : 0u);
  }
}

namespace
{
  /**
   * True when `target = source` would leave `target` unchanged: the same pointer and the same control block. boost
   * 1.34's `operator<` ordered shared_ptrs by owner; std's orders by `get()`, so the owner test is `owner_before`.
   */
  template <class T>
  [[nodiscard]] bool SameHandle(
    const std::shared_ptr<T>& target,
    const std::shared_ptr<T>& source
  ) noexcept
  {
    return target.get() == source.get() && !target.owner_before(source) && !source.owner_before(target);
  }

  /**
   * True when RefreshBlip's LOS branch would change any of the three handles.
   */
  [[nodiscard]] bool BlipHandlesDiffer(
    const SPerArmyReconInfo& perArmy,
    const Unit& sourceUnit
  ) noexcept
  {
    if (POSE_KeepClientHandles() && !SameHandle(perArmy.mMesh, sourceUnit.mVarDat.mScmResource)) {
      return true;
    }
    if (const CAniActor* const actor = sourceUnit.AniActor; actor != nullptr) {
      return !SameHandle(perArmy.mPriorPose, actor->mPriorPose) || !SameHandle(perArmy.mPose, actor->mPose);
    }
    // `reset()` changes a handle only when it is not already empty.
    const std::shared_ptr<CAniPose> empty;
    return !SameHandle(perArmy.mPriorPose, empty) || !SameHandle(perArmy.mPose, empty);
  }

  /**
   * `target = source`, with the displaced handle moved into `released` (empty on entry) rather than released, unless
   * `sourceKeepsOld`: then the source unit still owns it, so releasing it here cannot free it.
   */
  template <class T>
  void ExchangeHandle(
    std::shared_ptr<T>& target,
    const std::shared_ptr<T>& source,
    std::shared_ptr<T>& released,
    const bool sourceKeepsOld
  )
  {
    if (SameHandle(target, source)) {
      return;
    }
    released.swap(target);
    target = source;
    if (sourceKeepsOld) {
      released.reset();
    }
  }

  /**
   * The three handle assignments of RefreshBlip's LOS branch, in its order, keeping every
   * displaced handle the source unit does not hold.
   */
  void ExchangeBlipHandles(
    SPerArmyReconInfo& perArmy,
    const Unit& sourceUnit,
    CAiReconDBImpl::SRefreshFixups::SReleasedHandles& released
  )
  {
    // A replaced mesh is never the one the source holds (that one is the replacement).
    if (POSE_KeepClientHandles()) {
      ExchangeHandle(perArmy.mMesh, sourceUnit.mVarDat.mScmResource, released.mMesh, false);
    }

    const std::shared_ptr<CAniPose> noPose;
    const CAniActor* const actor = sourceUnit.AniActor;
    const std::shared_ptr<CAniPose>& priorPose = actor != nullptr ? actor->mPriorPose : noPose;
    const std::shared_ptr<CAniPose>& pose = actor != nullptr ? actor->mPose : noPose;
    const auto sourceHolds = [&](const std::shared_ptr<CAniPose>& handle) {
      return actor != nullptr && handle.get() != nullptr && (SameHandle(handle, priorPose) || SameHandle(handle, pose));
    };
    ExchangeHandle(perArmy.mPriorPose, priorPose, released.mPriorPose, sourceHolds(perArmy.mPriorPose));
    ExchangeHandle(perArmy.mPose, pose, released.mPose, sourceHolds(perArmy.mPose));
  }
} // namespace

#if SCFA_ARCH_64BIT // sim_ReconTickAhead
bool moho::RECON_RecordIsFresh(
  const ReconBlip& blip,
  const Unit& unit,
  const std::int32_t armyIndex
)
{
  const SPerArmyReconInfo& record = *blip.GetPerArmyReconInfo(armyIndex);
  if ((record.mReconFlags & static_cast<std::uint32_t>(RECON_LOSNow)) != 0u) {
    const auto same = [](const float left, const float right) {
      return std::bit_cast<std::uint32_t>(left) == std::bit_cast<std::uint32_t>(right);
    };
    if (
      record.mMeshTypeClassId != unit.mVarDat.mMeshBlueprint || !same(record.mHealth, unit.mVarDat.mHealth) ||
      !same(record.mMaxHealth, unit.mVarDat.mMaxHealth) ||
      !same(record.mFractionComplete, unit.mVarDat.mFractionComplete)
    ) {
      return false;
    }
    if (POSE_KeepClientHandles() && !SameHandle(record.mMesh, unit.mVarDat.mScmResource)) {
      return false;
    }
    if (unit.AniActor == nullptr) {
      if (record.mPriorPose != nullptr || record.mPose != nullptr) {
        return false;
      }
    } else if (BlipHoldsPoses(record, unit, armyIndex)) {
      return false; // the poses change at every step; RefreshBlip looks at them
    }
  }
  return (record.mReconFlags & static_cast<std::uint32_t>(RECON_AnySense)) == 0u ||
    record.mMaybeDead == static_cast<std::uint8_t>(unit.IsDead() ? 1u : 0u);
}

int moho::RECON_JammerBlips(
  const Unit& unit
) noexcept
{
  return GetActiveJammerBlipCount(&unit);
}
#endif

void CAiReconDBImpl::RefreshDeferringHandles(
  SRefreshFixups& fixups
)
{
  fixups.mCount = 0u;
  fixups.mOverflow = false;
  fixups.mByBlip = false;
  if (!mArmy || mArmy->mConstDat.mArmyIndex < 0) {
    return;
  }
  const std::int32_t armyIndex = mArmy->mConstDat.mArmyIndex;

  // ReconRefresh's walk and RefreshBlip's body with the handle assignments held back. Every
  // other write is a plain field copy into this army's slot, so their order relative to the
  // deferred assignments is unobservable.
  ForEachMappedBlipWithSource(*this, armyIndex, [&fixups, armyIndex](ReconBlip* const blip, Unit* const sourceUnit) {
    if (blip->IsFake()) {
      return;
    }
    SPerArmyReconInfo* const perArmy = blip->GetPerArmyReconInfo(armyIndex);
    if (!perArmy) {
      return;
    }
    blip->ClearReconSynced(armyIndex); // sim_ReconRefreshSkip: written outside the by-blip refresh

    if ((perArmy->mReconFlags & static_cast<std::uint32_t>(RECON_LOSNow)) != 0u) {
      perArmy->mMeshTypeClassId = sourceUnit->mVarDat.mMeshBlueprint;
      const CAniActor* const sourceActor = sourceUnit->AniActor;
      if (
        (sourceActor == nullptr || BlipHoldsPoses(*perArmy, *sourceUnit, armyIndex)) &&
        BlipHandlesDiffer(*perArmy, *sourceUnit)
      ) {
        if (fixups.mCount < SRefreshFixups::kCapacity) {
          blip->NotePoseMay(armyIndex); // sim_BlipPoseHint
          ExchangeBlipHandles(*perArmy, *sourceUnit, fixups.mReleased[fixups.mCount++]);
        } else {
          fixups.mOverflow = true;
        }
      }
      perArmy->mHealth = sourceUnit->mVarDat.mHealth;
      perArmy->mMaxHealth = sourceUnit->mVarDat.mMaxHealth;
      perArmy->mFractionComplete = sourceUnit->mVarDat.mFractionComplete;
    }

    if ((perArmy->mReconFlags & static_cast<std::uint32_t>(RECON_AnySense)) != 0u) {
      perArmy->mMaybeDead = static_cast<std::uint8_t>(sourceUnit->IsDead() ? 1u : 0u);
    }
  });
}

std::vector<ReconBlip*>& CAiReconDBImpl::RefreshWalk()
{
  static std::vector<ReconBlip*> sWalk;
  return sWalk;
}

namespace
{
  /**
   * Writes only a value that changed: most of a step's values are the last step's, and a line left clean moves
   * between cores and to memory for free.
   */
  void AssignIfChanged(
    float& target,
    const float& source
  ) noexcept
  {
    if (std::bit_cast<std::uint32_t>(target) != std::bit_cast<std::uint32_t>(source)) {
      target = source;
    }
  }

  [[nodiscard]] bool IsBinaryLanePose(
    const std::shared_ptr<CAniPose>& pose
  ) noexcept
  {
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
    (void)pose;
    return false;
#else
    return pose != nullptr && pose->mBones.size() == CAniPoseBoneArray::kBinaryLaneBones;
#endif
  }

  /**
   * Whether army `armyIndex`'s record holds a pose handle, for the by-blip refresh only (it is the one reader of this
   * blip's records while it runs). sim_BlipPoseHint: a clear bit answers without reading the handles.
   */
  [[nodiscard]] bool RecordHoldsPose(
    ReconBlip& blip,
    const std::int32_t armyIndex,
    const SPerArmyReconInfo& perArmy
  ) noexcept
  {
    const bool hint = sim_BlipPoseHint;
    if (hint && !blip.PoseMay(armyIndex)) {
#if SCFA_ARCH_64BIT
      if (sim_SyncUnitDeltaCheck && (perArmy.mPose.get() != nullptr || perArmy.mPriorPose.get() != nullptr)) {
        static std::atomic<unsigned> sMismatches{0u};
        if (sMismatches.fetch_add(1u, std::memory_order_relaxed) < 50u) {
          scfa::Warnf("POSEHINT mismatch: army %d record holds a pose with its bit clear", static_cast<int>(armyIndex));
        }
      }
#endif
      return false;
    }
    const bool holds = perArmy.mPose.get() != nullptr || perArmy.mPriorPose.get() != nullptr;
    if (hint && !holds) {
      blip.ClearPoseMay(armyIndex);
    }
    return holds;
  }
} // namespace

void CAiReconDBImpl::RefreshByBlip(
  const std::size_t chunk,
  const std::span<const SRefreshTarget> targets
)
{
  const std::vector<ReconBlip*>& walk = RefreshWalk();
  const std::size_t count = walk.size();
  const std::size_t begin = std::min(count, chunk * SRefreshFixups::kChunk);
  const std::size_t end = std::min(count, begin + SRefreshFixups::kChunk);
  for (const SRefreshTarget& target : targets) {
    target.mFixups->mChunkCounts[chunk] = 0u;
  }

  for (std::size_t i = begin; i < end; ++i) {
    if (i + kBlipPrefetchFar < count) {
      const ReconBlip* const ahead = walk[i + kBlipPrefetchFar];
      __builtin_prefetch(&ahead->mCreator);
      __builtin_prefetch(&ahead->mReconDat);
    }
    if (i + kBlipPrefetchNear < count) {
      const ReconBlip* const ahead = walk[i + kBlipPrefetchNear];
      if (const Unit* const unit = ahead->mCreator.GetObjectPtr(); unit != nullptr) {
        __builtin_prefetch(&unit->DestroyQueuedFlag);
        __builtin_prefetch(&unit->mVarDat.mHealth);
        __builtin_prefetch(&unit->AniActor);
        __builtin_prefetch(ahead->mReconDat.begin());
      }
    }

    ReconBlip* const blip = walk[i];
    const Unit* const sourceUnit = blip->mCreator.GetObjectPtr();
    if (sourceUnit == nullptr || sourceUnit->DestroyQueuedFlag != 0u || blip->IsFake()) {
      continue;
    }

    const CAniActor* const sourceActor = sourceUnit->AniActor;
    const bool holdPoses = sourceActor == nullptr || POSE_HoldClientHandles(*sourceActor);
    // sim_ReconPosesFocusOnly (ArmyRecordTakesPoses): in the client, armies other than the focus army take only the
    // poses that are always held.
    const Sim* const focusSim = sourceUnit->SimulationRef;
    const bool focusOnly =
      sourceActor != nullptr && focusSim != nullptr && sim_ReconPosesFocusOnly && POSE_KeepClientHandles();
    const std::int32_t focusArmy = focusOnly ? focusSim->mSyncFilter.focusArmy : -1;
    const bool laneHold = focusOnly && UnitPoseInBinaryLane(*sourceUnit);
    const std::uint8_t maybeDead = sourceUnit->IsDead() ? 1u : 0u;
    const std::uint32_t knownBy = blip->KnownByArmies();
#if SCFA_ARCH_64BIT
    // sim_ReconRefreshSkip: an army whose record already holds this source's values, holds no poses and would get no
    // handle work (its source's poses are not kept for clients) is passed without reading the record: every write
    // below would leave it as it is.
    const bool skipOn = sim_ReconRefreshSkip;
    std::uint32_t synced = 0u;
    bool skipFree = false;
    std::uint32_t nowSynced = 0u;
    if (skipOn) {
      const SSTIEntityVariableData& source = sourceUnit->mVarDat;
      const bool same = blip->mSumValid == gReconSkipGeneration &&
        std::bit_cast<std::uint32_t>(blip->mSumHealth) == std::bit_cast<std::uint32_t>(source.mHealth) &&
        std::bit_cast<std::uint32_t>(blip->mSumMaxHealth) == std::bit_cast<std::uint32_t>(source.mMaxHealth) &&
        std::bit_cast<std::uint32_t>(blip->mSumFraction) == std::bit_cast<std::uint32_t>(source.mFractionComplete) &&
        blip->mSumMesh == source.mMeshBlueprint && blip->mSumDead == maybeDead;
      if (same) {
        synced = std::atomic_ref(blip->mReconSynced).load(std::memory_order_relaxed);
      } else {
        std::atomic_ref(blip->mReconSynced).store(0u, std::memory_order_relaxed);
        blip->mSumHealth = source.mHealth;
        blip->mSumMaxHealth = source.mMaxHealth;
        blip->mSumFraction = source.mFractionComplete;
        blip->mSumMesh = source.mMeshBlueprint;
        blip->mSumDead = maybeDead;
        blip->mSumValid = gReconSkipGeneration;
      }
      skipFree = !POSE_KeepClientHandles();
    }
#endif
    for (const SRefreshTarget& target : targets) {
      if (target.mArmyIndex < 32 && (knownBy >> target.mArmyIndex & 1u) == 0u) {
        continue;
      }
#if SCFA_ARCH_64BIT // sim_ReconRefreshSkip
      if (skipFree && target.mArmyIndex < 32 && (synced >> target.mArmyIndex & 1u) != 0u) {
        continue;
      }
#endif
      SPerArmyReconInfo* const perArmy = blip->GetPerArmyReconInfo(target.mArmyIndex);
      if (perArmy == nullptr) {
        continue;
      }
      const std::uint32_t flags = perArmy->mReconFlags;
      if ((flags & static_cast<std::uint32_t>(RECON_LOSNow)) != 0u) {
        if (perArmy->mMeshTypeClassId != sourceUnit->mVarDat.mMeshBlueprint) {
          perArmy->mMeshTypeClassId = sourceUnit->mVarDat.mMeshBlueprint;
        }
        // sim_BlipPoseHint: holdPoses already holds the unit's part of BlipHoldsPoses; the record's part comes from
        // the hint when it can.
        if (
          ((focusOnly ? (target.mArmyIndex == focusArmy || laneHold) : holdPoses) ||
           RecordHoldsPose(*blip, target.mArmyIndex, *perArmy)) &&
          BlipHandlesDiffer(*perArmy, *sourceUnit)
        ) {
          SRefreshFixups& fixups = *target.mFixups;
          SRefreshFixups::SReleasedHandles& released = fixups.mReleased[begin + fixups.mChunkCounts[chunk]++];
          blip->NotePoseMay(target.mArmyIndex);
          ExchangeBlipHandles(*perArmy, *sourceUnit, released);
          released.mSourceEntityId = static_cast<std::uint32_t>(sourceUnit->id_);
          released.mBinaryLane = IsBinaryLanePose(released.mPriorPose) || IsBinaryLanePose(released.mPose);
        }
        AssignIfChanged(perArmy->mHealth, sourceUnit->mVarDat.mHealth);
        AssignIfChanged(perArmy->mMaxHealth, sourceUnit->mVarDat.mMaxHealth);
        AssignIfChanged(perArmy->mFractionComplete, sourceUnit->mVarDat.mFractionComplete);
      }
      if ((flags & static_cast<std::uint32_t>(RECON_AnySense)) != 0u && perArmy->mMaybeDead != maybeDead) {
        perArmy->mMaybeDead = maybeDead;
      }
#if SCFA_ARCH_64BIT // sim_ReconRefreshSkip
      if (skipOn && target.mArmyIndex < 32 && !RecordHoldsPose(*blip, target.mArmyIndex, *perArmy)) {
        nowSynced |= 1u << target.mArmyIndex;
      }
#endif
    }
#if SCFA_ARCH_64BIT // sim_ReconRefreshSkip
    if (nowSynced != 0u) {
      std::atomic_ref(blip->mReconSynced).fetch_or(nowSynced, std::memory_order_relaxed);
    }
#endif
  }
}

void CAiReconDBImpl::ApplyRefreshFixups(
  SRefreshFixups& fixups
)
{
  if (fixups.mByBlip) {
    fixups.mByBlip = false;
    // On x86 the order in which poses of 11 bones are freed counts (`POSE_HoldClientHandles`): those go last, in map
    // order.
    static std::vector<SRefreshFixups::SReleasedHandles*> sInOrder;
    sInOrder.clear();
    const std::size_t chunks = (RefreshWalk().size() + SRefreshFixups::kChunk - 1u) / SRefreshFixups::kChunk;
    for (std::size_t chunk = 0u; chunk < chunks; ++chunk) {
      for (std::uint32_t i = 0u; i < fixups.mChunkCounts[chunk]; ++i) {
        SRefreshFixups::SReleasedHandles& released = fixups.mReleased[chunk * SRefreshFixups::kChunk + i];
        if (released.mBinaryLane) {
          sInOrder.push_back(&released);
          continue;
        }
        released.mMesh.reset();
        released.mPriorPose.reset();
        released.mPose.reset();
      }
      fixups.mChunkCounts[chunk] = 0u;
    }
    std::ranges::sort(sInOrder, {}, &SRefreshFixups::SReleasedHandles::mSourceEntityId);
    for (SRefreshFixups::SReleasedHandles* const released : sInOrder) {
      released->mMesh.reset();
      released->mPriorPose.reset();
      released->mPose.reset();
    }
    return;
  }

  // The releases RefreshBlip would have made, in its order: blip by blip in map order, and mesh,
  // prior pose, pose within a blip.
  for (std::size_t i = 0; i < fixups.mCount; ++i) {
    SRefreshFixups::SReleasedHandles& released = fixups.mReleased[i];
    released.mMesh.reset();
    released.mPriorPose.reset();
    released.mPose.reset();
  }
  fixups.mCount = 0u;

  if (fixups.mOverflow) {
    // The blips past the recorded ones (a map-order suffix) still need their handles. RefreshBlip
    // is idempotent over unchanged sources, so the full serial pass finishes them, releasing
    // handles in map order after the ones above.
    fixups.mOverflow = false;
    ReconRefresh();
  }
}

void CAiReconDBImpl::UpdateBlip(
  ReconBlip* const blip,
  Unit* const sourceUnit,
  std::uint32_t newFlags
)
{
  if (!mArmy || !blip) {
    return;
  }

  const std::int32_t armyIndex = mArmy->mConstDat.mArmyIndex;
  SPerArmyReconInfo* const perArmy = blip->GetPerArmyReconInfo(armyIndex);
  if (!perArmy) {
    return;
  }

  Sim* const sim = mArmy->GetSim();
  const std::uint32_t blipId = static_cast<std::uint32_t>(blip->id_);

  if (sim) {
    sim->Logf("  UpdateBlip(blip=0x%08x):\n", blipId);
    std::uint32_t checksumTag = 4u;
    sim->mContext.Update(&checksumTag, sizeof(checksumTag));
    checksumTag = blipId;
    sim->mContext.Update(&checksumTag, sizeof(checksumTag));
  }

  const std::uint32_t oldFlags = perArmy->mReconFlags;
  if (blip->IsFake()) {
    Entity* const sourceEntity = sourceUnit ? static_cast<Entity*>(sourceUnit) : nullptr;
    newFlags = static_cast<std::uint32_t>(
      ReconCanDetectEntity(this, sourceEntity, blip->mVarDat.mCurTransform.pos_, RECON_AnySense)
    );
  }

  newFlags |= (oldFlags & 0x30u);

  if (sim) {
    sim->Logf("    newflags=0x%08x\n", newFlags);
    sim->mContext.Update(&newFlags, sizeof(newFlags));
  }

  if ((newFlags & static_cast<std::uint32_t>(RECON_LOSNow)) != 0u && sourceUnit) {
#if SCFA_ARCH_64BIT
    // sim_BlipHotFlags: a blip that holds its unit's name as it is now is left alone, and neither name (a line of the
    // unit, a line of the blip) is read.
    if (!sim_BlipHotFlags || blip->mNameCurrent == 0u || blip->GetCreator() != sourceUnit) {
      const fa::string& customName = sourceUnit->mUnitVarDat.mCustomName;
      fa::string& blipName = blip->mUnitVarDat.mCustomName;
      if (blipName.view() != customName.view()) {
        blip->mSyncColdSent = 0u; // sim_SyncUnitDelta
        blipName.assign(customName.c_str(), customName.size());
      }
      // Only a blip in its unit's list hears of the unit's next name.
      blip->mNameCurrent = static_cast<std::uint8_t>(IsListedBlipOf(sourceUnit, blip) ? 1u : 0u);
    }
#else
    const std::string customName = sourceUnit->GetCustomName();
    blip->mUnitVarDat.mCustomName.assign(customName.c_str(), customName.size());
#endif
    newFlags |= static_cast<std::uint32_t>(RECON_LOSEver);
    if (blip->IsFake()) {
      newFlags |= static_cast<std::uint32_t>(RECON_KnownFake);
    }
  }

  if (blip->IsFake()) {
    bool markKnownFake = false;
    if ((newFlags & static_cast<std::uint32_t>(RECON_Omni)) != 0u) {
      markKnownFake = true;
    } else if (!sourceUnit) {
      markKnownFake = true;
    } else if (IsAlliedOrSameArmy(mArmy, sourceUnit->ArmyRef)) {
      markKnownFake = true;
    } else {
      const SFootprint& footprint = sourceUnit->GetFootprint();
      const float maxFootprint = static_cast<float>(std::max(footprint.mSizeX, footprint.mSizeZ));
      STIMap* const map = sourceUnit->SimulationRef ? sourceUnit->SimulationRef->mMapData : nullptr;
      const bool useWholeMap = mArmy->UseWholeMap();
      // `STIMap::IsWithin` -- whole-map bounds are `width-1`/`height-1` with
      // strict `<`, the playable rect is used alone.
      if (map && !map->IsWithin(blip->mVarDat.mCurTransform.pos_, maxFootprint, useWholeMap)) {
        markKnownFake = true;
      }
    }

    if (markKnownFake) {
      newFlags |= static_cast<std::uint32_t>(RECON_KnownFake);
    }
  }

  blip->SetReconFlags(armyIndex, newFlags);
  RefreshBlip(blip, sourceUnit);

  const std::uint32_t refreshedFlags = perArmy->mReconFlags;
  if (sim) {
    sim->Logf("    mReconFlags=0x%08x [second]\n", refreshedFlags);
    sim->mContext.Update(&refreshedFlags, sizeof(refreshedFlags));
  }

  if (mIMap) {
    mIMap->UpdateBlipPosition(
      static_cast<std::uint32_t>(blip->id_),
      blip->mVarDat.mCurTransform.pos_,
      static_cast<const RUnitBlueprint*>(blip->GetBlueprint())
    );
  }
  CheckIntelEvents(blip, static_cast<int>(oldFlags), static_cast<int>(refreshedFlags));
}

/**
 * range-pair, Unit *, EReconFlags, fa::vector<SNewBlip> & Updates all map-owned blips for one source unit, prunes
 * excess fake jammer blips, and enqueues pending fake blips when jammer count increased.
 */
void CAiReconDBImpl::UpdateBlips(
  ReconBlipMap::iterator it,
  const ReconBlipMap::iterator end,
  Unit* const sourceUnit,
  const EReconFlags detectedFlags,
  fa::vector<CAiReconDBImpl::SNewBlip>& pending
)
{
  // ReconTick hands over the range it already looked up.
  if (!sourceUnit || it == end) {
    return;
  }

  const std::int32_t requiredFakeBlips = std::max(0, GetActiveJammerBlipCount(sourceUnit));
  std::int32_t refreshedFakeBlips = 0;

  while (it != end) {
    const auto node = it++;

    ReconBlip* const blip = node->second;
    if (!blip) {
      EraseReconBlipNode(this, node);
      continue;
    }

    if (IsFakeBlip(blip)) {
      if (refreshedFakeBlips >= requiredFakeBlips) {
        // The surplus jammer entry leaves the map first; the intel events and
        // blip teardown follow.
        EraseReconBlipNode(this, node);
        DeleteBlip(blip);
        continue;
      }

      UpdateBlip(blip, sourceUnit, static_cast<std::uint32_t>(detectedFlags));
      ++refreshedFakeBlips;
      continue;
    }

    UpdateBlip(blip, sourceUnit, static_cast<std::uint32_t>(detectedFlags));
  }

  while (refreshedFakeBlips < requiredFakeBlips) {
    AppendPendingNewBlip(pending, sourceUnit, 1u, detectedFlags);
    ++refreshedFakeBlips;
  }
}

void CAiReconDBImpl::DeleteBlip(
  ReconBlip* const blip
)
{
  if (!mArmy || !blip) {
    return;
  }

  const std::int32_t armyIndex = mArmy->mConstDat.mArmyIndex;
  SPerArmyReconInfo* const perArmy = blip->GetPerArmyReconInfo(armyIndex);
  if (!perArmy) {
    return;
  }

  const int oldFlags = static_cast<int>(perArmy->mReconFlags);
  CheckIntelEvents(blip, oldFlags, 0);
  perArmy->mNeedsFlush = 0u;
  blip->SetReconFlags(armyIndex, 0u);
  blip->DestroyIfUnused();
}

/**
 * range-pair Clears this army's recon state for all map blips from one source unit and removes that source's range from
 * the typed recon map.
 */
void CAiReconDBImpl::DeleteBlips(
  const ReconBlipMap::iterator first,
  const ReconBlipMap::iterator last
)
{
  // The range comes from ReconTick's lookup.
  for (auto it = first; it != last; ++it) {
    if (ReconBlip* const blip = it->second; blip != nullptr) {
      DeleteBlip(blip);
    }
  }
  const bool erasesAny = first != last;
  const std::uint32_t sourceEntityId = erasesAny ? first->first.sourceEntityId : 0u;
  (void)mBlipMap.erase(first, last);
  if (erasesAny) {
    RefreshReconBlipIndex(this, sourceEntityId);
  }
}

/**
 * Computes one-army point recon senses (LOS/radar/sonar/omni) before
 * counter-intel suppression.
 */
EReconFlags CAiReconDBImpl::GetNewReconFor(
  const SReconPointProbe& probe,
  const EReconFlags oldFlags,
  const bool belowWater
) const
{
  EReconFlags detected = RECON_None;
  if (mFogOfWar == 0 || mVisionGrid.get() == nullptr) {
    detected = RECON_LOSNow;
  } else if (HasFlag(oldFlags, RECON_LOSNow)) {
    const CIntelGrid* const losGrid = belowWater ? mWaterGrid.get() : mVisionGrid.get();
    if (probe.IsVisibleIn(losGrid)) {
      detected = RECON_LOSNow;
    }
  }

  // The entity's `IsUnit`/`IsReconBlip` identity and layer were read once into
  // the probe.
  const bool sonarEligible = belowWater || probe.mUsesWaterSenseLane;

  if (sonarEligible && HasFlag(oldFlags, RECON_Sonar) && probe.IsVisibleIn(mSonarGrid.get())) {
    detected = MergeFlags(detected, RECON_Sonar);
  }

  if (!belowWater && HasFlag(oldFlags, RECON_Radar) && probe.IsVisibleIn(mRadarGrid.get())) {
    detected = MergeFlags(detected, RECON_Radar);
  }

  if (HasFlag(oldFlags, RECON_Omni) && probe.IsVisibleIn(mOmniGrid.get())) {
    detected = MergeFlags(detected, RECON_Omni);
  }

  return detected;
}

/**
 * Applies point counter-intel and stealth/counter-stealth suppression to
 * raw recon flags.
 */
EReconFlags CAiReconDBImpl::ApplyReconCounters(
  const SReconPointProbe& probe,
  EReconFlags flags
) const
{
  Unit* const unit = probe.mUnit;

  if (HasFlag(flags, RECON_Omni)) {
    return flags;
  }

  const CIntel* const intel = unit ? unit->GetIntelManager() : nullptr;
  const bool activeCloak = intel && intel->mCloak.present != 0u && intel->mCloak.enabled != 0u;

  if (probe.IsVisibleIn(mRCIGrid.get())) {
    flags = ClearFlag(flags, RECON_Radar);
  }
  if (probe.IsVisibleIn(mSCIGrid.get())) {
    flags = ClearFlag(flags, RECON_Sonar);
  }

  if (activeCloak || probe.IsVisibleIn(mVCIGrid.get())) {
    flags = ClearFlag(flags, RECON_LOSNow);
  }

  if (intel && !HasFlag(flags, RECON_LOSNow)) {
    if (intel->mRadarStealth.present != 0u && intel->mRadarStealth.enabled != 0u) {
      flags = ClearFlag(flags, RECON_Radar);
    }
    if (intel->mSonarStealth.present != 0u && intel->mSonarStealth.enabled != 0u) {
      flags = ClearFlag(flags, RECON_Sonar);
    }
  }

  return flags;
}

/**
 * Merges point recon senses from this army and allied recon DBs, then
 * applies point counter-intel filtering.
 */
EReconFlags CAiReconDBImpl::GetReconFlags(
  Entity* const entity,
  const moho::math::Vector3f& pos,
  const EReconFlags oldFlags,
  const bool belowWater
) const
{
  const SReconPointProbe probe(entity, pos);
  EReconFlags combined = GetNewReconFor(probe, oldFlags, belowWater);

  if (mSim && mArmy && mArmy->mConstDat.mArmyIndex >= 0) {
    const std::uint32_t viewerArmyId = static_cast<std::uint32_t>(mArmy->mConstDat.mArmyIndex);
    const std::size_t armyCount = mSim->mArmiesList.size();
    for (std::size_t i = 0; i < armyCount; ++i) {
      CArmyImpl* const allyArmy = mSim->mArmiesList[i];
      if (!allyArmy || !allyArmy->mVarDat.mAllies.Contains(viewerArmyId)) {
        continue;
      }

      CAiReconDBImpl* const allyReconDb = allyArmy->GetReconDB();
      // Every army is in its own ally set. `GetNewReconFor` is a const read of
      // grids and the probe (no state, RNG or script), and its result is
      // OR-merged, so the repeat cannot change `combined`.
      if (!allyReconDb || (sim_ReconSkipSelfAlly && allyReconDb == this)) {
        continue;
      }

      combined = MergeFlags(combined, allyReconDb->GetNewReconFor(probe, oldFlags, belowWater));
    }
  }

  if (combined == RECON_None) {
    return RECON_None;
  }

  return ApplyReconCounters(probe, combined);
}

/**
 * Merges rectangle recon detection across this army and allied recon DBs, then
 * applies rectangle counter-intel filtering.
 */
EReconFlags CAiReconDBImpl::GetReconFlagsForRect(
  const moho::Rect2<int>& rect,
  const EReconFlags oldFlags,
  const bool isUnderwater
) const
{
  EReconFlags combined = GetDetection(rect, oldFlags, isUnderwater);

  if (mSim && mArmy && mArmy->mConstDat.mArmyIndex >= 0) {
    const std::uint32_t viewerArmyId = static_cast<std::uint32_t>(mArmy->mConstDat.mArmyIndex);
    const std::size_t armyCount = mSim->mArmiesList.size();
    for (std::size_t i = 0; i < armyCount; ++i) {
      CArmyImpl* const allyArmy = mSim->mArmiesList[i];
      if (!allyArmy || !allyArmy->mVarDat.mAllies.Contains(viewerArmyId)) {
        continue;
      }

      CAiReconDBImpl* const allyReconDb = allyArmy->GetReconDB();
      // Skips this recon DB's repeat visit, as in `GetReconFlags`:
      // `GetDetection` is a const grid read and the result is OR-merged.
      if (!allyReconDb || (sim_ReconSkipSelfAlly && allyReconDb == this)) {
        continue;
      }

      combined = MergeFlags(combined, allyReconDb->GetDetection(rect, oldFlags, isUnderwater));
    }
  }

  if (combined == RECON_None) {
    return RECON_None;
  }

  return DoCounterDetection(rect, combined);
}

/**
 * Computes direct recon senses (LOS/radar/sonar/omni) for this army over one
 * world-space rectangle.
 */
EReconFlags CAiReconDBImpl::GetDetection(
  const moho::Rect2<int>& rect,
  const EReconFlags oldFlags,
  const bool isUnderwater
) const
{
  EReconFlags detected = RECON_None;

  if (mFogOfWar == 0 || mVisionGrid.get() == nullptr) {
    detected = RECON_LOSNow;
  } else if (HasFlag(oldFlags, RECON_LOSNow)) {
    if (isUnderwater) {
      if (mWaterGrid.get() && mWaterGrid.get()->IsVisible(rect)) {
        detected = RECON_LOSNow;
      }
    } else if (mVisionGrid.get()->IsVisible(rect)) {
      detected = RECON_LOSNow;
    }
  }

  const EReconFlags pingSense = isUnderwater ? RECON_Sonar : RECON_Radar;
  const CIntelGrid* const pingGrid = isUnderwater ? mSonarGrid.get() : mRadarGrid.get();
  if (HasFlag(oldFlags, pingSense) && pingGrid && pingGrid->IsVisible(rect)) {
    detected = MergeFlags(detected, pingSense);
  }

  if (HasFlag(oldFlags, RECON_Omni) && mOmniGrid.get() && mOmniGrid.get()->IsVisible(rect)) {
    detected = MergeFlags(detected, RECON_Omni);
  }

  return detected;
}

/**
 * Clears recon senses suppressed by active counter-intel grids.
 */
EReconFlags CAiReconDBImpl::DoCounterDetection(
  const moho::Rect2<int>& rect,
  EReconFlags flags
) const
{
  if (HasFlag(flags, RECON_Omni)) {
    return flags;
  }

  if (mRCIGrid.get() && mRCIGrid.get()->IsVisible(rect)) {
    flags = ClearFlag(flags, RECON_Radar);
  }
  if (mSCIGrid.get() && mSCIGrid.get()->IsVisible(rect)) {
    flags = ClearFlag(flags, RECON_Sonar);
  }
  if (mVCIGrid.get() && mVCIGrid.get()->IsVisible(rect)) {
    flags = ClearFlag(flags, RECON_LOSNow);
  }
  return flags;
}

EReconFlags CAiReconDBImpl::ReconCanDetect(
  const moho::Rect2<int>& rect,
  const float y,
  const int oldFlags
) const
{
  const EReconFlags senseMask = static_cast<EReconFlags>(oldFlags);
  // Added in our engine implementation (water bodies): the level at the
  // rectangle's centre.
  const float waterElevation = mMapData
    ? mMapData->GetWaterElevationAt(
        static_cast<float>(rect.x0 + rect.x1) * 0.5f, static_cast<float>(rect.z0 + rect.z1) * 0.5f
      )
    : -10000.0f;
  const bool isUnderwater = waterElevation > y;
  return GetReconFlagsForRect(rect, senseMask, isUnderwater);
}

/**
 * Applies map/alliance/layer gates for one entity probe, then resolves
 * point recon flags through `GetReconFlags`.
 */
EReconFlags CAiReconDBImpl::ReconCanDetect(
  Entity* const ent,
  const moho::math::Vector3f& pos,
  const EReconFlags oldFlags
) const
{
  if (!ent) {
    const float waterElevation =
      mMapData ? mMapData->GetWaterElevationAt(pos.x, pos.z) : -10000.0f; // Added in our engine implementation
    const bool belowWater = waterElevation > pos.y;
    return GetReconFlags(nullptr, pos, oldFlags, belowWater);
  }

  if (mMapData && mArmy) {
    // `STIMap::IsWithin(pos, 0.0f, UseWholeMap())`.
    if (!mMapData->IsWithin(pos, 0.0f, mArmy->UseWholeMap())) {
      return RECON_None;
    }
  }

  if (IsAlliedOrSameArmy(mArmy, ent->ArmyRef)) {
    return oldFlags;
  }

  const bool belowWater = ent->mVarDat.mLayerMask == LAYER_Seabed || ent->mVarDat.mLayerMask == LAYER_Sub;
  return GetReconFlags(ent, pos, oldFlags, belowWater);
}

/**
 * Probes LOS at the far beam endpoint selected by `mFromStart`.
 */
bool CAiReconDBImpl::BeamIsVisible(
  const SWorldBeam& beam
) const
{
  if (beam.mFromStart) {
    return ReconCanDetect(beam.mCurEnd.pos_, RECON_LOSNow) != RECON_None;
  }

  moho::math::Vector3f beamEndProbe{
    beam.mCurStart.pos_.x + beam.mEnd.x,
    beam.mCurStart.pos_.y + beam.mEnd.y,
    beam.mCurStart.pos_.z + beam.mEnd.z,
  };
  return ReconCanDetect(beamEndProbe, RECON_LOSNow) != RECON_None;
}

EReconFlags CAiReconDBImpl::ReconCanDetect(
  const moho::math::Vector3f& pos,
  const int oldFlags
) const
{
  const float waterElevation =
    mMapData ? mMapData->GetWaterElevationAt(pos.x, pos.z) : -10000.0f; // Added in our engine implementation
  const bool belowWater = waterElevation > pos.y;
  return GetReconFlags(nullptr, pos, static_cast<EReconFlags>(oldFlags), belowWater);
}

/**
 * Appends blips whose source-unit collision primitive overlaps `box`.
 */
void CAiReconDBImpl::ReconGetBlips(
  const moho::math::Box3<float>& box,
  scfa::core::FastVector<Entity*>* const outBlips
) const
{
  for (ReconBlip* const blip : mBblips) {
    if (!blip) {
      continue;
    }
    if (DoesBlipSourceCollideBox(blip, box)) {
      outBlips->PushBack(static_cast<Entity*>(blip));
    }
  }
}

/**
 * Appends blips whose world position is inside a sphere centered at `center`
 * with radius `radius` (3D distance check, no output clear).
 */
void CAiReconDBImpl::ReconGetBlips(
  const moho::math::Vector3f& center,
  const float radius,
  scfa::core::FastVector<Entity*>* const outBlips
) const
{
  const float radiusSquared = radius * radius;
  for (ReconBlip* const blip : mBblips) {
    if (!blip) {
      continue;
    }
    // The probe is the blip's PENDING position, and the squared
    // distance sums x, z, then y.
    const moho::math::Vector3f pos = BlipProbePosition(blip);
    const float dx = pos.x - center.x;
    const float dz = pos.z - center.z;
    const float dy = pos.y - center.y;
    if (((dx * dx) + (dz * dz)) + (dy * dy) <= radiusSquared) {
      outBlips->PushBack(static_cast<Entity*>(blip));
    }
  }
}

/**
 * Returns the per-army current blip list container by reference.
 */
const fa::vector<ReconBlip*>& CAiReconDBImpl::ReconGetBlips() const
{
  return mBblips;
}

std::shared_ptr<CIntelGrid> CAiReconDBImpl::ReconGetVisionGrid() const
{
  return mVisionGrid;
}

std::shared_ptr<CIntelGrid> CAiReconDBImpl::ReconGetWaterGrid() const
{
  return mWaterGrid;
}

std::shared_ptr<CIntelGrid> CAiReconDBImpl::ReconGetRadarGrid() const
{
  return mRadarGrid;
}

std::shared_ptr<CIntelGrid> CAiReconDBImpl::ReconGetSonarGrid() const
{
  return mSonarGrid;
}

std::shared_ptr<CIntelGrid> CAiReconDBImpl::ReconGetOmniGrid() const
{
  return mOmniGrid;
}

std::shared_ptr<CIntelGrid> CAiReconDBImpl::ReconGetRCIGrid() const
{
  return mRCIGrid;
}

std::shared_ptr<CIntelGrid> CAiReconDBImpl::ReconGetSCIGrid() const
{
  return mSCIGrid;
}

std::shared_ptr<CIntelGrid> CAiReconDBImpl::ReconGetVCIGrid() const
{
  return mVCIGrid;
}

/**
 * Updates `mFogOfWar` only when a vision grid exists.
 */
void CAiReconDBImpl::ReconSetFogOfWar(
  const bool enabled
)
{
  if (mVisionGrid.get()) {
    mFogOfWar = static_cast<std::uint8_t>(enabled ? 1u : 0u);
  }
}

/**
 * Returns true when fog-of-war mode is enabled and vision grid storage exists.
 */
bool CAiReconDBImpl::ReconGetFogOfWar() const
{
  return mFogOfWar != 0 && mVisionGrid.get() != nullptr;
}

/**
 * Intentionally empty hook (binary no-op).
 */
void CAiReconDBImpl::UpdateSimChecksum() {}

/**
 * Returns the first recon blip entry keyed by `unit`'s id in the recon map
 * (`find`), or `nullptr` when the unit has none.
 */
ReconBlip* CAiReconDBImpl::ReconGetBlip(
  Unit* const unit
) const
{
  if (!unit) {
    return nullptr;
  }

  // `find`, not a bare `lower_bound`: for a unit with no blip a lower bound is the next unit's
  // entry, and `Unit::UpdateBlipsInRange` gates its candidate list on this call returning null.
  // Changed in our engine implementation (sim_ReconBlipIndex): the same answer from the id index,
  // built here on first use.
  if (sim_ReconBlipIndex && !IsSimWorkerThread()) {
    if (!mBlipIndex.IsBuilt()) {
      mBlipIndex.Start(mBlipMap.size());
      for (auto entry = mBlipMap.begin(); entry != mBlipMap.end(); entry = mBlipMap.upper_bound(entry->first)) {
        mBlipIndex.Set(entry->first.sourceEntityId, entry->second); // the first of its id
      }
    }
    return mBlipIndex.Find(GetSourceEntityId(unit));
  }
  const auto found = mBlipMap.find(MakeReconProbeKey(GetSourceEntityId(unit)));
  return (found != mBlipMap.end()) ? found->second : nullptr;
}

/**
 * Returns `unit`'s blips that this army does not know to be fake. The probe key is a real `SReconKey` built from the
 * unit (then its id), alive for the whole walk and unlinked; `equal_range` runs on it.
 */
EntitySetTemplate<Entity> CAiReconDBImpl::ReconGetJamingBlips(
  Unit* const unit
)
{
  EntitySetTemplate<Entity> out{};
  const SReconKey probe = MakeReconMapKey(unit);
  for (auto [it, end] = mBlipMap.equal_range(probe); it != end; ++it) {
    ReconBlip* const blip = it->second;
    const SPerArmyReconInfo& recon = blip->mReconDat[mArmy->mConstDat.mArmyIndex];
    if ((recon.mReconFlags & static_cast<std::uint32_t>(RECON_KnownFake)) == 0u) {
      out.Add(blip);
    }
  }
  return out;
}

void CAiReconDBImpl::ReconFlushBlipsInRect(
  const moho::Rect2<int>& rect
)
{
  ++gReconMapOutsideErases; // Added in our engine implementation, sim_ReconMergeWalk
  // Orphans: one inside the rect leaves the list first, then goes through
  // `DeleteBlip` -- intel-loss events, record cleared, and `DestroyIfUnused`.
  for (auto it = mTempBlips.begin(); it != mTempBlips.end();) {
    ReconBlip* const blip = *it;
    if (blip && IsInsideRectXZ(rect, blip->GetCurrentPosition())) {
      it = mTempBlips.erase(it);
      DeleteBlip(blip);
    } else {
      ++it;
    }
  }

  // Mapped blips: inside the rect AND still holding a live source unit
  // (`mCreator`) -- no layer test. The entry leaves the map before `DeleteBlip`
  // runs.
  for (auto it = mBlipMap.begin(); it != mBlipMap.end();) {
    const auto node = it++;

    ReconBlip* const blip = node->second;
    if (!blip || !IsInsideRectXZ(rect, blip->GetCurrentPosition()) || blip->GetSourceUnit() == nullptr) {
      continue;
    }

    EraseReconBlipNode(this, node);
    DeleteBlip(blip);
  }

  RebuildBlipListFromMapAndOrphans(this);
}

CAiReconDBImpl* CAiReconDBImpl::Create(
  SimArmy* const army,
  const bool fogOfWar
)
{
  return new CAiReconDBImpl(army, fogOfWar);
}

/**
 * Factored here for clarity.
 */
CIntelGrid* CAiReconDBImpl::MakeGrid(
  STIMap* const map,
  const std::uint32_t gridSize
)
{
  if (!map) {
    return nullptr;
  }

  return new CIntelGrid(map, gridSize);
}

namespace moho
{
  bool SReconKeyLess::operator()(
    const SReconKey& lhs,
    const SReconKey& rhs
  ) noexcept
  {
    return lhs.sourceEntityId < rhs.sourceEntityId;
  }
} // namespace moho

namespace
{
  /**
   * sim_ReconQueryCache: one ReconTick's precomputed main-loop queries.
   */
  struct SReconQueryCache
  {
    static constexpr std::size_t kChunkUnits = 64u;

    struct SEntry
    {
      Unit* mUnit;
      EReconFlags mFlags;
    };

    const CAiReconDBImpl* mDb = nullptr;     // serving for this DB's ReconTick; null when stopped
    const CAiReconDBImpl* mFillDb = nullptr; // the DB the fills query for (only Start writes it)
    std::vector<SEntry> mEntries;
    std::unique_ptr<std::atomic<bool>[]> mChunkDone;
    std::size_t mChunkCapacity = 0;
    std::atomic<bool> mStopFills{false}; // set: chunks not yet begun are skipped
    std::atomic<int> mActiveFills{0};    // chunks being filled right now
    std::uint64_t mStarts = 0;
    std::uint64_t mServed = 0;
    std::uint64_t mQueried = 0;
  } sReconQueryCache;

  /**
   * The units ReconTick's main loop queries, by its own filters.
   */
  [[nodiscard]] bool IsReconTickQueryUnit(
    const CAiReconDBImpl& db,
    const Unit* const unit
  )
  {
    return !unit->DestroyQueued() && unit->BluePrint != nullptr && unit->ArmyRef != db.mArmy &&
      db.mVisibleToReconCategory.ContainsBit(unit->BluePrint->mBlueprintOrdinal);
  }

  /**
   * ReconTick's query of `unit`, the `index`th unit its main loop queries: the cached result when
   * the cache serves this DB, lists that unit there and its chunk is done; else computed here.
   */
  [[nodiscard]] EReconFlags ReconTickQuery(
    const CAiReconDBImpl* const db,
    Unit* const unit,
    const std::size_t index
  )
  {
    SReconQueryCache& cache = sReconQueryCache;
    if (cache.mDb == db) {
      ++cache.mQueried;
      if (
        index < cache.mEntries.size() && cache.mEntries[index].mUnit == unit &&
        cache.mChunkDone[index / SReconQueryCache::kChunkUnits].load(std::memory_order_acquire)
      ) {
        ++cache.mServed;
        return cache.mEntries[index].mFlags;
      }
    }
    return ReconCanDetectEntity(db, unit, unit->GetCurrentPosition(), RECON_AnySense);
  }

  /**
   * After ReconTick's main loop nothing takes a cached query, and what follows (blip creation,
   * the grid advance) writes what fills read: stop the fills and wait for those in progress.
   */
  void EndReconTickQueries(
    const CAiReconDBImpl* const db
  )
  {
    SReconQueryCache& cache = sReconQueryCache;
    if (cache.mDb != db) {
      return;
    }
    RECON_StopQueryCache();
    while (cache.mActiveFills.load() != 0) {
      std::this_thread::yield();
    }
  }
} // namespace

namespace moho
{
  bool sim_ReconQueryCache = true;
  TConVar<bool> gTConVar_sim_ReconQueryCache(
    "sim_ReconQueryCache",
    "With sim_ReconOverlap, the ReconTick army's per-unit detection queries are computed ahead on sim workers (same "
    "recon).",
    &sim_ReconQueryCache
  );
} // namespace moho

#if SCFA_ARCH_64BIT
bool moho::sim_ReconUnitFlatWalk = true;
moho::TConVar<bool> gTConVar_sim_ReconUnitFlatWalk(
  "sim_ReconUnitFlatWalk",
  "64-bit: the recon tick and its query cache walk the units through EntityDB's flat id-ordered list instead of the "
  "all-units tree (same units, same order; same results).",
  &moho::sim_ReconUnitFlatWalk
);
#endif

std::size_t moho::RECON_StartQueryCache(
  const CAiReconDBImpl* const db
)
{
  SReconQueryCache& cache = sReconQueryCache;
  cache.mDb = nullptr;
  cache.mEntries.clear();
  if (
    !sim_ReconQueryCache || db == nullptr || db->mArmy == nullptr || db->mSim == nullptr ||
    db->mSim->mEntityDB == nullptr
  ) {
    return 0u;
  }

#if SCFA_ARCH_64BIT
  const CEntityFlatList* const flat = sim_ReconUnitFlatWalk ? db->mSim->mEntityDB->FlatUnits() : nullptr;
#else
  const CEntityFlatList* const flat = nullptr;
#endif
  if (flat != nullptr) { // sim_ReconUnitFlatWalk: the flat id-ordered list, stopping where the tree walk stops
    flat->Walk([db](Entity* const entity) {
      if (entity == nullptr) {
        return false;
      }
      Unit* const unit = static_cast<Unit*>(entity);
      if (IsReconTickQueryUnit(*db, unit)) {
        sReconQueryCache.mEntries.push_back(SReconQueryCache::SEntry{unit, RECON_None});
      }
      return true;
    });
  } else {
    for (CUnitIterAllArmies iter(db->mSim); iter.mCur != nullptr; iter.Next()) {
      if (IsReconTickQueryUnit(*db, iter.mCur)) {
        cache.mEntries.push_back(SReconQueryCache::SEntry{iter.mCur, RECON_None});
      }
    }
  }
  const std::size_t chunks =
    (cache.mEntries.size() + SReconQueryCache::kChunkUnits - 1u) / SReconQueryCache::kChunkUnits;
  if (chunks == 0u) {
    return 0u;
  }
  if (chunks > cache.mChunkCapacity) {
    cache.mChunkDone = std::make_unique<std::atomic<bool>[]>(chunks);
    cache.mChunkCapacity = chunks;
  }
  for (std::size_t i = 0; i < chunks; ++i) {
    cache.mChunkDone[i].store(false, std::memory_order_relaxed);
  }
  cache.mDb = db;
  cache.mFillDb = db;
  cache.mStopFills.store(false);

  if ((++cache.mStarts % 5000u) == 0u) {
    scfa::Logf(
      "sim_ReconQueryCache: %llu ticks, %llu of %llu queries served",
      static_cast<unsigned long long>(cache.mStarts),
      static_cast<unsigned long long>(cache.mServed),
      static_cast<unsigned long long>(cache.mQueried)
    );
  }
  return chunks;
}

void moho::RECON_FillQueryCache(
  const std::size_t firstChunk,
  const std::size_t lastChunk
)
{
  SReconQueryCache& cache = sReconQueryCache;
  const CAiReconDBImpl* const db = cache.mFillDb;
  for (std::size_t chunk = firstChunk; chunk < lastChunk; ++chunk) {
    // Counted before the stop test, so a stopper that sees no fill in progress sees every later
    // one skip (both sequentially consistent).
    cache.mActiveFills.fetch_add(1);
    if (!cache.mStopFills.load()) {
      const std::size_t begin = chunk * SReconQueryCache::kChunkUnits;
      const std::size_t end = std::min(cache.mEntries.size(), begin + SReconQueryCache::kChunkUnits);
      for (std::size_t i = begin; i < end; ++i) {
        Unit* const unit = cache.mEntries[i].mUnit;
        cache.mEntries[i].mFlags = ReconCanDetectEntity(db, unit, unit->GetCurrentPosition(), RECON_AnySense);
      }
      cache.mChunkDone[chunk].store(true, std::memory_order_release);
    }
    cache.mActiveFills.fetch_sub(1);
  }
}

void moho::RECON_StopQueryCache() noexcept
{
  sReconQueryCache.mDb = nullptr;
  sReconQueryCache.mStopFills.store(true);
}
