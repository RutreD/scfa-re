// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include "scfa/core/containers/FastVector.h"
#include <cstdint>
#include <memory>

#include <memory>
#include "scfa/core/containers/Rect2.h"
#include "legacy/containers/Vector.h"
#include "moho/sim/CBackgroundTaskControl.h"
#include "lua/LuaObject.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"
#include "moho/sim/SMinMax.h"
#include "moho/math/AxisAlignedBox3.h"
#include "moho/math/Vector2.h"
#include "moho/sim/WaterBodies.h"

namespace moho
{
  class COGrid;
  class CGeomSolid3;

  struct CHeightFieldMinMaxGrid
  {
    SMinMax<std::uint16_t>* data;
    std::int32_t width;
    std::int32_t height;
  };

  struct CHeightFieldI16Grid
  {
    std::int16_t* data;
    std::int32_t width;
    std::int32_t height;
  };

  /**
   * One mip level of the height field. Both grids are owned.
   */
  struct CHeightFieldTier
  {
    CHeightFieldMinMaxGrid data1{};
    CHeightFieldI16Grid data2{};

    CHeightFieldTier() noexcept = default;
    CHeightFieldTier(const CHeightFieldTier& other);
    CHeightFieldTier& operator=(const CHeightFieldTier& other);
    ~CHeightFieldTier();
  };

  struct GeomLine3
  {
    moho::math::Vector3f pos;
    moho::math::Vector3f dir;
    float closest;
    float farthest;
  };

  struct VecDist
  {
    moho::math::Vector3f dir;
    float dist;
  };

  struct CGeomHitResult
  {
    float distance;
    float v1;
  };

  struct CColHitResult : CGeomHitResult
  {
    std::int32_t hitKind; // 1 = terrain, 3 = synthetic plane/water
  };

  /**
   * Intersects parametric segment `line` against `plane` (`{normal, dist}`), returning a NaN vector when the line is
   * parallel to the plane or the hit falls outside `[line.closest, line.farthest]`.
   */
  [[nodiscard]] moho::math::Vector3f
  PlaneIntersection(const GeomLine3& line, const VecDist& plane, CGeomHitResult* outHit);

  /**
   * Added in our engine implementation: a counter every height field changes when its heights, error or tier bounds
   * change (any field, any thread), so a renderer can keep a result derived from them until it moves.
   */
  [[nodiscard]] std::uint64_t HeightFieldRevision() noexcept;

  /**
   * Added in our engine implementation: the same for one field. The sim's own field moves with every crater and
   * flattened foundation, the drawn one only where the player sees it, and a renderer that keys on every field rebuilt
   * whole-map results about twice a second for changes it does not draw.
   */
  class CHeightField;
  [[nodiscard]] std::uint64_t HeightFieldRevision(const CHeightField* field) noexcept;

  class CHeightField
  {
  public:
    /**
     * int width, int height Builds the base height sample grid and allocates tiered min/max + aux subgrids for coarse
     * collision/path queries.
     */
    CHeightField(std::int32_t width, std::int32_t height);

    /**
     * Sample-grid dimensions. No layout impact.
     */
    [[nodiscard]] std::int32_t Width() const noexcept
    {
      return width;
    }
    [[nodiscard]] std::int32_t Height() const noexcept
    {
      return height;
    }

    /**
     * Releases all tier subgrid buffers and base height data. The compiler additionally re-inlined this same release
     * sequence a second time, fused with a trailing `operator delete(this)`.
     */
    ~CHeightField();

    /**
     * int width, int height
     *
     * Allocates `width * height` 16-bit height samples and zero-initializes them.
     */
    void InitField(std::int32_t width, std::int32_t height);

    /**
     * Returns a clamped sample from the base 16-bit height grid.
     */
    [[nodiscard]]
    std::uint16_t GetHeightAt(std::int32_t x, std::int32_t z) const;

    /**
     * Builds the world-space point for integer sample coordinates `(x, z)`. `x` and `z` pass through *unclamped* into
     * the result's X and Z lanes; only the elevation lookup is clamped.
     */
    [[nodiscard]]
    moho::math::Vector3f GetClampedSamplePoint(std::int32_t x, std::int32_t z) const;

    /**
     * int x, int z Returns pointer to the base height-word sample at `(x,z)` without additional bounds checks.
     */
    [[nodiscard]]
    std::uint16_t* GetArrayAt(std::int32_t x, std::int32_t z);

    /**
     * float x, float z
     *
     * Bilinearly samples scaled terrain elevation at world coordinates.
     */
    [[nodiscard]]
    float GetElevation(float x, float z) const;

