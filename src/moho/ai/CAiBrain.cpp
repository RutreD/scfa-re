// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiBrainPrivate.h"
#include "moho/console/CConCommand.h"
#include "moho/sim/FafGameVersion.h"

#include <vector>

namespace moho
{
  class CUnitCommand;
}

namespace
{
  constexpr const char* kAiBrainModulePath = "/lua/aibrain.lua";
  constexpr const char* kAiBrainClassName = "AIBrain";
  constexpr const char* kAiBrainPickBestAttackVectorLoadCallbackError =
    "Couldn't load user-supplied callback of CAiBrain::PickBestAttackVector: %s";
  constexpr const char* kAiBrainPickBestAttackVectorRunCallbackError =
    "Failed to run user-supplied callback of CAiBrain::PickBestAttackVector: %s";
  constexpr std::int32_t kAiDebugGridStep = 32;
  constexpr std::int32_t kAiDebugGridLineDepth = static_cast<std::int32_t>(0xFF7FFF7Fu);
  constexpr std::int32_t kAiDebugAttackLineDepth = static_cast<std::int32_t>(0xFFFFFF00u);
  constexpr std::uint32_t kAiDebugAttackRingDepth = 0xFFFF0000u;
  constexpr std::uint32_t kAiDebugAttackRingPrecision = 6u;
  constexpr float kAiDebugAttackRingRadius = 5.0f;
  [[maybe_unused]] std::int32_t gRecoveredCScrLuaMetatableFactoryCAiBrainIndex = 0;

  /**
   * Records whether one grid cell holds enemy units, advancing the row's next-cell cursor. `row.mOccupancyWords` holds
   * the row's occupancy flags packed one bit per 32-bit word.
   */
  void MarkGridCellEnemyPresence(
    SAttackVectorGridRow& row,
    const bool hasEnemyUnits
  )
  {
    const auto cellIndex = static_cast<std::uint32_t>(row.mNextColumn);
    const std::uint32_t wordIndex = cellIndex >> 5;
    if (wordIndex >= row.mOccupancyWords.size()) {
      row.mOccupancyWords.push_back(0);
    }

    if (hasEnemyUnits) {
      row.mOccupancyWords[wordIndex] |= (1 << (cellIndex & 0x1Fu));
    }

    ++row.mNextColumn;
  }

  /**
   * Reports whether grid cell `column` was previously marked as holding enemy units. A column the row never grew to
   * (past its last written word) reads as empty.
   */
  [[nodiscard]] bool GridCellHasEnemyPresence(
    const SAttackVectorGridRow& row,
    const std::int32_t column
  )
  {
    if (column < 0) {
      return false;
    }

    const auto wordIndex = static_cast<std::uint32_t>(column) >> 5;
    if (wordIndex >= row.mOccupancyWords.size()) {
      return false;
    }

    return (row.mOccupancyWords[wordIndex] & (1 << (column & 0x1F))) != 0;
  }

  /**
   * Whether `unit` exists and has a builder subsystem.
   */
  [[nodiscard]] bool UnitHasBuilderSubsystem(
    const Unit* const unit
  ) noexcept
  {
    return unit != nullptr && unit->AiBuilder != nullptr;
  }

  /**
   * Verifies `builder` owns a builder subsystem and `blueprint` is non-null, builds a single-element selected-unit set
   * from `builder`.
   */
  [[nodiscard]] bool IssueBuildFactoryCommands(
    Unit* const builder,
    const int count,
    RUnitBlueprint* const blueprint,
    CAiBrain* const brain
  )
  {
    if (!UnitHasBuilderSubsystem(builder) || blueprint == nullptr) {
      return false;
    }
    if (count > kMaxBuildOrdersPerCall) {
      scfa::Warnf("BuildUnit: %d is too many to build", count);
      return false;
    }

    EntitySetTemplate<Unit> selectedUnits{};
    (void)selectedUnits.Add(builder);

    for (int issueIndex = 0; issueIndex < count; ++issueIndex) {
      SSTICommandIssueData issueData(EUnitCommandType::UNITCOMMAND_BuildFactory);
      issueData.mBlueprint = blueprint;
      (void)IssueCommandToSelectedUnits(brain->mSim, selectedUnits, issueData, false);
    }

    return true;
  }

  void SubtractCategoryWordRange(
    EntityCategorySet& lhs,
    const EntityCategorySet& rhs
  )
  {
    const std::size_t lhsCount = lhs.WordCount();
    const std::size_t rhsCount = rhs.WordCount();
    if (lhsCount == 0 || rhsCount == 0) {
      return;
    }

    const std::uint32_t lhsBeginWord = lhs.mBits.mFirstWordIndex;
    const std::uint32_t rhsBeginWord = rhs.mBits.mFirstWordIndex;
    const std::uint32_t lhsEndWord = lhsBeginWord + static_cast<std::uint32_t>(lhsCount);
    const std::uint32_t rhsEndWord = rhsBeginWord + static_cast<std::uint32_t>(rhsCount);

    const std::uint32_t overlapBegin = lhsBeginWord < rhsBeginWord ? rhsBeginWord : lhsBeginWord;
    const std::uint32_t overlapEnd = lhsEndWord < rhsEndWord ? lhsEndWord : rhsEndWord;
    if (overlapBegin >= overlapEnd) {
      return;
    }

    std::uint32_t* const lhsWords = lhs.WordData();
    const std::uint32_t* const rhsWords = rhs.WordData();
    for (std::uint32_t absoluteWord = overlapBegin; absoluteWord < overlapEnd; ++absoluteWord) {
      const std::size_t lhsIndex = static_cast<std::size_t>(absoluteWord - lhsBeginWord);
      const std::size_t rhsIndex = static_cast<std::size_t>(absoluteWord - rhsBeginWord);
      lhsWords[lhsIndex] &= ~rhsWords[rhsIndex];
    }
  }
} // namespace

namespace moho
{
  /**
   * Samples the map height field at an 8x8 grid step and returns the ratio
   * of sampled cells where water elevation is above sampled terrain elevation.
   */
  float CalculateMapWaterRatio(
    const moho::STIMap& map
  )
  {
    const moho::CHeightField* const heightField = map.mHeightField.get();
    const int mapWidth = heightField->width;
    const int mapHeight = heightField->height;

    int widthBucketCount = static_cast<int>((static_cast<std::uint32_t>(mapWidth - 1) >> 3) - 1u);
    int heightBucketCount = static_cast<int>((static_cast<std::uint32_t>(mapHeight - 1) >> 3) - 1u);

    constexpr float kHeightToWorldScale = 0.0078125f;
    constexpr float kSampleUnit = 1.0f;

    auto ClampX = [mapWidth](const int x) noexcept -> int {
      int clamped = (x < (mapWidth - 1)) ? x : (mapWidth - 1);
      if (clamped < 0) {
        clamped = 0;
      }
      return clamped;
    };

    auto ClampZ = [mapHeight](const int z) noexcept -> int {
      int clamped = (z < (mapHeight - 1)) ? z : (mapHeight - 1);
      if (clamped < 0) {
        clamped = 0;
      }
      return clamped;
    };

    auto SampleElevation = [&](const int x, const int z) noexcept -> float {
      const int sx = ClampX(x);
      const int sz = ClampZ(z);
      const std::uint16_t heightValue = heightField->data[sx + (sz * mapWidth)];
      return static_cast<float>(heightValue) * kHeightToWorldScale;
    };

    // Added in our engine implementation (water bodies): each sample under its
    // own water level.
    auto UnderWater = [&](const int x, const int z) noexcept -> bool {
      return map.GetWaterElevationAtVertex(ClampX(x), ClampZ(z)) > SampleElevation(x, z);
    };

    float underwaterSampleCount = 0.0f;
    float totalSampleCount = 0.0f;

    if (widthBucketCount > 1) {
      int sampleX = 8;
      int xLoopCount = widthBucketCount - 1;
      while (xLoopCount != 0) {
        int zBlockBase = 1;
        if ((heightBucketCount - 1) >= 4) {
          int zBlockLoopCount = static_cast<int>((static_cast<std::uint32_t>(heightBucketCount - 5) >> 2) + 1u);
          zBlockBase = (zBlockLoopCount * 4) + 1;

          int sampleZ = 24;
          while (zBlockLoopCount != 0) {
            if (UnderWater(sampleX, sampleZ - 16)) {
              underwaterSampleCount += kSampleUnit;
            }
            totalSampleCount += kSampleUnit;

            if (UnderWater(sampleX, sampleZ - 8)) {
              underwaterSampleCount += kSampleUnit;
            }
            totalSampleCount += kSampleUnit;

            if (UnderWater(sampleX, sampleZ)) {
              underwaterSampleCount += kSampleUnit;
            }
            totalSampleCount += kSampleUnit;

            if (UnderWater(sampleX, sampleZ + 8)) {
              underwaterSampleCount += kSampleUnit;
            }
            totalSampleCount += kSampleUnit;

            sampleZ += 32;
            --zBlockLoopCount;
          }
        }

        if (zBlockBase < heightBucketCount) {
          int sampleZ = zBlockBase * 8;
          int zTailCount = heightBucketCount - zBlockBase;
          while (zTailCount != 0) {
            if (UnderWater(sampleX, sampleZ)) {
              underwaterSampleCount += kSampleUnit;
            }
            totalSampleCount += kSampleUnit;
            sampleZ += 8;
            --zTailCount;
          }
        }

        sampleX += 8;
        --xLoopCount;
      }
    }

    return underwaterSampleCount / totalSampleCount;
  }
} // namespace moho

namespace
{
  /**
   * Returns one cached `CAiBrain` metatable object from
   * `CScrLuaMetatableFactory<CAiBrain>`.
   */
  [[nodiscard]] LuaPlus::LuaObject CreateCAiBrainLuaObject(
    LuaPlus::LuaState* const state
  )
  {
    return CScrLuaMetatableFactory<CAiBrain>::Instance().Get(state);
  }

