// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "scfa/core/containers/FlatGenerationMap.h"
#include "scfa/core/containers/SortedVectorMap.h"
#include "scfa/core/reflection/Reflection.h"
#include "legacy/containers/Map.h"
#include "legacy/containers/Vector.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/math/Vector3.h"
#include "platform/NanSign.h"

namespace LuaPlus
{
  class LuaObject;
}

namespace scfa
{
  class ReadArchive;
  class RRef;
  class SerConstructResult;
} // namespace scfa

namespace moho
{
  class CArmyImpl;
  class ReconBlip;
  class Sim;
  struct RUnitBlueprint;

  enum EThreatType : std::int32_t
  {
    THREATTYPE_Overall = 0,
    THREATTYPE_OverallNotAssigned = 1,
    THREATTYPE_Structures = 2,
    THREATTYPE_StructuresNotMex = 3,
    THREATTYPE_Naval = 4,
    THREATTYPE_Land = 5,
    THREATTYPE_Air = 6,
    THREATTYPE_Experimental = 7,
    THREATTYPE_Commander = 8,
    THREATTYPE_Artillery = 9,
    THREATTYPE_AntiAir = 10,
    THREATTYPE_AntiSurface = 11,
    THREATTYPE_AntiSub = 12,
    THREATTYPE_Economy = 13,
    THREATTYPE_Unknown = 14,
  };

  /**
   * 16-byte threat-sample record filled by
   * `CInfluenceMap::GetThreatsAroundPosition` and consumed by the
   * `cfunc_CAiBrainGetThreatsAroundPositionL` Lua worker.
   *
   * The `y` lane is written as `0.0f` and is unused by the worker, which reads
   * only `x`, `z`, and `threat`.
   */
  struct SPositionThreat
  {
    float x;
    float y; // always 0.0f
    float z;
    float threat;
  };

  struct SThreat
  {
    static scfa::RType* sType;
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Lane order is `EThreatType - 1` (Overall/OverallNotAssigned share the first lane). Update writes
     * every structure into `influenceStructures`, non-mex structures also into `influenceStructuresNotMex`,
     * land units into `landInfluence` and fliers into `airInfluence`.
     */
    float overallInfluence;
    float influenceStructures;
    float influenceStructuresNotMex;
    float navalInfluence;
    float landInfluence;
    float airInfluence;
    float experimentalInfluence;
    float commanderInfluence;
    float artilleryInfluence;
    float antiAirInfluence;
    float antiSurfaceInfluence;
    float antiSubInfluence;
    float economyInfluence;
    float unknownInfluence;

    /**
     * The fourteen fields in declaration order, for the archive.
     */
    [[nodiscard]] std::array<float*, 14> Fields() noexcept;

    void Clear() noexcept;
    void RecomputeOverall() noexcept;
    void DecayBy(const SThreat& decayRate) noexcept;
    [[nodiscard]] float ValueByType(EThreatType threatType) const noexcept;

    /**
     * Reads one 14-float `SThreat` record from archive.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Writes one 14-float `SThreat` record to archive.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };

  /**
   * Copies one `SThreat` value into `count` consecutive destination slots.
   */
  void CopySThreatValueRange(SThreat* destination, std::uint32_t count, const SThreat* source) noexcept;

  /**
   * Copies one contiguous `SThreat` source range `[sourceBegin, sourceEnd)`
   * into destination storage and returns one-past the last destination slot.
   */
  SThreat*
  CopySThreatRangeNullable(SThreat* destination, const SThreat* sourceBegin, const SThreat* sourceEnd) noexcept;

  struct InfluenceMapEntry
  {
    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef) const;

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

    static scfa::RType* sType;
    [[nodiscard]] static scfa::RType* StaticGetClass();

    std::uint32_t entityId;
    CArmyImpl* sourceArmy;
    moho::math::Vector3f lastPosition;
    const RUnitBlueprint* sourceBlueprint;
    std::int32_t sourceLayer;
    std::uint8_t isDetailed;
    float threatStrength;
    float threatDecay;
    std::int32_t decayTicks;
  };

  class InfluenceGrid
  {
  public:
    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef) const;

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

    static scfa::RType* sType;
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Initializes per-cell influence storage and zeroes aggregated threat lanes.
     */
    InfluenceGrid();