    /**
     * float x, float z Samples four neighboring elevations around `(x,z)`, builds one terrain gradient normal, and
     * normalizes the output vector.
     */
    [[nodiscard]]
    moho::math::Vector3f GetNormal(float x, float z) const;

    /**
     * Rebuilds terrain error tiers for a changed rectangle with no progress
     * callback handle.
     */
    void UpdateError(scfa::Rect2i rect);

    /**
     * Rebuilds terrain error tiers for a changed rectangle while pumping the
     * background-load progress control path.
     */
    void UpdateError(CBackgroundTaskControl& loadControl, scfa::Rect2i rect);

    /**
     * float scale Scales all 16-bit terrain height samples by `scale` and clamps each result to `[0, 65535]`.
     */
    void Rescale(float scale);

    /**
     * Recomputes tiered min/max bounds for all hierarchy levels touched by the
     * changed base-height rectangle.
     */
    void UpdateBounds(scfa::Rect2i rect);

    /**
     * Writes clamped 16-bit heights into the requested rectangle and refreshes
     * impacted tier bounds.
     */
    void SetElevationRect(const scfa::Rect2i& rect, const float* source);

    /**
     * Copies raw 16-bit source heights into the requested rectangle and refreshes
     * impacted tier bounds.
     */
    void SetElevationRectRaw(const scfa::Rect2i& rect, const std::uint16_t* source, std::int32_t sourceRowStride);

    /**
     * int x, int z, int tier
     *
     * Returns tier-cell min/max heights scaled into world units (`x=min`, `y=max`).
     */
    [[nodiscard]]
    moho::math::Vector2f GetTierBounds(std::int32_t x, std::int32_t z, std::int32_t tier) const;

    /**
     * int tier, int x, int z
     *
     * Returns min/max height word pair for one tier cell (or 2x2 base sample block for tier 0).
     */
    [[nodiscard]]
    SMinMax<std::uint16_t> GetTierBoundsUWord(std::int32_t tier, std::int32_t x, std::int32_t z) const;

    /**
     * int tier, int x, int z
     *
     * Returns tier-grid stored max error at `(x,z)` scaled into world units.
     */
    [[nodiscard]]
    float GetTierMaxError(std::int32_t tier, std::int32_t x, std::int32_t z) const;

    /**
     * int x, int z, int tier
     *
     * Builds clamped world-space AABB for one tier cell with min/max sampled heights.
     */
    [[nodiscard]]
    moho::math::AxisAlignedBox3f GetTierBox(std::int32_t x, std::int32_t z, std::int32_t tier) const;

    /**
     * Computes the current tier count from `mGrids` and returns
     * `GetTierBox(0, 0, tierCount)`.
     */
    [[nodiscard]]
    moho::math::AxisAlignedBox3f GetBounds3D() const;

    /**
     * Computes world-space AABB covering terrain cells intersecting the input
     * convex solid.
     */
    [[nodiscard]]
    moho::math::AxisAlignedBox3f ConvexIntersection(const CGeomSolid3& solid) const;

    /**
     * Clips `[min,max]` segment parameter range to map XY bounds and top-height ceiling.
     */
    [[nodiscard]]
    bool
    ClipSegmentToWorld(const moho::math::Vector3f& pos, const moho::math::Vector3f& dir, float& min, float& max) const;

    /**
     * Intersects segment line with terrain surface and returns hit point or NaN vector.
     */
    [[nodiscard]]
    moho::math::Vector3f Intersection(const GeomLine3& line, CGeomHitResult* res) const;

  private:
    /**
     * Computes per-tier geometric error values for the affected region and
     * propagates conservative maxima upward through higher tiers.
     */
    void UpdateError(
      CBackgroundTaskControl& loadControl,
      std::int32_t x0,
      std::int32_t z0,
      std::int32_t x1,
      std::int32_t z1
    );

    /**
     * Walks a clipped line segment through terrain cells/subgrids and resolves
     * the first terrain-triangle intersection distance.
     */
    [[nodiscard]]
    bool DoIntersection(
      const moho::math::Vector3f& pos,
      const moho::math::Vector3f& dir,
      float start,
      float end,
      CGeomHitResult* res
    ) const;

    /**
     * Tests line chunk against the lower-left terrain triangle in cell `(x,z)`.
     */
    [[nodiscard]]
    bool DoIntersectionLL(
      const moho::math::Vector3f& pos,
      const moho::math::Vector3f& dir,
      const moho::math::Vector3f& p1,
      const moho::math::Vector3f& p2,
      std::int32_t x,
      std::int32_t z,
      float def,
      CGeomHitResult* res
    ) const;