  /**
   * Imports `/lua/aibrain.lua` and returns the `AIBrain` class table when present; otherwise logs one warning and falls
   * back to the native `CAiBrain` metatable factory object.
   */
  [[nodiscard]] LuaPlus::LuaObject LoadAiBrainFactoryObject(
    LuaPlus::LuaState* const state
  )
  {
    LuaPlus::LuaObject moduleObj = SCR_ImportLuaModule(state, kAiBrainModulePath);
    if (moduleObj) {
      LuaPlus::LuaObject classObj = moduleObj.GetByName(kAiBrainClassName);
      if (!classObj.IsNil()) {
        return classObj;
      }
    }

    scfa::Logf("AIBrain not found, falling back to CAiBrain");
    return CreateCAiBrainLuaObject(state);
  }

  /**
   * Drops one reservation out of both owner weak-link chains and then erases it from the map, returning a cursor on the
   * following element.
   */
  SBuildStructurePositionMap::iterator EraseBuildReservation(
    SBuildStructurePositionMap& map,
    const SBuildStructurePositionMap::iterator position
  ) noexcept
  {
    UnlinkBuildReservation(position->second);
    return map.erase(position);
  }

  /**
   * Empties one build-structure reservation map. Reached from
   * `CAiBrain::~CAiBrain` below.
   */
  void DestroyBuildStructureMap(
    SBuildStructurePositionMap& map
  ) noexcept
  {
    for (auto& entry : map) {
      UnlinkBuildReservation(entry.second);
    }
    map.erase(map.begin(), map.end());
  }

  [[nodiscard]] scfa::RType* CachedAttackVectorType()
  {
    static scfa::RType* type = nullptr;
    if (!type) {
      type = scfa::REF_FindFirstTypeNamed(
        {"std::vector<Moho::SPointVector>",
         "std::vector<Moho::SPointVector >",
         "vector<Moho::SPointVector>",
         "vector<SPointVector>"}
      );
    }
    return type;
  }

  [[nodiscard]] scfa::RType* CachedBuildReserveMapType()
  {
    static scfa::RType* type = nullptr;
    if (!type) {
      type = scfa::LookupRType(typeid(BuildReserveMapStorage));
      if (!type) {
        type = preregister_BuildReserveMapTypeInfo();
      }
      if (!type) {
        type = scfa::REF_FindFirstTypeNamed(
          {"std::map<Wm3::IVector2<int>,Moho::SBuildReserveInfo>",
           "std::map<Wm3::IVector2<int>, Moho::SBuildReserveInfo>",
           "map<Wm3::IVector2<int>,Moho::SBuildReserveInfo>"}
        );
      }
    }
    return type;
  }

  [[nodiscard]] scfa::RType* CachedSimType()
  {
    static scfa::RType* type = nullptr;
    if (!type) {
      type = scfa::LookupRType(typeid(Sim));
      if (!type) {
        type = scfa::REF_FindFirstTypeNamed({"Moho::Sim", "Sim"});
      }
    }
    return type;
  }

  [[nodiscard]] scfa::RType* CachedTaskStageType()
  {
    static scfa::RType* type = nullptr;
    if (!type) {
      type = scfa::LookupRType(typeid(CTaskStage));
      if (!type) {
        type = scfa::REF_FindFirstTypeNamed({"Moho::CTaskStage", "CTaskStage"});
      }
    }
    return type;
  }

  template <class TObject>
  [[nodiscard]] scfa::RRef MakePointerRef(
    TObject* const object,
    scfa::RType* const type
  )
  {
    scfa::RRef out{};
    out.mObj = object;
    out.mType = (object != nullptr) ? type : nullptr;
    return out;
  }

  void ReplaceOwnedTaskStage(
    CTaskStage*& field,
    CTaskStage* const replacement
  )
  {
    CTaskStage* const previous = field;
    field = replacement;
    delete previous;
  }

  struct CAiBrainStartupBootstrap
  {
    CAiBrainStartupBootstrap()
    {
      (void)moho::register_CScrLuaMetatableFactory_CAiBrain_Index();
    }
  };

  [[maybe_unused]] CAiBrainStartupBootstrap gCAiBrainStartupBootstrap;
} // namespace

namespace moho
{
  /**
   * Initializes `outTable` as a Lua array sized to `entities` and fills slots
   * `1..N` with each entity's script object lane in storage order.
   */
  LuaPlus::LuaObject* FillLuaTableWithEntities(
    const EntitySetTemplate<Unit>& entities,
    LuaPlus::LuaObject* const outTable,
    LuaPlus::LuaState* const state
  )
  {
    outTable->AssignNewTable(state, static_cast<std::int32_t>(entities.mVec.Size()), 0);

    std::int32_t tableIndex = 1;
    for (Entity* const* entitySlot = entities.mVec.begin(); entitySlot != entities.mVec.end(); ++entitySlot) {
      outTable->Insert(tableIndex, (*entitySlot)->mLuaObj);
      ++tableIndex;
    }

    return outTable;
  }

  namespace
  {
    /**
     * Added in our engine implementation: a brain's search around a point goes through the list of units, category
     * first, when its circle spans much of the map (LOUD's AI asks with a radius of 999999).
     */
    bool sim_AroundPointUnitList = true;
    TConVar<bool> gTConVar_sim_AroundPointUnitList(
      "sim_AroundPointUnitList",
      "An AI's search for units around a point walks the unit list instead of the grid when few units on it can match "
      "(same units, same order).",
      &sim_AroundPointUnitList
    );
    bool sim_AroundPointUnitListCheck = false;
    TConVar<bool> gTConVar_sim_AroundPointUnitListCheck(
      "sim_AroundPointUnitListCheck",
      "With sim_AroundPointUnitList, also search the grid and log an AROUNDPOINT mismatch when the units differ (slow; "
      "for tests).",
      &sim_AroundPointUnitListCheck
    );

    /**
     * One brain's search: the tests a unit must pass besides its place.
     */
    struct SAroundPointSearch
    {
      CAiBrain* mBrain;
      const EntityCategorySet* mCategory;
      moho::math::Vector3f mCenter;
      float mRadius;
      EAlliance mAlliance;

      /**
       * Measured: passing a unit of another category on the list takes about 16 cycles, a cell with units in the grid
       * 130 to 500, a unit that can match 500 to 800.
       */
      static constexpr std::size_t kUnitsPerCell = 8u;
      static constexpr std::size_t kCellsPerCandidate = 4u;
      /**
       * Most searches are smaller than this, and the grid is as fast there.
       */
      static constexpr float kSmallestListRadius = 100.0f;
      static constexpr std::size_t kSmallestMapPart = 16u;

      [[nodiscard]] bool AnyAlliance() const noexcept
      {
        return static_cast<int>(mAlliance) == kAiBrainAllianceAnySentinel;
      }

      /**
       * The unit when it is alive, of a wanted army and known to the brain's army; null otherwise.
       */
      [[nodiscard]] Unit* Take(
        Entity* const entity
      ) const
      {
        if (entity == nullptr || entity->mVarDat.mIsDead != 0u || entity->DestroyQueuedFlag != 0u) {
          return nullptr;
        }
        const CArmyImpl* const army = entity->ArmyRef;
        if (!AnyAlliance() && mBrain->mArmy->GetAllianceWith(static_cast<const IArmy*>(army)) != mAlliance) {
          return nullptr;
        }
        Unit* const unit = entity->IsUnit();
        if (unit == nullptr || (mBrain->mArmy != army && mBrain->mArmy->GetReconDB()->ReconGetBlip(unit) == nullptr)) {
          return nullptr;
        }
        return unit;
      }

      /**
       * The armies whose units may be wanted, a bit each. An army past the first 63 always may.
       */
      [[nodiscard]] std::uint64_t WantedArmies() const
      {
        std::uint64_t wanted = ~0ull;
        if (!AnyAlliance()) {
          const auto& armies = mBrain->mSim->mArmiesList;
          for (std::size_t index = 0; index < armies.size() && index < 63u; ++index) {
            if (mBrain->mArmy->GetAllianceWith(static_cast<const IArmy*>(armies[index])) != mAlliance) {
              wanted &= ~(1ull << index);
            }
          }
        }
        return wanted;
      }

      /**
       * The grid's units, in no particular order.
       */
      template <class TTake>
      void ThroughGrid(
        TTake&& take
      ) const
      {
#if SCFA_ARCH_64BIT
        const EntityOccupationManager& grid = mBrain->mSim->mOGrid->mEntityOccupationManager;
        if (mCategory != nullptr && grid.mUnitCells.IsOn()) { // sim_GridUnitCells: reads only the units that can match
          if (sim_GridUnitCellsCheck) {
            CheckUnitCells();
          }
          ThroughUnitCells(take);
          return;
        }
#endif
        ThroughGather(take);
      }

#if SCFA_ARCH_64BIT // sim_GridUnitCells
      template <class TTake>
      void ThroughUnitCells(
        TTake&& take
      ) const
      {
        const EntityOccupationManager& grid = mBrain->mSim->mOGrid->mEntityOccupationManager;
        const float radiusSquared = mRadius * mRadius;
        const auto test = [&](const CUnitCells::SUnit& found, const CUnitCells::SPlace& place) {
          if (found.mKind != CUnitCells::kKindUnknown && !mCategory->mBits.Contains(found.mKind)) {
            return;
          }
          Entity* const entity = CollisionShape<Entity>::OwnerOf(place.mShape);
          const float deltaX = entity->mVarDat.mCurTransform.pos_.x - mCenter.x;
          const float deltaZ = entity->mVarDat.mCurTransform.pos_.z - mCenter.z;
          if (
            !(radiusSquared > (deltaX * deltaX) + (deltaZ * deltaZ)) ||
            !EntityCategory::HasBlueprint(entity->BluePrint, mCategory)
          ) {
            return;
          }
          if (Unit* const unit = Take(entity); unit != nullptr) {
            take(unit);
          }
        };
        (void)grid.ForEachUnitInRect(COGRID_AroundPointRect(mCenter, mRadius), ~WantedArmies(), test);
      }