    /**
     * Copy-constructs one grid: builds a sentinel-only `entries` header and clones every `InfluenceMapEntry` node from
     * `other`, copy-constructs the per-army `threats` vector, then copies the aggregate `threat`/`decay` lanes.
     */
    InfluenceGrid(const InfluenceGrid& other);

    /**
     * Releases per-cell entry map and per-army threat vector storage.
     */
    ~InfluenceGrid();

    /**
     * Returns this cell's accumulated threat for one lane with optional army filter.
     */
    [[nodiscard]] float GetThreat(EThreatType threatType, int army) const;

    /**
     * Applies per-lane decay to shared threat lanes and recomputes overall.
     */
    void DecayInfluence();

    void EnsureThreatSlots(std::size_t armyCount);
    void ClearPerArmyThreats();
    [[nodiscard]] InfluenceMapEntry* FindEntry(std::uint32_t entityId);
    [[nodiscard]] const InfluenceMapEntry* FindEntry(std::uint32_t entityId) const;
    [[nodiscard]] bool RemoveEntry(std::uint32_t entityId);

  public:
    // GUARDED(sim-parity): equal results, shown by SortedVectorMap.HoldsThePairsOfTheTreeInItsOrder.
#if SCFA_ARCH_64BIT
    /**
     * Changed in our engine implementation (64-bit): the blips in key order in one array, so the per-update walk
     * and the blip lookups read consecutive memory instead of a tree node per blip. Saved through the tree form
     * (same stream).
     */
    scfa::core::SortedVectorMap<std::uint32_t, InfluenceMapEntry> entries;
#else
    fa::map<std::uint32_t, InfluenceMapEntry> entries;
#endif
    fa::vector<SThreat> threats;
    SThreat threat;
    SThreat decay;
  };

  class CInfluenceMap
  {
  public:
    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef);

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

    static scfa::RType* sType;
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Initializes empty influence-map storage for serializer construct paths.
     */
    CInfluenceMap();

    /**
     * Binds owner army/sim, computes influence grid dimensions, and initializes
     * one InfluenceGrid per map cell.
     */
    CInfluenceMap(std::int32_t gridSize, Sim* sim, CArmyImpl* army);

    /**
     * Builds a new `CInfluenceMap` for an archive load and hands it back unowned; its
     * members are loaded over it afterwards.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Releases id->cell lookup and per-cell influence grid storage.
     */
    ~CInfluenceMap();

    /**
     * Converts world position to clamped influence-grid linear cell index.
     */
    [[nodiscard]] std::int32_t VectorToCoords(const moho::math::Vector3f& pos) const;

    /**
     * Updates one blip's influence-entry cell, refreshing strength/position when
     * unchanged or re-inserting into a new cell when moved.
     */
    void UpdateBlipPosition(
      std::uint32_t blipId,
      const moho::math::Vector3f& position,
      const RUnitBlueprint* sourceBlueprint
    );

#if SCFA_ARCH_64BIT // sim_ReconTickAhead
    struct SBlipPlace
    {
      std::uint32_t mBlipId;
      moho::math::Vector3f mPosition;
      ReconBlip* mBlip;
    };
    /**
     * Added in our engine implementation: `UpdateBlipPosition` for each of `places` (different blips), asking for the
     * lines of the next ones ahead.
     */
    void UpdateBlipPositions(std::span<const SBlipPlace> places);