    /**
     * Tests line chunk against the upper-right terrain triangle in cell `(x,z)`.
     */
    [[nodiscard]]
    bool DoIntersectionUR(
      const moho::math::Vector3f& pos,
      const moho::math::Vector3f& dir,
      const moho::math::Vector3f& p1,
      const moho::math::Vector3f& p2,
      std::int32_t x,
      std::int32_t z,
      float def,
      CGeomHitResult* res
    ) const;

  public:
    std::uint16_t* data;
    std::int32_t width;
    std::int32_t height;
    fa::vector<CHeightFieldTier> mGrids;
  };

  /**
   * Samples terrain elevation through the shared-pointer wrapper.
   */
  [[nodiscard]] float GetHeightFieldElevation(const std::shared_ptr<CHeightField>& heightField, float x, float z);

  /**
   * The 256 terrain-type Lua objects, held inline behind the usual
   * `{start, end, capacity, originalVec}` head. Built by
   * `ConstructTerrainTypes` and `InitTerrainTypes`, torn down by `~STIMap`.
   */
  struct TerrainTypes
  {
    scfa::fastvector_n<LuaPlus::LuaObject, 0x100> ttvec;
  };

  struct TerrainTypeGrid
  {
    std::uint8_t* data;
    std::int32_t width;
    std::int32_t height;
  };

  class STIMap
  {
  public:
    /**
     * unsigned int width, unsigned int height Initializes playable rect, terrain type bytes, water defaults, and
     * allocates a new `CHeightField` backing store.
     */
    STIMap(std::uint32_t width, std::uint32_t height);

    /**
     * Creates a new map container from another map's dimensions/height data.
     */
    explicit STIMap(STIMap* src);

    /**
     * Releases terrain type bytes and Lua terrain type entries.
     */
    ~STIMap();

    /**
     * Clamps the input playable rect to height-field bounds and stores it if non-empty.
     */
    bool SetPlayableMapRect(const scfa::Rect2i& rect);

    /**
     * unsigned int x, unsigned int z, unsigned char type
     *
     * Writes terrain type byte for one map cell when inside valid map bounds.
     */
    void SetTerrainType(std::uint32_t x, std::uint32_t z, std::uint8_t type);

    /**
     * Writes the terrain type of every cell of `rect` that lies on the map.
     */
    void SetTerrainTypeRect(const scfa::Rect2i& rect, std::uint8_t type);

    /**
     * Loads `/lua/TerrainTypes.lua`, fills 256 terrain-type Lua entries, and
     * updates per-type blocking flags.
     */
    void LoadTerrainTypes(LuaPlus::LuaState* state);

    /**
     * unsigned int z, unsigned int x
     *
     * Returns whether terrain cell `(x,z)` is blocked by map terrain-type flags.
     */
    [[nodiscard]]
    bool IsBlockingTerrain(std::uint32_t z, std::uint32_t x) const;

    /**
     * Computes terrain/water/slope occupancy caps for one footprint origin.
     */
    [[nodiscard]]
    EOccupancyCaps OccupancyCapsOfFootprintAt(const SOCellPos& pos, const SFootprint& footprint) const;

    /**
     * unsigned int x, unsigned int z
     *
     * Returns the Lua terrain-type descriptor for the sampled terrain byte.
     */
    [[nodiscard]]
    LuaPlus::LuaObject GetTerrainType(std::uint32_t x, std::uint32_t z) const;

    /**
     * unsigned char typeIndex
     *
     * Returns the Lua terrain-type descriptor by raw type index.
     */
    [[nodiscard]]
    LuaPlus::LuaObject GetTerrainType(std::uint8_t typeIndex) const;

    /**
     * float x, float z
     *
     * Reads optional `HeightOffset` from the sampled terrain-type Lua table.
     */
    [[nodiscard]]
    float GetTerrainTypeOffset(float x, float z) const;

    /**
     * Forwards terrain-normal sampling to the height-field normal helper.
     */
    [[nodiscard]]
    moho::math::Vector3f GetTerrainNormal(float x, float z) const;

    /**
     * Returns map world bounds from the coarsest height tier and lifts top Y to water level when enabled.
     */
    [[nodiscard]]
    moho::math::AxisAlignedBox3f GetBounds3D() const;