      /**
       * sim_GridUnitCellsCheck: the units against the gather of all armies and blueprints, where each unit itself says
       * whether it is wanted.
       */
      void CheckUnitCells() const
      {
        std::vector<const Unit*> kept;
        std::vector<const Unit*> gathered;
        ThroughUnitCells([&kept](const Unit* const unit) {
          kept.push_back(unit);
        });
        ThroughGather([&gathered](const Unit* const unit) {
          gathered.push_back(unit);
        });
        EntityOccupationManager::NoteUnitCells(
          kept == gathered, "a brain's units around a point", COGRID_AroundPointRect(mCenter, mRadius)
        );
      }
#endif

      template <class TTake>
      void ThroughGather(
        TTake&& take
      ) const
      {
        scfa::core::FastVectorN<CollisionResult, 10> gatheredEntities{};
        EntitiesAroundPoint(gatheredEntities, mRadius, *mBrain->mSim->mOGrid, ENTITYTYPE_Unit, mCenter);
        for (const CollisionResult& hit : gatheredEntities) {
          // The category is one bit; the army's knowledge of the unit is a lookup.
          if (hit.sourceEntity != nullptr && EntityCategory::HasBlueprint(hit.sourceEntity->BluePrint, mCategory)) {
            if (Unit* const unit = Take(hit.sourceEntity); unit != nullptr) {
              take(unit);
            }
          }
        }
      }

      /**
       * The same units through the list of all units, by id. False, and nothing taken, when the grid is the way: on
       * x86 always (COGRID_AroundPointCells).
       */
      template <class TTake>
      [[nodiscard]] bool ThroughUnitList(
        TTake&& take
      ) const
      {
        if (!(mRadius >= kSmallestListRadius)) {
          return false;
        }
        const CEntityFlatList* const units = mBrain->mSim->mEntityDB->FlatUnits();
        const EntityOccupationManager& grid = mBrain->mSim->mOGrid->mEntityOccupationManager;
        SAroundPointCells cells{};
        if (units == nullptr || mCategory == nullptr || !COGRID_AroundPointCells(grid, mCenter, mRadius, cells)) {
          return false;
        }
        // Without a look at the grid's memory: a small part of the map seldom has the cells with units asked for below.
        const std::size_t cellCount = static_cast<std::size_t>(cells.mCountX) * static_cast<std::size_t>(cells.mCountZ);
        const std::size_t mapCells = static_cast<std::size_t>(grid.mWidth) * static_cast<std::size_t>(grid.mHeight);
        if (cellCount < units->Size() || cellCount * kSmallestMapPart < mapCells) {
          return false;
        }

        // The grid looks at every cell with units, the list passes every unit.
        const std::size_t cellsWithUnits = cells.CountWithUnits(units->Size());
        if (cellsWithUnits * kUnitsPerCell < units->Size()) {
          return false;
        }

        // A unit's id holds its army's index: the units of armies nobody asked for are left out unread.
        const std::uint64_t wantedArmies = WantedArmies();

        // Many units that can match: the grid is the way, and the walk ends early.
        const std::size_t mostCandidates = cellsWithUnits / kCellsPerCandidate;
        scfa::core::FastVectorN<Entity*, 256> candidates{};
        units->WalkBlueprints(mCategory->mBits, [&](const std::uint32_t id, Entity* const entity) {
          const std::uint32_t army = ExtractEntityIdSourceIndex(id);
          if (army >= 64u || ((wantedArmies >> army) & 1u) != 0u) {
            candidates.push_back(entity);
          }
          return candidates.size() <= mostCandidates;
        });
        if (candidates.size() > mostCandidates) {
          return false;
        }

        const float radiusSquared = mRadius * mRadius;
        for (Entity* const entity : candidates) {
          const float deltaX = entity->mVarDat.mCurTransform.pos_.x - mCenter.x;
          const float deltaZ = entity->mVarDat.mCurTransform.pos_.z - mCenter.z;
          if (!(radiusSquared > (deltaX * deltaX) + (deltaZ * deltaZ)) || !cells.HoldUnit(*entity)) {
            continue;
          }
          if (Unit* const unit = Take(entity); unit != nullptr) {
            take(unit);
          }
        }
        return true;
      }

      /**
       * sim_AroundPointUnitListCheck: logs a difference between the two ways, and how many searches were compared.
       */
      void NoteCheck(
        const EntitySetTemplate<Unit>& listed,
        const std::size_t listedCount,
        const EntitySetTemplate<Unit>& gridded,
        const std::size_t griddedCount
      ) const
      {
        static std::uint32_t searches = 0u;
        static std::uint32_t wholeMap = 0u;
        const auto& map = mBrain->mSim->mMapData->mHeightField;
        if (mRadius >= static_cast<float>(std::max(map->width, map->height) - 1)) {
          ++wholeMap;
        }
        if ((++searches & 1023u) == 1u) {
          scfa::Logf("AROUNDPOINT checked %u searches, %u with a radius of the whole map", searches, wholeMap);
        }
        if (
          listedCount != griddedCount ||
          !std::equal(listed.mVec.begin(), listed.mVec.end(), gridded.mVec.begin(), gridded.mVec.end())
        ) {
          scfa::Logf(
            "AROUNDPOINT mismatch: tick %u army %d radius %g: %zu units on the list, %zu in the grid",
            mBrain->mSim->mCurTick,
            mBrain->mArmy->mConstDat.mArmyIndex,
            mRadius,
            listedCount,
            griddedCount
          );
        }
      }

      template <class TTake>
      void Run(
        TTake&& take
      ) const
      {
        if (!sim_AroundPointUnitList || !ThroughUnitList(take)) {
          ThroughGrid(take);
        } else if (sim_AroundPointUnitListCheck) {
          EntitySetTemplate<Unit> listed;
          EntitySetTemplate<Unit> gridded;
          std::size_t listedCount = 0u; // what the counting search counts: a unit met twice would count twice
          std::size_t griddedCount = 0u;
          (void)ThroughUnitList([&](Unit* const unit) {
            (void)listed.Add(unit);
            ++listedCount;
          });
          ThroughGrid([&](Unit* const unit) {
            (void)gridded.Add(unit);
            ++griddedCount;
          });
          NoteCheck(listed, listedCount, gridded, griddedCount);
        }
      }
    };
  } // namespace

  /**
   * Resets one output unit-set lane, gathers nearby unit entities around `position` within `dist`, filters by
   * liveness/destroy-queue/alliance/recon visibility/category membership, and appends matching units.
   */
  EntitySetTemplate<Unit>* CollectUnitsAroundPointFiltered(
    CAiBrain* const brain,
    EntitySetTemplate<Unit>* const outUnits,
    const EntityCategorySet* const categorySet,
    const moho::math::Vector3f& position,
    const float dist,
    const EAlliance alliance
  )
  {
    outUnits->ListResetLinks();
    outUnits->mVec.ResetStorageToInline();

    SAroundPointSearch{brain, categorySet, position, dist, alliance}.Run([outUnits](Unit* const unit) {
      (void)outUnits->Add(unit);
    });

    return outUnits;
  }

  /**
   * Counting twin of `CollectUnitsAroundPointFiltered`: gathers unit entities within `dist` of `position` and returns
   * how many pass the liveness / destroy-queue / alliance / recon-visibility / category filters.
   */
  int CountUnitsAroundPointFiltered(
    CAiBrain* const brain,
    const EntityCategorySet* const categorySet,
    const moho::math::Vector3f& position,
    const float dist,
    const EAlliance alliance
  )
  {
    int matchCount = 0;

    SAroundPointSearch{brain, categorySet, position, dist, alliance}.Run([&matchCount](Unit*) {
      ++matchCount;
    });

    return matchCount;
  }
  namespace
  {
    /**
     * Footprint-size multiplier that scales a candidate's footprint extent into
     * the LeastDefended threat-scan radius.
     */
    constexpr float kLeastDefendedFootprintRadiusScale = 10.0f;

    /**
     * Nearby-unit scan radius used by the HighestValue / count comparison lanes
     * of `PickBestAttackVector`.
     */
    constexpr float kLeastDefendedScanRadius = 32.0f;

    /**
     * Initial "no candidate scored yet" sentinel for the running best score in
     * both candidate-ranking functions.
     */
    constexpr float kNoBestScoreSentinel = -1.0f;

    /**
     * Sum of a unit's build-cost mass and energy (blueprint `Economy`
     * `BuildCostMass + BuildCostEnergy`).
     */
    [[nodiscard]] float UnitBuildValue(
      const RUnitBlueprint* const blueprint
    ) noexcept
    {
      if (blueprint == nullptr) {
        return 0.0f;
      }
      return blueprint->Economy.BuildCostMass + blueprint->Economy.BuildCostEnergy;
    }

    /**
     * Squared XYZ distance between two positions, summed z-first as
     * `(dz*dz + dy*dy) + dx*dx` -- the order of the Closest/Furthest lanes.
     */
    [[nodiscard]] float DistanceSquared(
      const moho::math::Vector3f& a,
      const moho::math::Vector3f& b
    ) noexcept
    {
      const float dx = a.x - b.x;
      const float dy = a.y - b.y;
      const float dz = a.z - b.z;
      return ((dz * dz) + (dy * dy)) + (dx * dx);
    }