#endif

    /**
     * Sums threat over a square neighborhood around `(x, z)` with optional
     * playable-rect restriction.
     */
    [[nodiscard]] float GetThreatRect(int x, int z, int radius, bool onMap, EThreatType threatType, int army) const;

    /**
     * Samples threat along a grid-aligned path between two world positions.
     */
    [[nodiscard]] float GetThreatBetweenPositions(
      const moho::math::Vector3f& pos1,
      const moho::math::Vector3f& pos2,
      bool ring,
      EThreatType threatType,
      int armyIndex
    ) const;

    /**
     * Fills `out` with one `SPositionThreat` record per grid cell within `ring` whose per-type threat is strictly
     * positive, then returns `&out`. NOTE: signature corrected from the mis-`LuaObject*` form.
     */
    fa::vector<SPositionThreat>* GetThreatsAroundPosition(
      fa::vector<SPositionThreat>& out,
      const moho::math::Vector3f& pos,
      int ring,
      bool restrictToPlayable,
      EThreatType threatType,
      int armyIndex
    ) const;

    /**
     * Decays/refreshes cell entry strengths and rebuilds per-army threat lanes.
     */
    void Update();

    /**
     * Adds `assignedThreat` to the per-type threat lane of the cell containing `position`, then writes the resulting
     * accumulated threat multiplied by `assignedDecay` into the matching decay lane.
     */
    void AssignThreatAtPosition(
      const moho::math::Vector3f& position,
      EThreatType threatType,
      float assignedThreat,
      float assignedDecay
    );

    /**
     * Scans the influence grid (optionally restricted to the playable map rect / a single army) for the cell with the
     * highest threat value of the requested type within `radius` steps and returns the cell's world-space center.
     */
    moho::math::Vector3f* GetHighestThreatPosition(
      moho::math::Vector3f* outPosition,
      float* outThreat,
      int radius,
      bool onMap,
      EThreatType threatType,
      int armyIndex
    );

  private:
    using BlipCellMap = fa::map<std::uint32_t, std::int32_t>;

    [[nodiscard]] CArmyImpl* ResolveSourceArmy(std::uint32_t blipId) const;
    [[nodiscard]] const std::int32_t* FindBlipCell(std::uint32_t blipId) const;
    void UpsertBlipCell(std::uint32_t blipId, std::int32_t cellIndex);
    void RemoveBlipCell(std::uint32_t blipId);
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_ThreatBlipIndex): what `mBlipCells` holds for a blip. The entry
     * itself is found in that cell's sorted array: entries move when their cell changes.
     */
    struct SBlipIndexValue
    {
      std::int32_t mCell = 0;
      std::uint32_t mPlace = 0u; // where its entry last was in that array (UpdateBlipPositions); a hint only
    };
    [[nodiscard]] const SBlipIndexValue* LookupBlipIndex(std::uint32_t blipId);
    void IndexBlip(std::uint32_t blipId, std::int32_t cellIndex);
#endif

  public:
    /**
     * Builds one per-blip influence entry at `position`, inserts/updates it in the owning cell lane, and stores the
     * blip-to-cell lookup mapping.
     */
    void InsertEntry(std::uint32_t blipId, const moho::math::Vector3f& position, const RUnitBlueprint* sourceBlueprint);

  private:
    [[nodiscard]] static bool IsInCategory(const EntityCategorySet* category, std::uint32_t categoryBitIndex);

  public:
    /**
     * Removes one blip entry from the owning influence cell and drops the corresponding blip-to-cell index lane. Public
     * because `CAiReconDBImpl::ReconTick` calls it directly on the recon DB's `mIMap` when a blip is retired.
     */
    void RemoveEntry(std::uint32_t blipId);

    CArmyImpl* mArmy;
    std::int32_t mTotal;
    std::int32_t mWidth;
    std::int32_t mHeight;
    std::int32_t mGridSize;
    BlipCellMap mBlipCells;
    fa::vector<InfluenceGrid> mMapEntries;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_ThreatBlipIndex): `mBlipCells` again as a flat table, with each blip's
     * entry node, so a blip's position update finds its entry without walking two trees. Built from the trees on
     * first use and after a load (`mBlipIndexValid`), then kept in step by every change to `mBlipCells`. The trees
     * stay what is saved and walked; tree nodes don't move, so the entry pointers hold until the entry is erased,
     * which always drops the blip's `mBlipCells` record too.
     */
    scfa::core::FlatGenerationMap<SBlipIndexValue> mBlipIndex{8};
    bool mBlipIndexValid = false;
    /**
     * Added in our engine implementation (sim_ThreatZeroCells): 1 for a cell whose per-army threat rows `Update`
     * left all zero; the next `Update` need not clear them again. Only `Update` writes those rows; empty after
     * construction or a load.
     */
    std::vector<std::uint8_t> mCellThreatsZero;
#endif
  };

  /**
   * Added in our engine implementation: see `CInfluenceMap::mBlipIndex`
   * (64-bit).
   */
  extern bool sim_ThreatBlipIndex;
  /**
   * Added in our engine implementation: see `CInfluenceMap::mCellThreatsZero`
   * (64-bit).
   */
  extern bool sim_ThreatZeroCells;
} // namespace moho

// What a sum, a file or a message takes of it is turned word by word (platform/NanSign.h).
template <>
inline constexpr bool platform::kFloatsAlone<moho::SThreat> = true;