    /**
     * Intersects segment against terrain/water surface and returns hit point.
     */
    [[nodiscard]]
    moho::math::Vector3f SurfaceIntersection(const GeomLine3& line, CColHitResult* res) const;

    /**
     * Returns whether terrain elevation at `position` is above the active
     * water plane (or above `-10000.0f` when water is disabled).
     */
    [[nodiscard]]
    bool AboveWater(const moho::math::Vector3f& position) const;

    /**
     * Truncates world-space `x/z` to ints and checks they lie inside
     * `mPlayableRect` using `[min,max)` bounds.
     */
    [[nodiscard]]
    bool IsPlayable(const moho::math::Vector3f& position) const;

    /**
     * Samples terrain elevation at world `(x,z)` and applies map water-floor
     * clamping when water is enabled.
     */
    [[nodiscard]]
    float GetSurface(float x, float z) const;

    /**
     * Returns max(terrain elevation, water elevation when water is enabled).
     */
    [[nodiscard]]
    float GetSurface(const moho::math::Vector3f& position) const;

    /**
     * Samples terrain elevation ahead of air movement using tiered min/max
     * bounds for long lookahead distances, then applies water-floor rules.
     */
    [[nodiscard]]
    float LookAheadForMaxTerrain(const moho::math::Vector3f& position, bool flyInWater, float lookahead) const;

    /**
     * Returns whether a circle at `position` with `border` radius fits either
     * the whole terrain bounds or the playable-rect bounds.
     */
    [[nodiscard]]
    bool IsWithin(const moho::math::Vector3f& position, float border, bool wholeMap) const;

    /**
     * Copies this map's shared height-field ownership lane into
     * `outHeightField`.
     */
    void GetHeightField(std::shared_ptr<CHeightField>& outHeightField) const;

    [[nodiscard]] CHeightField* GetHeightField() const noexcept;
    /**
     * Clamps one cell coordinate pair to the heightfield extents, returns scaled terrain elevation, and applies map
     * water-floor clamping when water is enabled.
     */
    [[nodiscard]] float GetElevation(std::int32_t x, std::int32_t z) const;
    [[nodiscard]] bool IsWaterEnabled() const noexcept;
    [[nodiscard]] float GetWaterElevation() const noexcept;

    /**
     * Added in our engine implementation (.plans/water-levels/PLAN.md): the water level at world `(x, z)`: a water
     * body's where one is, else the sea's, else `kWaterBodyNoWater`.
     */
    [[nodiscard]] float GetWaterElevationAt(
      float x,
      float z
    ) const noexcept
    {
      const float sea = mWaterEnabled != 0u ? mWaterElevation : kWaterBodyNoWater;
      return mWaterBodies ? mWaterBodies->LevelAt(x, z, sea) : sea;
    }

    /**
     * The same at height-field vertex `(x, z)`, for the occupancy checks.
     */
    [[nodiscard]] float GetWaterElevationAtVertex(
      std::int32_t x,
      std::int32_t z
    ) const noexcept
    {
      const float sea = mWaterEnabled != 0u ? mWaterElevation : kWaterBodyNoWater;
      return mWaterBodies ? mWaterBodies->LevelOfVertex(x, z, sea) : sea;
    }

    /**
     * Added in our engine implementation: whether the map has water bodies in
     * this session.
     */
    [[nodiscard]] bool HasWaterBodies() const noexcept
    {
      return mWaterBodies != nullptr;
    }

    /**
     * Added in our engine implementation: fills the water bodies `scenarioInfo.WaterBodies` describes over this map's
     * height field, when the session has `EScfaSimFix::WaterBodies` on; otherwise, or when the map describes none.
     */
    void InstallWaterBodies(const LuaPlus::LuaObject& scenarioInfo);

  private:
    /**
     * Added in our engine implementation: `SurfaceIntersection` with water
     * bodies (STIMap.cpp).
     */
    [[nodiscard]] moho::math::Vector3f
    SurfaceIntersectionWithWaterBodies(const GeomLine3& line, CColHitResult* res) const;

  public:
    /**
     * Stores one raw water-enabled byte flag (`mWaterEnabled`).
     */
    STIMap* SetWaterEnabledRaw(std::uint8_t enabled) noexcept;
    /**
     * Stores one water-elevation float lane.
     */
    STIMap* SetWaterElevation(float elevation) noexcept;
    /**
     * Stores one deep-water elevation float lane.
     */
    STIMap* SetWaterElevationDeep(float elevation) noexcept;
    /**
     * Stores one abyss-water elevation float lane.
     */
    STIMap* SetWaterElevationAbyss(float elevation) noexcept;