    /**
     * Squared XYZ distance summed x-first as `(dx*dx + dy*dy) + dz*dz` -- the
     * order of the HighestValue tie-break.
     */
    [[nodiscard]] float DistanceSquaredXFirst(
      const moho::math::Vector3f& a,
      const moho::math::Vector3f& b
    ) noexcept
    {
      const float dx = a.x - b.x;
      const float dy = a.y - b.y;
      const float dz = a.z - b.z;
      return ((dx * dx) + (dy * dy)) + (dz * dz);
    }
  } // namespace

  /**
   * Gathers candidate entities and returns the single best-scored one relative to `referencePosition`, ranked by
   * `compareType`.
   */
  Entity* CollectAttackCandidateEntities(
    CAiBrain* const brain,
    const ECompareType compareType,
    const EAlliance alliance,
    const EntityCategorySet* const category,
    const moho::math::Vector3f& referencePosition
  )
  {
    // The one candidate set this function scores.
    EntitySetTemplate<Unit> allyCandidates{};

    if (alliance == ALLIANCE_Ally) {
      EntitySetTemplate<Unit> armyUnits{};
      brain->mArmy->GetUnits(&armyUnits, const_cast<EntityCategorySet*>(category));
      allyCandidates.mVec.AddAll(&armyUnits.mVec);
    }

    // Live recon-blip creators are `Add`ed (id-sorted, de-duplicated) into the
    // SAME set that is scored below.
    CAiReconDBImpl* const reconDb = brain->mArmy->GetReconDB();
    for (ReconBlip* const blip : reconDb->ReconGetBlips()) {
      Unit* const creator = blip ? blip->GetCreator() : nullptr;
      if (creator != nullptr && !creator->IsDead()) {
        (void)allyCandidates.Add(creator);
      }
    }

    Entity* bestCandidate = nullptr;
    float bestScore = kNoBestScoreSentinel;

    for (Entity* const candidate : allyCandidates.mVec) {
      if (candidate == nullptr) {
        continue;
      }

      const IArmy* const candidateArmy =
        (candidate->ArmyRef != nullptr) ? static_cast<const IArmy*>(candidate->ArmyRef) : nullptr;
      if (brain->mArmy->GetAllianceWith(candidateArmy) != alliance) {
        continue;
      }

      Unit* const candidateUnit = candidate->IsUnit();
      const RUnitBlueprint* const candidateBlueprint =
        (candidateUnit != nullptr) ? candidateUnit->GetBlueprint() : nullptr;

      if (EntityCategory::HasBlueprint(candidate->BluePrint, category)) {
        continue;
      }

      switch (compareType) {
      case COMPARE_Closest: {
        const float score = DistanceSquared(candidate->GetCurrentPosition(), referencePosition);
        if (score < bestScore || bestScore < 0.0f) {
          bestCandidate = candidate;
          bestScore = score;
        }
        break;
      }
      case COMPARE_Furthest: {
        const float score = DistanceSquared(candidate->GetCurrentPosition(), referencePosition);
        if (score > bestScore || bestScore < 0.0f) {
          bestCandidate = candidate;
          bestScore = score;
        }
        break;
      }
      case COMPARE_HighestValue: {
        const float score = UnitBuildValue(candidateBlueprint);
        if (score > bestScore || bestScore < 0.0f) {
          bestCandidate = candidate;
          bestScore = score;
        }
        break;
      }
      case COMPARE_LeastDefended: {
        float nearbyDefenseValue = 0.0f;

        const SFootprint& footprint = candidate->GetFootprint();
        const std::uint8_t footprintExtent = std::max(footprint.mSizeX, footprint.mSizeZ);
        const float scanRadius = static_cast<float>(footprintExtent) * kLeastDefendedFootprintRadiusScale;
        const moho::math::Vector3f& candidatePos = candidate->GetCurrentPosition();

        CAiBrain* const candidateBrain = (candidate->ArmyRef != nullptr) ? candidate->ArmyRef->GetArmyBrain() : nullptr;

        EntitySetTemplate<Unit> nearbyDefenders{};
        CollectUnitsAroundPointFiltered(
          candidateBrain, &nearbyDefenders, category, candidatePos, scanRadius, ALLIANCE_Ally
        );

        for (Entity* const defenderEntity : nearbyDefenders.mVec) {
          Unit* const defenderUnit = defenderEntity ? defenderEntity->IsUnit() : nullptr;
          const RUnitBlueprint* const defenderBlueprint =
            (defenderUnit != nullptr) ? defenderUnit->GetBlueprint() : nullptr;
          if (defenderBlueprint != nullptr && !defenderBlueprint->Weapons.WeaponBlueprints.empty()) {
            nearbyDefenseValue += UnitBuildValue(defenderBlueprint);
          }
        }

        if (bestScore > nearbyDefenseValue || bestScore < 0.0f) {
          bestCandidate = candidate;
          bestScore = nearbyDefenseValue;
        }
        break;
      }
      default:
        break;
      }
    }

    return bestCandidate;
  }

  /**
   * See the header declaration. Scores this brain's debug attack vectors and
   * writes the winning vector's origin/direction into `outResult`.
   */
  SPointVector* CAiBrain::PickBestAttackVector(
    SPointVector* const outResult,
    CPlatoon* const platoon,
    const ESquadClass squadClass,
    const EAlliance alliance,
    const ECompareType compareType,
    const EntityCategorySet* const category,
    const char* const scoreScript,
    const char* const scoreFunc
  )
  {
    // Winning attack vector kept as an SPointVector (point=origin, vector=direction).
    const moho::math::Vector3f zeroVector = moho::math::Vector3f::Zero();
    SPointVector bestVector{zeroVector, zeroVector};
    float bestScore = kNoBestScoreSentinel;

    // Locate the squad of the requested class by linear scan over the platoon's
    // squad list.
    CSquad* matchingSquad = nullptr;
    for (CSquad* const squad : platoon->mSquadList) {
      if (squad != nullptr && squad->mSquadClass == squadClass) {
        matchingSquad = squad;
        break;
      }
    }

    // Early-out guards -> zero result: no current enemy, no matching squad, or
    // an empty squad unit set.
    if (
      mCurrentEnemy == nullptr || matchingSquad == nullptr ||
      matchingSquad->mUnits.mVec.begin() == matchingSquad->mUnits.mVec.end()
    ) {
      outResult->point = bestVector.point;
      outResult->vector = bestVector.vector;
      return outResult;
    }

    // Optional user-supplied Lua scorer. Loading and running it are each
    // guarded (two runtime_error try blocks); a failure is
    // logged and the vectors are scored as if the scorer had approved them.
    LuaPlus::LuaObject scorerFunctionObject;
    if (scoreFunc != nullptr) {
      try {
        LuaPlus::LuaState* const luaState = mSim->GetLuaState();
        LuaPlus::LuaObject scoreModule = SCR_Import(luaState, scoreScript);
        scorerFunctionObject = scoreModule[scoreFunc];
      } catch (const fa::runtime_error& error) {
        scfa::Warnf(kAiBrainPickBestAttackVectorLoadCallbackError, error.what());
      }
    }

    moho::math::Vector3f squadCenter{};
    (void)matchingSquad->GetCenter(&squadCenter);

    // Iterate this brain's attack vectors (origin + direction).
    for (const SPointVector& attackVector : mAttackVectors) {
      const moho::math::Vector3f candidatePoint{
        attackVector.point.x + attackVector.vector.x,
        attackVector.point.y + attackVector.vector.y,
        attackVector.point.z + attackVector.vector.z
      };

      if (!matchingSquad->FitsAt(candidatePoint)) {
        continue;
      }

      // When a scorer is supplied, gate on scorer(centerX, centerZ, candidateX, candidateZ).
      if (scoreFunc != nullptr) {
        try {
          LuaPlus::LuaFunction scorer(scorerFunctionObject);
          const bool approved = scorer.Call_Num4_bool(squadCenter.x, squadCenter.z, candidatePoint.x, candidatePoint.z);
          if (!approved) {
            continue;
          }
        } catch (const fa::runtime_error& error) {
          scfa::Warnf(kAiBrainPickBestAttackVectorRunCallbackError, error.what());
        }
      }

      switch (compareType) {
      case COMPARE_Closest: {
        float score;
        if (category->Empty()) {
          score = DistanceSquared(candidatePoint, squadCenter);
        } else {
          Entity* const bestEntity =
            CollectAttackCandidateEntities(this, COMPARE_Closest, alliance, category, squadCenter);
          score =
            (bestEntity != nullptr) ? DistanceSquared(candidatePoint, bestEntity->GetCurrentPosition()) : scfa::pInf;
        }
        if (bestScore > score || bestScore < 0.0f) {
          // `SPointVector::operator=` (the compiler-generated copy).
          bestVector = attackVector;
          bestScore = score;
        }
        break;
      }
      case COMPARE_Furthest: {
        float score;
        if (category->Empty()) {
          score = DistanceSquared(candidatePoint, squadCenter);
        } else {
          Entity* const bestEntity =
            CollectAttackCandidateEntities(this, COMPARE_Furthest, alliance, category, squadCenter);
          score =
            (bestEntity != nullptr) ? DistanceSquared(candidatePoint, bestEntity->GetCurrentPosition()) : scfa::pInf;
        }
        if (score > bestScore || bestScore < 0.0f) {
          // `SPointVector::operator=` (the compiler-generated copy).
          bestVector = attackVector;
          bestScore = score;
        }
        break;
      }
      case COMPARE_HighestValue: {
        // Gather around the CANDIDATE point with radius 32.0, not around the
        // squad centre.
        EntitySetTemplate<Unit> nearbyUnits{};
        CollectUnitsAroundPointFiltered(
          this, &nearbyUnits, category, candidatePoint, kLeastDefendedScanRadius, alliance
        );

        float score = 0.0f;
        for (Entity* const nearbyEntity : nearbyUnits.mVec) {
          Unit* const nearbyUnit = nearbyEntity ? nearbyEntity->IsUnit() : nullptr;
          score += UnitBuildValue(nearbyUnit != nullptr ? nearbyUnit->GetBlueprint() : nullptr);
        }

        // Enter when `score >= best` (ordered) or `best < 0`; then keep unless
        // `score == best`, in which case the tie-break prefers the candidate
        // point closer to the squad centre than the kept vector's origin.
        bool keep = false;
        if (score >= bestScore || bestScore < 0.0f) {
          if (score != bestScore) {
            keep = true;
          } else {
            const float keptOriginDist = DistanceSquaredXFirst(bestVector.point, squadCenter);
            const float candidateDist = DistanceSquaredXFirst(candidatePoint, squadCenter);
            keep = keptOriginDist > candidateDist;
          }
        }
        if (keep) {
          // `SPointVector::operator=` (the compiler-generated copy).
          bestVector = attackVector;
          bestScore = score;
        }
        break;
      }
      case COMPARE_LeastDefended: {
        // Gather around the CANDIDATE point, radius 32.0.
        EntitySetTemplate<Unit> nearbyUnits{};
        CollectUnitsAroundPointFiltered(
          this, &nearbyUnits, category, candidatePoint, kLeastDefendedScanRadius, alliance
        );

        const float score = static_cast<float>((nearbyUnits.mVec.end() - nearbyUnits.mVec.begin()));

        // Take the smallest NON-ZERO count -- replace when `count > 0` and
        // (`best > count` or `best == 0`), or when `best < 0`.
        if (((bestScore > score || bestScore == 0.0f) && score > 0.0f) || bestScore < 0.0f) {
          // `SPointVector::operator=` (the compiler-generated copy).
          bestVector = attackVector;
          bestScore = score;
        }
        break;
      }
      default:
        break;
      }
    }

    // When value/count scoring found nothing near any vector, retry once in
    // COMPARE_Closest with the same squad/alliance/category/scorer.
    if ((compareType == COMPARE_HighestValue || compareType == COMPARE_LeastDefended) && bestScore == 0.0f) {
      SPointVector retryResult{zeroVector, zeroVector};
      (void)PickBestAttackVector(
        &retryResult, platoon, squadClass, alliance, COMPARE_Closest, category, scoreScript, scoreFunc
      );
      outResult->point = retryResult.point;
      outResult->vector = retryResult.vector;
      return outResult;
    }

    outResult->point = bestVector.point;
    outResult->vector = bestVector.vector;
    return outResult;
  }
} // namespace moho