  public:
    std::shared_ptr<CHeightField> mHeightField;
    scfa::Rect2i mPlayableRect;
    TerrainTypes mTerrainTypes;
    TerrainTypeGrid mTerrainType;
    std::uint8_t mBlocking[0x100];
    /**
     * Added in our engine implementation: moves when a cell's terrain type changes, or which types block.
     */
    std::uint32_t mTerrainTypeRevision = 0u;
    std::uint8_t mWaterEnabled;
    float mWaterElevation;
    float mWaterElevationDeep;
    float mWaterElevationAbyss;

    /**
     * Added in our engine implementation: the map's water bodies (`CWaterBodies`,
     * .plans/water-levels/PLAN.md), null unless the session has them on and the
     * map describes some.
     */
    std::unique_ptr<CWaterBodies> mWaterBodies;
  };

  /**
   * Computes dynamic occupancy caps for multi-cell footprints using terrain,
   * blocking-map, depth, and slope checks.
   */
  [[nodiscard]]
  EOccupancyCaps OCCUPY_MobileCheck(const SFootprint& footprint, const STIMap& map, const SOCellPos& pos);

  /**
   * Applies single-cell occupancy filtering against terrain/water occupation bitmaps.
   */
  [[nodiscard]]
  EOccupancyCaps
  OCCUPY_Filter(const SFootprint& footprint, const COGrid& grid, const SOCellPos& pos, EOccupancyCaps occupancyCaps);

  /**
   * Added in our engine implementation (sim_PathOccupancyRows): the cells on which `OCCUPY_Filter` with `OC_ANY`
   * leaves a footprint no layer, as bits, for `count` cells (at most 32) of each of `rows` rows from (`x`, `z`).
   */
  void OCCUPY_ClosedCells(
    const SFootprint& footprint,
    const COGrid& grid,
    int x,
    int z,
    std::uint32_t count,
    std::uint32_t rows,
    std::uint32_t* closed
  );

  /**
   * Returns occupancy-fit caps for a footprint at one origin using mobile
   * terrain checks plus terrain/water occupation bit arrays.
   */
  [[nodiscard]]
  EOccupancyCaps OCCUPY_FootprintFits(
    const COGrid& grid,
    const SOCellPos& pos,
    const SFootprint& footprint,
    EOccupancyCaps occupancyCaps
  );

  /**
   * Computes mobile occupancy caps for hover/amphibious motion at one footprint
   * origin and then resolves final fit caps through `OCCUPY_FootprintFits`.
   */
  [[nodiscard]]
  EOccupancyCaps OCCUPY_HoverFootprintFits(
    const SOCellPos& pos,
    const COGrid& grid,
    const SFootprint& footprint,
    EOccupancyCaps occupancyCaps
  );

  struct RUnitBlueprint;
  struct SOccupationResult;
  class ISimResources;
  struct SCoordsVec2;

  /**
   * Scans every cell in `rect`, records min/max elevation, writes them to `*outMinHeight`/`*outMaxHeight`, and returns
   * whether the range fits within `blueprint.Physics.MaxGroundVariation`.
   */
  [[nodiscard]]
  bool OCCUPY_CheckAreaFlatness(
    const scfa::Rect2f& rect,
    const RUnitBlueprint& blueprint,
    const STIMap& map,
    float* outMinHeight,
    float* outMaxHeight
  );

  /**
   * `FlattenSkirt`-mode flatness check: walks only the 1-cell-wider perimeter of `rect`, finds min/max elevation,
   * writes them to the out params.
   */
  [[nodiscard]]
  bool OCCUPY_CheckEdgeFlatness(
    const scfa::Rect2f& rect,
    const RUnitBlueprint& blueprint,
    const STIMap& map,
    float* outMinHeight,
    float* outMaxHeight
  );

  /**
   * Resolves whether `blueprint` can be placed at `worldPos` and fills `dest` with the chosen world-center position
   * plus the remaining layer bitmask that still passes every check (mobile snapping, flatness, water-depth,.
   */
  [[nodiscard]]
  bool OCCUPY_Check(
    STIMap& map,
    const RUnitBlueprint& blueprint,
    const SCoordsVec2& worldPos,
    ISimResources& resources,
    SOccupationResult& dest
  );

  /**
   * Full placement check for `blueprint` at `pos` on `grid`.
   */
  [[nodiscard]]
  bool
  func_LocationIsFree(const RUnitBlueprint& blueprint, COGrid& grid, const SCoordsVec2& pos, SOccupationResult& dest);
} // namespace moho