scfa::RType* CAiBrain::sType = nullptr;

CAiBrain::CAiBrain()
  : mArmy(nullptr)
  , mCurrentEnemy(nullptr)
  , mPersonality(nullptr)
  , mCurrentPlan()
  , mAttackVectors()
  , mBuildCategoryRange()
  , mBuildStructureMap{}
  , mSim(nullptr)
  , mAiThreadStage(nullptr)
  , mAttackerThreadStage(nullptr)
  , mReservedThreadStage(nullptr)
  , mTailWord(0)
{
  mCurrentPlan.assign("", 0);
}

CAiBrain::CAiBrain(
  CArmyImpl* const army
)
  : CAiBrain()
{
  mArmy = army;
  mCurrentEnemy = nullptr;
  mSim = army ? army->GetSim() : nullptr;

  if (mSim && mSim->mLuaState) {
    LuaPlus::LuaObject arg1;
    LuaPlus::LuaObject arg2;
    LuaPlus::LuaObject arg3;
    LuaPlus::LuaObject factory = LoadAiBrainFactoryObject(mSim->mLuaState);
    CreateLuaObject(factory, arg1, arg2, arg3);
  }

  mPersonality = new CAiPersonality(mSim);

  mAiThreadStage = new CTaskStage();
  mAttackerThreadStage = new CTaskStage();
  mReservedThreadStage = new CTaskStage();

  mPersonality->ReadData();
}

/**
 * Resolves this brain's army-plan text (or `"None"` fallback), then calls
 * `OnCreateHuman` for human armies and `OnCreateAI` for non-human armies.
 */
void CAiBrain::Initialize()
{
  LuaPlus::LuaObject armyPlanArg;
  const char* const armyPlan = (mArmy != nullptr) ? mArmy->GetArmyPlans() : nullptr;
  if (armyPlan != nullptr) {
    armyPlanArg.AssignString(mSim->mLuaState, armyPlan);
  } else {
    armyPlanArg.AssignString(mSim->mLuaState, "None");
  }

  if (mArmy != nullptr && mArmy->IsHuman()) {
    LuaCall("OnCreateHuman", &armyPlanArg);
  } else {
    LuaCall("OnCreateAI", &armyPlanArg);
  }
}

scfa::RType* CAiBrain::GetClass() const
{
  return scfa::CachedLookup<moho::CAiBrain>(moho::CAiBrain::sType);
}

scfa::RRef CAiBrain::GetDerivedObjectRef()
{
  return scfa::MakeSelfRef(this);
}

/**
 * Loads CAiBrain runtime lanes from archive storage, replacing owned
 * personality/task-stage pointers with freshly deserialized instances.
 */
void CAiBrain::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  scfa::RType* const scriptObjectType = scfa::RTypeOf<CScriptObject>();
  SCFA_ASSERT(scriptObjectType != nullptr);
  if (scriptObjectType != nullptr) {
    archive->Read(scriptObjectType, static_cast<CScriptObject*>(this), owner);
  }

  {
    moho::SimArmy* value = nullptr;
    (void)archive->ReadPointer(&value, &owner);
    mArmy = static_cast<decltype(mArmy)>(value);
  }
  {
    moho::SimArmy* value = nullptr;
    (void)archive->ReadPointer(&value, &owner);
    mCurrentEnemy = static_cast<decltype(mCurrentEnemy)>(value);
  }

  CAiPersonality* loadedPersonality = nullptr;
  (void)archive->ReadPointerOwned(&loadedPersonality, &owner);
  CAiPersonality* const previousPersonality = mPersonality;
  mPersonality = loadedPersonality;
  delete previousPersonality;

  archive->ReadString(&mCurrentPlan);

  scfa::RType* const attackVectorType = CachedAttackVectorType();
  SCFA_ASSERT(attackVectorType != nullptr);
  if (attackVectorType != nullptr) {
    archive->Read(attackVectorType, &mAttackVectors, owner);
  }

  scfa::RType* const buildReserveMapType = CachedBuildReserveMapType();
  SCFA_ASSERT(buildReserveMapType != nullptr);
  if (buildReserveMapType != nullptr) {
    archive->Read(buildReserveMapType, &mBuildStructureMap, owner);
  }

  (void)archive->ReadPointer(&mSim, &owner);

  CTaskStage* loadedAiThreadStage = nullptr;
  (void)archive->ReadPointerOwned(&loadedAiThreadStage, &owner);
  ReplaceOwnedTaskStage(mAiThreadStage, loadedAiThreadStage);

  CTaskStage* loadedAttackerThreadStage = nullptr;
  (void)archive->ReadPointerOwned(&loadedAttackerThreadStage, &owner);
  ReplaceOwnedTaskStage(mAttackerThreadStage, loadedAttackerThreadStage);

  CTaskStage* loadedReservedThreadStage = nullptr;
  (void)archive->ReadPointerOwned(&loadedReservedThreadStage, &owner);
  ReplaceOwnedTaskStage(mReservedThreadStage, loadedReservedThreadStage);

  scfa::RType* const categorySetType = scfa::RTypeOf<moho::EntityCategorySet>();
  SCFA_ASSERT(categorySetType != nullptr);
  if (categorySetType != nullptr) {
    archive->Read(categorySetType, &mBuildCategoryRange, owner);
  }
}

/**
 * Saves CAiBrain runtime lanes to archive storage, preserving original
 * tracked-pointer ownership states for each pointer field.
 */
void CAiBrain::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  scfa::RType* const scriptObjectType = scfa::RTypeOf<CScriptObject>();
  SCFA_ASSERT(scriptObjectType != nullptr);
  if (scriptObjectType != nullptr) {
    archive->Write(scriptObjectType, static_cast<const CScriptObject*>(this), owner);
  }

  archive->WritePointer<moho::SimArmy>(mArmy, scfa::TrackedPointerState::Unowned, owner);

  archive->WritePointer<moho::SimArmy>(mCurrentEnemy, scfa::TrackedPointerState::Unowned, owner);

  archive->WritePointer<moho::CAiPersonality>(mPersonality, scfa::TrackedPointerState::Owned, owner);

  archive->WriteString(const_cast<fa::string*>(&mCurrentPlan));

  scfa::RType* const attackVectorType = CachedAttackVectorType();
  SCFA_ASSERT(attackVectorType != nullptr);
  if (attackVectorType != nullptr) {
    archive->Write(attackVectorType, &mAttackVectors, owner);
  }

  scfa::RType* const buildReserveMapType = CachedBuildReserveMapType();
  SCFA_ASSERT(buildReserveMapType != nullptr);
  if (buildReserveMapType != nullptr) {
    archive->Write(buildReserveMapType, &mBuildStructureMap, owner);
  }

  scfa::RType* const simType = CachedSimType();
  SCFA_ASSERT(simType != nullptr || mSim == nullptr);
  scfa::RRef simRef = MakePointerRef(mSim, simType);
  scfa::WriteRawPointer(archive, simRef, scfa::TrackedPointerState::Unowned, owner);

  scfa::RType* const taskStageType = CachedTaskStageType();
  SCFA_ASSERT(
    taskStageType != nullptr ||
    (mAiThreadStage == nullptr && mAttackerThreadStage == nullptr && mReservedThreadStage == nullptr)
  );

  scfa::RRef aiThreadStageRef = MakePointerRef(mAiThreadStage, taskStageType);
  scfa::WriteRawPointer(archive, aiThreadStageRef, scfa::TrackedPointerState::Owned, owner);

  scfa::RRef attackerThreadStageRef = MakePointerRef(mAttackerThreadStage, taskStageType);
  scfa::WriteRawPointer(archive, attackerThreadStageRef, scfa::TrackedPointerState::Owned, owner);

  scfa::RRef reservedThreadStageRef = MakePointerRef(mReservedThreadStage, taskStageType);
  scfa::WriteRawPointer(archive, reservedThreadStageRef, scfa::TrackedPointerState::Owned, owner);

  scfa::RType* const categorySetType = scfa::RTypeOf<moho::EntityCategorySet>();
  SCFA_ASSERT(categorySetType != nullptr);
  if (categorySetType != nullptr) {
    archive->Write(categorySetType, &mBuildCategoryRange, owner);
  }
}

/**
 * Allocates the next Lua metatable-factory object index for the CAiBrain startup lane.
 */
int moho::register_CScrLuaMetatableFactory_CAiBrain_Index()
{
  const int index = CScrLuaObjectFactory::AllocateFactoryObjectIndex();
  gRecoveredCScrLuaMetatableFactoryCAiBrainIndex = index;
  return index;
}

CAiBrain::~CAiBrain()
{
  delete mReservedThreadStage;
  delete mAttackerThreadStage;
  delete mAiThreadStage;

  DestroyBuildStructureMap(mBuildStructureMap);

  // mCurrentPlan has no automatic heap cleanup in this legacy wrapper.
  mCurrentPlan.tidy(true, 0U);

  delete mPersonality;
  mPersonality = nullptr;
}

/**
 * Resolves a unit blueprint id through active sim rules and tests whether
 * `builder` can construct that blueprint under current build restrictions.
 */
bool CAiBrain::CanBuildUnit(
  const char* const blueprintId,
  CAiBrain* const brain,
  Unit* const builder
)
{
  RResId lookupId{};
  scfa::STR_InitFilename(&lookupId.name, blueprintId);

  const RUnitBlueprint* const blueprint = brain->mSim->mRules->GetUnitBlueprint(lookupId);
  return blueprint != nullptr && builder->CanBuild(blueprint);
}

/**
 * Resolves one blueprint id through `brain->mSim->mRules` and, when it maps to a real blueprint, delegates to
 * `IssueBuildFactoryCommands` which validates the builder lane and emits `UNITCOMMAND_BuildFactory` `count` times.
 */
bool CAiBrain::BuildUnit(
  const char* const blueprintId,
  CAiBrain* const brain,
  Unit* const builder,
  const int count
)
{
  RResId lookupId{};
  scfa::STR_InitFilename(&lookupId.name, blueprintId);

  RUnitBlueprint* const blueprint = brain->mSim->mRules->GetUnitBlueprint(lookupId);
  if (blueprint == nullptr) {
    return false;
  }

  return IssueBuildFactoryCommands(builder, count, blueprint, brain);
}

/**
 * Rebuilds the attack-vector debug lane by scanning the map heightfield in 32-unit cells (`kAiDebugGridStep`, the same
 * constant `DrawDebug` uses just below).
 */
void CAiBrain::ProcessAttackVectors()
{
  mAttackVectors.clear();

  if (mCurrentEnemy == nullptr) {
    return;
  }

  CHeightField* const heightField = mSim->mMapData->mHeightField.get();
  const std::int32_t colCount = (heightField->width - 1) / kAiDebugGridStep;
  const std::int32_t rowCount = (heightField->height - 1) / kAiDebugGridStep;

  EntitySetTemplate<Unit> enemyUnits{};
  mCurrentEnemy->GetUnits(&enemyUnits, &mBuildCategoryRange);

  if (rowCount <= 0) {
    return;
  }

  const float halfCell = static_cast<float>(kAiDebugGridStep) * 0.5f;

  // One growable per-row bitset, one bit per column: bit set means the
  // enemy has at least one unit inside that grid cell.
  fa::vector<SAttackVectorGridRow> grid;

  float cellZ = halfCell;
  for (std::int32_t row = 0; row < rowCount; ++row, cellZ += static_cast<float>(kAiDebugGridStep)) {
    grid.push_back(SAttackVectorGridRow{});
    SAttackVectorGridRow& gridRow = grid.back();

    float cellX = halfCell;
    for (std::int32_t col = 0; col < colCount; ++col, cellX += static_cast<float>(kAiDebugGridStep)) {
      moho::math::Vector3f minBounds{};
      minBounds.x = cellX - halfCell;
      minBounds.y = 0.0f;
      minBounds.z = cellZ - halfCell;

      moho::math::Vector3f maxBounds{};
      maxBounds.x = cellX + halfCell;
      maxBounds.y = 0.0f;
      maxBounds.z = cellZ + halfCell;

      const bool hasEnemyUnits = mCurrentEnemy->CountUnitsInBoundsXZ(minBounds, maxBounds, enemyUnits) > 0;
      MarkGridCellEnemyPresence(gridRow, hasEnemyUnits);
    }
  }

  for (std::int32_t row = 0; row < rowCount; ++row) {
    for (std::int32_t col = 0; col < colCount; ++col) {
      if (GridCellHasEnemyPresence(grid[row], col)) {
        continue;
      }

      const float emptyX = halfCell + static_cast<float>(kAiDebugGridStep * col);
      const float emptyZ = halfCell + static_cast<float>(kAiDebugGridStep * row);

      const std::int32_t rowLo = std::max(row - 1, 0);
      const std::int32_t rowHi = std::min(row + 1, rowCount - 1);
      const std::int32_t colLo = std::max(col - 1, 0);
      const std::int32_t colHi = std::min(col + 1, colCount - 1);

      for (std::int32_t neighborRow = rowLo; neighborRow <= rowHi; ++neighborRow) {
        const float neighborZ = halfCell + static_cast<float>(kAiDebugGridStep * neighborRow);

        for (std::int32_t neighborCol = colLo; neighborCol <= colHi; ++neighborCol) {
          if (!GridCellHasEnemyPresence(grid[neighborRow], neighborCol)) {
            continue;
          }

          const float neighborX = halfCell + static_cast<float>(kAiDebugGridStep * neighborCol);

          SPointVector debugVector{};
          debugVector.point.x = emptyX;
          debugVector.point.y = 0.0f;
          debugVector.point.z = emptyZ;
          debugVector.vector.x = neighborX - emptyX;
          debugVector.vector.y = 0.0f;
          debugVector.vector.z = neighborZ - emptyZ;

          mAttackVectors.push_back(debugVector);
        }
      }
    }
  }
}

/**
 * Draws terrain debug grid lines and attack-vector markers to the active
 * simulation debug canvas.
 */
CAiBrain* CAiBrain::DrawDebug(
  CAiBrain* const brain
)
{
  CDebugCanvas* const debugCanvas = brain->mSim->GetDebugCanvas();
  CHeightField* const heightField = brain->mSim->mMapData->mHeightField.get();

  const std::int32_t maxX = heightField->width - 1;
  const std::int32_t maxZ = heightField->height - 1;

  std::int32_t zLineCount = maxX / kAiDebugGridStep;
  std::int32_t xLineCount = maxZ / kAiDebugGridStep;

  if (zLineCount > 0) {
    const float maxXf = static_cast<float>(maxX);
    std::int32_t z = 0;
    do {
      SDebugLine line{};
      line.p0.x = 0.0f;
      line.p0.y = 0.0f;
      line.p0.z = static_cast<float>(z);
      line.p1.x = maxXf;
      line.p1.y = 0.0f;
      line.p1.z = static_cast<float>(z);
      line.depth0 = kAiDebugGridLineDepth;
      line.depth1 = kAiDebugGridLineDepth;
      debugCanvas->DebugDrawLine(line);

      z += kAiDebugGridStep;
      --zLineCount;
    } while (zLineCount != 0);

    xLineCount = maxZ / kAiDebugGridStep;
  }

  if (xLineCount > 0) {
    const float maxZf = static_cast<float>(maxZ);
    std::int32_t x = 0;
    do {
      SDebugLine line{};
      line.p0.x = static_cast<float>(x);
      line.p0.y = 0.0f;
      line.p0.z = 0.0f;
      line.p1.x = static_cast<float>(x);
      line.p1.y = 0.0f;
      line.p1.z = maxZf;
      line.depth0 = kAiDebugGridLineDepth;
      line.depth1 = kAiDebugGridLineDepth;
      debugCanvas->DebugDrawLine(line);

      x += kAiDebugGridStep;
      --xLineCount;
    } while (xLineCount != 0);
  }

  const moho::math::Vector3f upAxis{0.0f, 1.0f, 0.0f};
  for (const SPointVector& attackVector : brain->mAttackVectors) {
    debugCanvas->AddWireCircle(
      upAxis, attackVector.point, kAiDebugAttackRingRadius, kAiDebugAttackRingDepth, kAiDebugAttackRingPrecision
    );

    SDebugLine line{};
    line.p0 = attackVector.point;
    line.p1.x = attackVector.point.x + attackVector.vector.x;
    line.p1.y = attackVector.point.y + attackVector.vector.y;
    line.p1.z = attackVector.point.z + attackVector.vector.z;
    line.depth0 = kAiDebugAttackLineDepth;
    line.depth1 = kAiDebugAttackLineDepth;
    debugCanvas->DebugDrawLine(line);
  }

  return brain;
}

/**
 * Builds one `(FACTORY - MOBILE)` category set, then appends live non-busy
 * factory builders into `outSet`, with optional XZ distance filtering.
 */
EntitySetTemplate<Unit>* CAiBrain::GetAvailableFactories(
  EntitySetTemplate<Unit>* const outSet,
  const moho::math::Vector3f* const referencePosition,
  const float maxDistance
)
{
  const EntityCategorySet* const mobileCategory = mSim->mRules->GetEntityCategory("MOBILE");
  const EntityCategorySet* const factoryCategory = mSim->mRules->GetEntityCategory("FACTORY");

  EntityCategorySet candidateCategory{};
  if (factoryCategory != nullptr) {
    candidateCategory = *factoryCategory;
    if (mobileCategory != nullptr) {
      SubtractCategoryWordRange(candidateCategory, *mobileCategory);
    }
  } else if (mobileCategory != nullptr) {
    candidateCategory.ResetToEmpty(mobileCategory->mUniverse);
  }

  EntitySetTemplate<Unit> foundUnits{};
  mArmy->GetUnits(&foundUnits, &candidateCategory);

  for (Entity* const* unitIt = foundUnits.mVec.begin(); unitIt != foundUnits.mVec.end(); ++unitIt) {
    Unit* const unit = static_cast<Unit*>(*unitIt);
    if (unit == nullptr || unit->IsDead() || unit->DestroyQueued()) {
      continue;
    }

    IAiBuilder* const builder = unit->AiBuilder;
    if (builder == nullptr || !builder->BuilderIsFactory()) {
      continue;
    }

    if (unit->IsBeingBuilt() || unit->IsBusy()) {
      continue;
    }

    if (maxDistance > 0.0f) {
      const moho::math::Vector3f& unitPosition = unit->GetPosition();
      const float deltaX = referencePosition->x - unitPosition.x;
      const float deltaZ = referencePosition->z - unitPosition.z;
      const float planarDistance = std::sqrt((deltaX * deltaX) + (deltaZ * deltaZ));
      if (planarDistance > maxDistance) {
        continue;
      }
    }

    (void)outSet->Add(unit);
  }

  return outSet;
}

/**
 * Returns the first builder unit (from a caller-supplied candidate list or, if that list is empty, every non-mobile
 * `FACTORY` owned by the brain's army) that is live, idle, fully built.
 */
moho::Unit* moho::FindAvailableFactory(
  const fa::vector<Unit*>& candidateList,
  const char* const blueprintId,
  CAiBrain* const brain
)
{
  fa::vector<Unit*> candidates(candidateList);

  // Resolve target blueprint once (by normalized filename).
  RResId blueprintResId{};
  (void)scfa::STR_InitFilename(&blueprintResId.name, blueprintId);

  RRuleGameRules* const rules = brain->mSim->mRules;
  const RUnitBlueprint* const targetBlueprint = rules->GetUnitBlueprint(blueprintResId);
  if (targetBlueprint == nullptr) {
    if (blueprintId != nullptr) {
      scfa::Warnf("A bad unit blueprint name (%s) was given to FindAvailableFactory!", blueprintId);
    }
    return nullptr;
  }

  // If caller didn't pre-populate `candidateList`, harvest all static
  // factories owned by this brain's army into the local std::vector copy.
  if (candidates.empty()) {
    const EntityCategorySet* const mobileCategory = rules->GetEntityCategory("MOBILE");
    const EntityCategorySet* const factoryCategory = rules->GetEntityCategory("FACTORY");

    EntityCategorySet staticFactoryCategory{};
    if (factoryCategory != nullptr) {
      staticFactoryCategory = *factoryCategory;
      if (mobileCategory != nullptr) {
        SubtractCategoryWordRange(staticFactoryCategory, *mobileCategory);
      }
    }

    EntitySetTemplate<Unit> foundFactories{};
    brain->mArmy->GetUnits(&foundFactories, &staticFactoryCategory);

    for (Entity* const* slot = foundFactories.mVec.begin(); slot != foundFactories.mVec.end(); ++slot) {
      Unit* const unit = static_cast<Unit*>(*slot);
      if (unit != nullptr) {
        candidates.push_back(unit);
      }
    }
  }

  // Linear walk for the first builder that passes every buildability gate.
  for (Unit* const candidate : candidates) {
    if (candidate == nullptr) {
      continue;
    }
    if (candidate->IsDead() || candidate->DestroyQueued() || candidate->IsBeingBuilt()) {
      continue;
    }
    if (candidate->IsBusy()) {
      continue;
    }
    if (!candidate->CanBuild(targetBlueprint)) {
      continue;
    }
    return candidate;
  }
  return nullptr;
}

/**
 * Full "can this structure be placed here?" test Stage 1 - grid placement check via `func_LocationIsFree`. When the
 * site is Stage 2A (only when Stage 1 failed) - rescue path.
 */
bool moho::CAiBrain::CanBuildStructureAt(
  const moho::math::Vector3f& pos,
  RUnitBlueprint* const structureBp,
  const EAlliance alliance,
  const int cellX,
  const int cellZ
)
{
  (void)cellX;
  (void)cellZ;

  // Added in our engine implementation: no builder can build outside the playable area.
  if (SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes) && !mSim->mMapData->IsWithin(pos, 0.0f, mArmy->UseWholeMap())) {
    return false;
  }

  // Stage 1: grid placement check. `func_LocationIsFree` writes its resolved
  // occupation into a scratch result that is otherwise unused here.
  const SCoordsVec2 worldXZ{pos.x, pos.z};
  SOccupationResult placementResult{};
  bool locationOk = false;
  if (structureBp != nullptr) {
    locationOk = func_LocationIsFree(*structureBp, *mSim->mOGrid, worldXZ, placementResult);
  }

  // Stage 2A: rescue path when the raw grid check failed.
  if (!locationOk) {
    if (structureBp == nullptr || alliance == ALLIANCE_None) {
      return false;
    }

    const scfa::Rect2f candidateSkirt = structureBp->GetSkirtRect(worldXZ);
    const float extent = std::max(candidateSkirt.x1 - candidateSkirt.x0, candidateSkirt.z1 - candidateSkirt.z0);

    RRuleGameRules* const rules = mSim->mRules;
    const EntityCategorySet* const structureCategory = rules->GetEntityCategory("STRUCTURE");

    // Structures whose alliance is the mirror of the requested one
    // (Ally request -> gather Enemy, Enemy request -> gather Ally), plus the
    // neutral-alliance structures, both around the candidate position.
    const EAlliance mirroredAlliance = (alliance == ALLIANCE_Enemy) ? ALLIANCE_Ally : ALLIANCE_Enemy;

    EntitySetTemplate<Unit> mirroredStructures{};
    (void)CollectUnitsAroundPointFiltered(this, &mirroredStructures, structureCategory, pos, extent, mirroredAlliance);

    EntitySetTemplate<Unit> neutralStructures{};
    (void)CollectUnitsAroundPointFiltered(this, &neutralStructures, structureCategory, pos, extent, ALLIANCE_Neutral);

    if (alliance == ALLIANCE_Enemy) {
      // Requesting an enemy placement: only the mirrored (ally) set must be empty.
      locationOk = mirroredStructures.Empty();
    } else {
      // Requesting an ally placement: both the mirrored (enemy) and neutral
      // structure sets must be empty.
      locationOk = mirroredStructures.Empty() && neutralStructures.Empty();
    }

    if (!locationOk) {
      return false;
    }
    // else: fall through into the common stages below.
  }

  // Stage 2B (common): reject when the requested skirt overlaps a nearby live,
  // non-mobile enemy unit.
  if (structureBp != nullptr) {
    const scfa::Rect2f requestedSkirt = structureBp->GetSkirtRect(worldXZ);

    moho::math::AxisAlignedBox3f queryBox{};
    queryBox.Min.x = requestedSkirt.x0;
    queryBox.Max.x = requestedSkirt.x1;
    queryBox.Min.y = -1000.0f;
    queryBox.Max.y = 1000.0f;
    queryBox.Min.z = requestedSkirt.z0;
    queryBox.Max.z = requestedSkirt.z1;

    scfa::core::FastVectorN<CollisionResult, 10> nearbyUnits{};
    GatherUnmarkedUnitsInBox(*mSim->mOGrid, queryBox, nearbyUnits);

    for (const CollisionResult& hit : nearbyUnits) {
      Entity* const source = hit.sourceEntity;
      Unit* const unit = (source != nullptr) ? source->IsUnit() : nullptr;
      if (unit == nullptr) {
        continue;
      }
      if (unit->IsDead()) {
        continue;
      }
      if (unit->DestroyQueued()) {
        continue;
      }
      if (alliance != ALLIANCE_None) {
        const IArmy* const unitArmy = (unit->ArmyRef != nullptr) ? static_cast<const IArmy*>(unit->ArmyRef) : nullptr;
        if (mArmy->GetAllianceWith(unitArmy) == alliance) {
          continue;
        }
      }
      if (unit->IsMobile()) {
        continue;
      }
      if (requestedSkirt.Overlaps(unit->GetSkirtRect())) {
        return false;
      }
    }
  }

  if (!locationOk) {
    return false;
  }

  // Stage 3 (common): scan outstanding build reservations. Erase reservations
  // whose builder/command lane has died; reject the placement when a live
  // reservation's reserved structure skirt overlaps the requested skirt. (The
  // reserved structure blueprint is the command's build blueprint,
  // mConstDat.blueprint)
  const scfa::Rect2f requestedSkirt = (structureBp != nullptr) ? structureBp->GetSkirtRect(worldXZ) : scfa::Rect2f{};

  for (auto it = mBuildStructureMap.begin(); it != mBuildStructureMap.end();) {
    SBuildReserveInfo& reservation = it->second;
    Unit* const builder = reservation.mUnit.GetObjectPtr();
    CUnitCommand* const command = reservation.mCom.GetObjectPtr();

    // A reservation with no live command lane, no live builder, or a dead
    // builder is stale and is dropped from the map.
    if (command == nullptr || builder == nullptr || builder->IsDead()) {
      it = EraseBuildReservation(mBuildStructureMap, it);
      continue;
    }

    // Reserved structure blueprint and its target position drive the reserved
    // skirt rectangle.
    auto* const reservedBlueprint = static_cast<RUnitBlueprint*>(command->mConstDat.blueprint);
    if (reservedBlueprint == nullptr) {
      ++it;
      continue;
    }

    const moho::math::Vector3f reservedPos = command->mTarget.GetTargetPosGun(false);
    const SCoordsVec2 reservedXZ{reservedPos.x, reservedPos.z};
    const scfa::Rect2f reservedSkirt = reservedBlueprint->GetSkirtRect(reservedXZ);

    if (structureBp != nullptr && reservedSkirt.Overlaps(requestedSkirt)) {
      return false;
    }

    ++it;
  }

  return locationOk;
}

/**
 * Iterates the brain's structure (non-mobile) army units, sums their world
 * positions, and writes the average into `outPosition`.
 */
moho::math::Vector3f* moho::CAiBrain::CenterOfArmy(
  moho::math::Vector3f* const outPosition
)
{
  outPosition->x = 0.0f;
  outPosition->y = 0.0f;
  outPosition->z = 0.0f;

  if (mArmy == nullptr || mSim == nullptr || mSim->mRules == nullptr) {
    return outPosition;
  }

  RRuleGameRules* const rules = mSim->mRules;
  const EntityCategorySet* const mobileCategory = rules->GetEntityCategory("MOBILE");
  const EntityCategorySet* const structureCategory = rules->GetEntityCategory("STRUCTURE");

  // STRUCTURE is Sub's `this` (lhs) and MOBILE the stack operand, so the
  // averaged set is STRUCTURE - MOBILE (the base).
  EntityCategorySet structureMinusMobile{};
  EntityCategory::Sub(&structureMinusMobile, structureCategory, mobileCategory);

  EntitySetTemplate<Unit> candidateUnits{};
  mArmy->GetUnits(&candidateUnits, &structureMinusMobile);

  std::uint32_t aliveUnitCount = 0u;
  for (Entity* const* unitIt = candidateUnits.mVec.begin(); unitIt != candidateUnits.mVec.end(); ++unitIt) {
    Unit* const candidateUnit = static_cast<Unit*>(*unitIt);
    if (candidateUnit == nullptr || candidateUnit->IsDead() || candidateUnit->DestroyQueued()) {
      continue;
    }

    const moho::math::Vector3f& unitPosition = candidateUnit->GetPosition();
    outPosition->x += unitPosition.x;
    outPosition->y += unitPosition.y;
    outPosition->z += unitPosition.z;
    ++aliveUnitCount;
  }

  if (aliveUnitCount == 0u) {
    return outPosition;
  }

  const float invCount = 1.0f / static_cast<float>(aliveUnitCount);
  outPosition->x *= invCount;
  outPosition->y *= invCount;
  outPosition->z *= invCount;
  return outPosition;
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  preregister_BuildReserveMapTypeInfo_f3fc29,
  preregister_BuildReserveMapTypeInfo
)

namespace
{
  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct CAiBrainLuaFuncDefBootstrap
  {
    CAiBrainLuaFuncDefBootstrap()
    {
      (void)::moho::func_CAiBrainIsOpponentAIRunning_LuaFuncDef();
      (void)::moho::func_CAiBrainGetArmyIndex_LuaFuncDef();
      (void)::moho::func_CAiBrainGetFactionIndex_LuaFuncDef();
      (void)::moho::func_CAiBrainSetCurrentPlan_LuaFuncDef();
      (void)::moho::func_CAiBrainGetPersonality_LuaFuncDef();
      (void)::moho::func_CAiBrainSetCurrentEnemy_LuaFuncDef();
      (void)::moho::func_CAiBrainGetCurrentEnemy_LuaFuncDef();
      (void)::moho::func_CAiBrainGetUnitBlueprint_LuaFuncDef();
      (void)::moho::func_CAiBrainGetArmyStat_LuaFuncDef();
      (void)::moho::func_CAiBrainSetArmyStat_LuaFuncDef();
      (void)::moho::func_CAiBrainAddArmyStat_LuaFuncDef();
      (void)::moho::func_CAiBrainSetGreaterOf_LuaFuncDef();
      (void)::moho::func_CAiBrainGetBlueprintStat_LuaFuncDef();
      (void)::moho::func_CAiBrainGetCurrentUnits_LuaFuncDef();
      (void)::moho::func_CAiBrainSetArmyStatsTrigger_LuaFuncDef();
      (void)::moho::func_CAiBrainRemoveArmyStatsTrigger_LuaFuncDef();
      (void)::moho::func_CAiBrainGetListOfUnits_LuaFuncDef();
      (void)::moho::func_CAiBrainSetResourceSharing_LuaFuncDef();
      (void)::moho::func_CAiBrainGetArmyStartPos_LuaFuncDef();
      (void)::moho::func_CAiBrainCreateUnitNearSpot_LuaFuncDef();
      (void)::moho::func_CAiBrainFindPlaceToBuild_LuaFuncDef();
      (void)::moho::func_CAiBrainGetAttackVectors_LuaFuncDef();
      (void)::moho::func_CAiBrainGetEconomyStored_LuaFuncDef();
      (void)::moho::func_CAiBrainGetEconomyIncome_LuaFuncDef();
      (void)::moho::func_CAiBrainGetEconomyUsage_LuaFuncDef();
      (void)::moho::func_CAiBrainGetEconomyRequested_LuaFuncDef();
      (void)::moho::func_CAiBrainGetEconomyTrend_LuaFuncDef();
      (void)::moho::func_CAiBrainGetMapWaterRatio_LuaFuncDef();
      (void)::moho::func_CAiBrainGetEconomyStoredRatio_LuaFuncDef();
      (void)::moho::func_CAiBrainGiveResource_LuaFuncDef();
      (void)::moho::func_CAiBrainGiveStorage_LuaFuncDef();
      (void)::moho::func_CAiBrainTakeResource_LuaFuncDef();
      (void)::moho::func_CAiBrainFindUnit_LuaFuncDef();
      (void)::moho::func_CAiBrainFindUpgradeBP_LuaFuncDef();
      (void)::moho::func_CAiBrainFindUnitToUpgrade_LuaFuncDef();
      (void)::moho::func_CAiBrainDecideWhatToBuild_LuaFuncDef();
      (void)::moho::func_CAiBrainGetAvailableFactories_LuaFuncDef();
      (void)::moho::func_CAiBrainGetThreatAtPosition_LuaFuncDef();
      (void)::moho::func_CAiBrainGetThreatBetweenPositions_LuaFuncDef();
      (void)::moho::func_CAiBrainGetThreatsAroundPosition_LuaFuncDef();
      (void)::moho::func_CAiBrainPickBestAttackVector_LuaFuncDef();
      (void)::moho::func_CAiBrainCanBuildStructureAt_LuaFuncDef();
      (void)::moho::func_CAiBrainAssignThreatAtPosition_LuaFuncDef();
      (void)::moho::func_CAiBrainGetHighestThreatPosition_LuaFuncDef();
      (void)::moho::func_CAiBrainBuildStructure_LuaFuncDef();
      (void)::moho::func_CAiBrainNumCurrentlyBuilding_LuaFuncDef();
      (void)::moho::func_CAiBrainBuildUnit_LuaFuncDef();
      (void)::moho::func_CAiBrainIsAnyEngineerBuilding_LuaFuncDef();
      (void)::moho::func_CAiBrainGetNumPlatoonsWithAI_LuaFuncDef();
      (void)::moho::func_CAiBrainGetNumPlatoonsTemplateNamed_LuaFuncDef();
      (void)::moho::func_CAiBrainPlatoonExists_LuaFuncDef();
      (void)::moho::func_CAiBrainGetPlatoonsList_LuaFuncDef();
      (void)::moho::func_CAiBrainDisbandPlatoon_LuaFuncDef();
      (void)::moho::func_CAiBrainDisbandPlatoonUniquelyNamed_LuaFuncDef();
      (void)::moho::func_CAiBrainGetPlatoonUniquelyNamed_LuaFuncDef();
      (void)::moho::func_CAiBrainGetNoRushTicks_LuaFuncDef();
      (void)::moho::func_CAiBrainSetUpAttackVectorsToArmy_LuaFuncDef();
      (void)::moho::func_CAiBrainFindClosestArmyWithBase_LuaFuncDef();
      (void)::moho::func_CAiBrainGetUnitsAroundPoint_LuaFuncDef();
      (void)::moho::func_CAiBrainGetNumUnitsAroundPoint_LuaFuncDef();
      (void)::moho::func_CAiBrainCheckBlockingTerrain_LuaFuncDef();
      (void)::moho::func_CAiBrainBuildPlatoon_LuaFuncDef();
      (void)::moho::func_CAiBrainAssignUnitsToPlatoon_LuaFuncDef();
      (void)::moho::func_CAiBrainMakePlatoon_LuaFuncDef();
      (void)::moho::func_CAiBrainCanBuildPlatoon_LuaFuncDef();
    }
  };

  const CAiBrainLuaFuncDefBootstrap gCAiBrainLuaFuncDefBootstrap{};
} // namespace
namespace moho
{
  void CAiBrain::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CAiBrain()), 0u);
  }

  struct CAiBrainConstruct : scfa::SerConstructHelper<CAiBrain>
  {};
} // namespace moho

namespace
{
  moho::CAiBrainConstruct gCAiBrainConstruct;
} // namespace

namespace moho
{
  struct CAiBrainSerializer : scfa::SerSaveLoadHelper<CAiBrain>
  {};
} // namespace moho

namespace
{
  moho::CAiBrainSerializer gCAiBrainSerializer;
} // namespace
