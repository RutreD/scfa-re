// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "STIMap.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

#include "moho/collision/CGeomSolid3.h"
#include "legacy/math/X87Math.h"
#include "moho/entity/Entity.h"
#include "moho/math/Vector3f.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/resource/CSimResources.h"
#include "moho/resource/ISimResources.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/FootprintFits.h"
#include "moho/sim/GridTraversalLine.h"
#include "moho/sim/GroundView.h"
#include "moho/sim/HeightInterpolation.h"
#include "moho/sim/WldSessionInfo.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/sim/Sim.h"
#include "moho/misc/StartupHelpers.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaTableIterator.h"
#include "moho/console/CConCommand.h"
#include "moho/unit/UnitTickStamps.h"
#include "platform/NanSign.h"

#if SCFA_ARCH_X64
#include <emmintrin.h>
#endif

namespace moho
{
  bool map_HeightErrorWide = true;
  bool map_FieldRevisions = true;

  /**
   * Added in our engine implementation: see HeightFieldRevision(field).
   */
  TConVar<bool> gTConVar_map_FieldRevisions(
    "map_FieldRevisions",
    "Results the renderer keeps from the terrain's heights are rebuilt when the drawn heights change (1, the default), "
    "or when any copy of them does, the simulation's included (0).",
    &map_FieldRevisions
  );

  /**
   * Added in our engine implementation: see MaxPlaneDistance.
   */
  TConVar<bool> gTConVar_map_HeightErrorWide(
    "map_HeightErrorWide",
    "x64: the terrain's detail levels are recomputed four samples at a time after the ground changes (1, the default), "
    "or one at a time (0). The same numbers either way.",
    &map_HeightErrorWide
  );
} // namespace moho

namespace
{
  /**
   * The inline block the shipped `fastvector_n` carries for terrain types.
   */
  constexpr std::size_t kTerrainTypeCount = 0x100u;

  /**
   * Shrinks terrain-type Lua-object vector tail to `newFinish`.
   */
  void ShrinkTerrainTypesTail(
    moho::TerrainTypes& terrainTypes,
    LuaPlus::LuaObject* newFinish
  )
  {
    auto& terrainVec = terrainTypes.ttvec;
    if (terrainVec.begin() == nullptr) {
      return;
    }

    if (newFinish < terrainVec.begin()) {
      newFinish = terrainVec.begin();
    }
    if (newFinish > terrainVec.end()) {
      newFinish = terrainVec.end();
    }

    terrainVec.resize(static_cast<std::size_t>(newFinish - terrainVec.begin()));
  }

  void ReserveTerrainTypes(
    moho::TerrainTypes& terrainTypes,
    const std::size_t newCapacity
  )
  {
    auto& terrainVec = terrainTypes.ttvec;
    const std::size_t currentSize = terrainVec.Size();
    if (newCapacity <= terrainVec.Capacity()) {
      return;
    }

    (void)currentSize;
    terrainVec.Reserve(newCapacity);
  }

  /**
   * Resizes terrain-type Lua-object storage and fills newly-created slots from `fillValue`.
   */
  void ConstructTerrainTypes(
    moho::TerrainTypes& terrainTypes,
    const std::uint32_t targetSize,
    const LuaPlus::LuaObject& fillValue
  )
  {
    auto& terrainVec = terrainTypes.ttvec;
    const std::size_t currentSize = terrainVec.Size();
    if (targetSize < currentSize) {
      ShrinkTerrainTypesTail(terrainTypes, terrainVec.begin() + targetSize);
      return;
    }

    if (targetSize == currentSize) {
      return;
    }

    if (targetSize > terrainVec.Capacity()) {
      ReserveTerrainTypes(terrainTypes, targetSize);
    }

    terrainVec.resize(targetSize, fillValue);
  }

  /**
   * Initializes terrain-type storage to inline buffer mode.
   */
  void InitTerrainTypes(
    moho::TerrainTypes& terrainTypes
  )
  {
    terrainTypes.ttvec.ResetStorageToInline();
  }

  void DestroyTerrainTypes(
    moho::TerrainTypes& terrainTypes
  )
  {
    terrainTypes.ttvec.resize(0u);
    terrainTypes.ttvec.ResetStorageToInline();
  }

  /**
   * Deep-copies raw terrain type byte grid.
   */
  void CopyTerrainTypeGrid(
    const moho::TerrainTypeGrid& src,
    moho::TerrainTypeGrid& dst
  )
  {
    dst.width = src.width;
    dst.height = src.height;

    const std::size_t byteCount = static_cast<std::size_t>(src.width) * static_cast<std::size_t>(src.height);
    dst.data = byteCount != 0u ? new std::uint8_t[byteCount] : nullptr;
    for (std::size_t i = 0; i < byteCount; ++i) {
      dst.data[i] = src.data[i];
    }
  }

  /**
   * Initializes one `SMinMax<uint16_t>` entry to {0,0}.
   */
  void InitMinMaxEntry(
    moho::SMinMax<std::uint16_t>& entry
  )
  {
    entry.min = 0u;
    entry.max = 0u;
  }

  /**
   * Allocates min/max tier grid and zero-initializes each pair.
   */
  void CreateMinMaxGridData(
    moho::CHeightFieldMinMaxGrid& grid,
    const std::int32_t width,
    const std::int32_t height
  )
  {
    grid.width = width;
    grid.height = height;

    const std::size_t sampleCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    grid.data = sampleCount != 0u ? new moho::SMinMax<std::uint16_t>[sampleCount] : nullptr;
    for (std::size_t i = 0; i < sampleCount; ++i) {
      InitMinMaxEntry(grid.data[i]);
    }
  }

  [[nodiscard]] std::int32_t ClampIndex(
    const std::int32_t value,
    const std::int32_t limitInclusive
  ) noexcept
  {
    if (limitInclusive <= 0) {
      return 0;
    }

    if (value < 0) {
      return 0;
    }
    if (value >= limitInclusive) {
      return limitInclusive;
    }
    return value;
  }

  /**
   * Reallocates one min/max grid backing store for the requested dimensions.
   */
  void ResetMinMaxGrid(
    moho::CHeightFieldMinMaxGrid& grid,
    const std::int32_t width,
    const std::int32_t height
  )
  {
    delete[] grid.data;
    grid.data = nullptr;
    CreateMinMaxGridData(grid, width, height);
  }

  /**
   * Returns min/max grid width lane.
   */
  [[nodiscard]] std::int32_t MinMaxGridWidth(
    const moho::CHeightFieldMinMaxGrid& grid
  ) noexcept
  {
    return grid.width;
  }

  /**
   * Returns min/max grid height lane.
   */
  [[nodiscard]] std::int32_t MinMaxGridHeight(
    const moho::CHeightFieldMinMaxGrid& grid
  ) noexcept
  {
    return grid.height;
  }

  /**
   * Copies one min/max entry at `(x,z)` into `outValue` without clamping.
   */
  void CopyMinMaxGridCell(
    moho::SMinMax<std::uint16_t>& outValue,
    const moho::CHeightFieldMinMaxGrid& grid,
    const std::int32_t x,
    const std::int32_t z
  ) noexcept
  {
    outValue = grid.data[x + z * grid.width];
  }

  /**
   * Clamps `(x,z)` to bounds and copies one min/max entry into `outValue`.
   */
  void CopyClampedMinMaxGridCell(
    moho::SMinMax<std::uint16_t>& outValue,
    const moho::CHeightFieldMinMaxGrid& grid,
    const std::int32_t x,
    const std::int32_t z
  ) noexcept
  {
    const std::int32_t clampedX = ClampIndex(x, MinMaxGridWidth(grid) - 1);
    const std::int32_t clampedZ = ClampIndex(z, MinMaxGridHeight(grid) - 1);
    CopyMinMaxGridCell(outValue, grid, clampedX, clampedZ);
  }

  /**
   * Sets 16-bit grid dimensions and allocates `width * height` word storage.
   */
  [[nodiscard]] std::int16_t* AllocateHeightWordGrid(
    moho::CHeightFieldI16Grid& grid,
    const std::int32_t width,
    const std::int32_t height
  )
  {
    grid.width = width;
    grid.height = height;
    const std::size_t sampleCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    grid.data = sampleCount != 0u ? new std::int16_t[sampleCount] : nullptr;
    return grid.data;
  }

  /**
   * Reallocates one 16-bit height-word grid for the requested dimensions.
   */
  std::int16_t* ResetHeightWordGrid(
    moho::CHeightFieldI16Grid& grid,
    const std::int32_t width,
    const std::int32_t height
  )
  {
    delete[] grid.data;
    grid.data = nullptr;
    return AllocateHeightWordGrid(grid, width, height);
  }

  /**
   * Returns raw 16-bit height-word data pointer lane.
   */
  [[nodiscard]] std::uint16_t* GetHeightWordDataVariant1(
    moho::CHeightField& field
  ) noexcept
  {
    return field.data;
  }

  using HeightFieldTierVector = fa::vector<moho::CHeightFieldTier>;

  [[nodiscard]] std::size_t MinMaxGridSampleCount(
    const moho::CHeightFieldMinMaxGrid& grid
  ) noexcept
  {
    if (grid.width <= 0 || grid.height <= 0) {
      return 0u;
    }
    return static_cast<std::size_t>(grid.width) * static_cast<std::size_t>(grid.height);
  }

  [[nodiscard]] std::size_t HeightWordGridSampleCount(
    const moho::CHeightFieldI16Grid& grid
  ) noexcept
  {
    if (grid.width <= 0 || grid.height <= 0) {
      return 0u;
    }
    return static_cast<std::size_t>(grid.width) * static_cast<std::size_t>(grid.height);
  }

  void CopyMinMaxGridDeep(
    const moho::CHeightFieldMinMaxGrid& src,
    moho::CHeightFieldMinMaxGrid& dst
  )
  {
    dst.width = src.width;
    dst.height = src.height;

    const std::size_t count = MinMaxGridSampleCount(src);
    if (count == 0u || src.data == nullptr) {
      dst.data = nullptr;
      return;
    }

    dst.data = new moho::SMinMax<std::uint16_t>[count];
    for (std::size_t i = 0; i < count; ++i) {
      dst.data[i] = src.data[i];
    }
  }

  void CopyHeightWordGridDeep(
    const moho::CHeightFieldI16Grid& src,
    moho::CHeightFieldI16Grid& dst
  )
  {
    dst.width = src.width;
    dst.height = src.height;

    const std::size_t count = HeightWordGridSampleCount(src);
    if (count == 0u || src.data == nullptr) {
      dst.data = nullptr;
      return;
    }

    dst.data = new std::int16_t[count];
    for (std::size_t i = 0; i < count; ++i) {
      dst.data[i] = src.data[i];
    }
  }

  /**
   * Stores `{min,max}` word pair and returns the destination slot.
   */
  moho::SMinMax<std::uint16_t>* StoreMinMaxWordPair(
    moho::SMinMax<std::uint16_t>& outValue,
    const std::uint16_t maxValue,
    const std::uint16_t minValue
  ) noexcept
  {
    outValue.min = minValue;
    outValue.max = maxValue;
    return &outValue;
  }

  /**
   * Stores `(x,y)` float pair and returns the destination slot.
   */
  moho::math::Vector2f* StoreVec2fPair(
    moho::math::Vector2f& outValue,
    const float x,
    const float y
  ) noexcept
  {
    outValue.x = x;
    outValue.y = y;
    return &outValue;
  }

  [[nodiscard]] moho::math::Vector3f PointOnLine(
    const moho::GeomLine3& line,
    const float t
  ) noexcept
  {
    return {line.pos.x + line.dir.x * t, line.pos.y + line.dir.y * t, line.pos.z + line.dir.z * t};
  }

  constexpr float kHeightWordScale = 0.0078125f;
  constexpr float kNoWaterElevation = -10000.0f;

  [[nodiscard]] constexpr std::uint8_t OccupancyMask(
    const moho::EOccupancyCaps caps
  ) noexcept
  {
    return std::to_underlying(caps);
  }

  [[nodiscard]] constexpr moho::EOccupancyCaps ToOccupancyCaps(
    const std::uint8_t mask
  ) noexcept
  {
    return static_cast<moho::EOccupancyCaps>(mask);
  }

  constexpr std::uint8_t kOccLand = std::to_underlying(moho::EOccupancyCaps::OC_LAND);
  constexpr std::uint8_t kOccSeabed = std::to_underlying(moho::EOccupancyCaps::OC_SEABED);
  constexpr std::uint8_t kOccSub = std::to_underlying(moho::EOccupancyCaps::OC_SUB);
  constexpr std::uint8_t kOccWater = std::to_underlying(moho::EOccupancyCaps::OC_WATER);
  constexpr std::uint8_t kOccLandSeabed = static_cast<std::uint8_t>(kOccLand | kOccSeabed);
  constexpr std::uint8_t kOccWaterSubSeabed = static_cast<std::uint8_t>(kOccWater | kOccSub | kOccSeabed);

  [[nodiscard]] constexpr std::uint8_t RemoveCaps(
    const std::uint8_t mask,
    const std::uint8_t bitsToClear
  ) noexcept
  {
    return static_cast<std::uint8_t>(mask & static_cast<std::uint8_t>(~bitsToClear));
  }

  /**
   * Added in our engine implementation (water bodies): the shallowest and deepest water over
   * a block of vertices.
   */
  struct WaterDepthRange
  {
    float minDepth;
    float maxDepth;
  };

  /**
   * Added in our engine implementation (water bodies): water level minus terrain over vertices
   * `[x0, x0 + sizeX] x [z0, z0 + sizeZ]`, each vertex under its own level.
   */
  [[nodiscard]] WaterDepthRange WaterDepthUnder(
    const moho::STIMap& map,
    const std::int32_t x0,
    const std::int32_t z0,
    const std::int32_t sizeX,
    const std::int32_t sizeZ
  ) noexcept
  {
    const moho::CHeightField* const field = map.mHeightField.get();
    WaterDepthRange range{std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest()};
    for (std::int32_t z = z0; z <= z0 + sizeZ; ++z) {
      const std::size_t row = static_cast<std::size_t>(z) * static_cast<std::size_t>(field->width);
      for (std::int32_t x = x0; x <= x0 + sizeX; ++x) {
        const float terrain = static_cast<float>(field->data[row + static_cast<std::size_t>(x)]) * kHeightWordScale;
        const float depth = map.GetWaterElevationAtVertex(x, z) - terrain;
        range.minDepth = std::min(range.minDepth, depth);
        range.maxDepth = std::max(range.maxDepth, depth);
      }
    }
    return range;
  }

  [[nodiscard]] std::uint8_t ApplyWaterDepthRange(
    std::uint8_t capsMask,
    const moho::SFootprint& footprint,
    const WaterDepthRange& depth
  ) noexcept
  {
    if (footprint.mMinWaterDepth > depth.minDepth) {
      capsMask = RemoveCaps(capsMask, kOccWaterSubSeabed);
    }
    if (depth.maxDepth > footprint.mMaxWaterDepth) {
      capsMask = RemoveCaps(capsMask, kOccLandSeabed);
    }
    return capsMask;
  }

  /**
   * Added in our engine implementation (rivers): whether the cells `[x0, x1) x [z0, z1)` of a footprint include a fall
   * of a river.
   */
  [[nodiscard]] bool FootprintTouchesFall(
    const moho::CWaterBodies& bodies,
    const std::int32_t x0,
    const std::int32_t z0,
    const std::int32_t x1,
    const std::int32_t z1
  ) noexcept
  {
    if (!bodies.HasFalls()) {
      return false;
    }
    for (std::int32_t z = z0; z < z1; ++z) {
      for (std::int32_t x = x0; x < x1; ++x) {
        if (bodies.IsFallCell(x, z)) {
          return true;
        }
      }
    }
    return false;
  }

  [[nodiscard]] std::uint16_t ClampWordFromFloat(
    float value
  ) noexcept
  {
    if (value >= 65535.0f) {
      value = 65535.0f;
    }
    if (value < 0.0f) {
      value = 0.0f;
    }
    return static_cast<std::uint16_t>(value);
  }

  [[nodiscard]] std::uint16_t SampleHeightWord(
    const moho::CHeightField& field,
    const std::int32_t x,
    const std::int32_t z
  ) noexcept
  {
    const std::int32_t sampleX = ClampIndex(x, field.width - 1);
    const std::int32_t sampleZ = ClampIndex(z, field.height - 1);
    return static_cast<std::uint16_t>(field.data[sampleX + sampleZ * field.width]);
  }

  /**
   * Computes normalized cross product `lhs x rhs` into `outNormal`.
   */
  moho::math::Vector3f* NormalizeCrossProduct(
    const moho::math::Vector3f& lhs,
    moho::math::Vector3f& outNormal,
    const moho::math::Vector3f& rhs
  ) noexcept
  {
    outNormal.x = lhs.y * rhs.z - lhs.z * rhs.y;
    outNormal.y = lhs.z * rhs.x - lhs.x * rhs.z;
    outNormal.z = lhs.x * rhs.y - lhs.y * rhs.x;
    moho::math::Vector3f::Normalize(&outNormal);
    return &outNormal;
  }

  /**
   * Builds one normalized plane `{dir,dist}` from anchor point `p0` and
   * triangle edge points `p1`/`p2`.
   */
  moho::VecDist* BuildNormalizedPlaneFromAnchor(
    const moho::math::Vector3f& p1,
    const moho::math::Vector3f& p2,
    moho::VecDist& outPlane,
    const moho::math::Vector3f& p0
  ) noexcept
  {
    const moho::math::Vector3f edge1{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
    const moho::math::Vector3f edge2{p2.x - p0.x, p2.y - p0.y, p2.z - p0.z};
    moho::math::Vector3f normal{};
    (void)NormalizeCrossProduct(edge1, normal, edge2);

    outPlane.dir = normal;
    outPlane.dist = ((normal.z * p0.z) + (normal.x * p0.x)) + (normal.y * p0.y);
    return &outPlane;
  }

  struct PlaneEquation
  {
    moho::math::Vector3f normal;
    float distance;
  };

  [[nodiscard]] PlaneEquation BuildPlane(
    const moho::math::Vector3f& p0,
    const moho::math::Vector3f& p1,
    const moho::math::Vector3f& p2
  ) noexcept
  {
    moho::VecDist plane{};
    (void)BuildNormalizedPlaneFromAnchor(p1, p2, plane, p0);
    return {plane.dir, plane.dist};
  }

  [[nodiscard]] float PlaneDistanceAbs(
    const PlaneEquation& plane,
    const float x,
    const float y,
    const float z
  ) noexcept
  {
    const float signedDistance = plane.normal.x * x + plane.normal.y * y + plane.normal.z * z - plane.distance;
    return platform::Abs(signedDistance);
  }

  void TickLoadingProgress(
    moho::CBackgroundTaskControl* const loadControl
  )
  {
    if (loadControl && loadControl->mHandle) {
      loadControl->mHandle->UpdateLoadingProgress();
    }
  }

#if SCFA_ARCH_X64 // math/simd#intrinsics-beside-the-owner
  /**
   * The largest plane distance of the samples `x0..x1` of a row, at least `best`: four at a time, each with
   * PlaneDistanceAbs's operations in its order, so the result has the same bits.
   *
   * GUARDED(sim-parity): intrinsics of one processor stand beside moho::math::simd.
   * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/simd.md#intrinsics-beside-the-owner
   * - **Differs:** SSE2 on x86-64, the scalar loop elsewhere.
   * - **Right:** the scalar loop's bits.
   * - **Use:** moho::math::simd
   * - **Never:** _mm_ functions in one more place.
   * - **Test:** MathTypes.TheTerrainsErrorHasOneResult, MathTypes.AMatrixProductIsItsSumsInOrder,
   *   MathTypes.FourBonesMoveAsEachAlone
   */
  [[nodiscard]] float MaxPlaneDistance(
    const std::uint16_t* const samples,
    const std::int32_t x0,
    const std::int32_t x1,
    const PlaneEquation& plane,
    const std::int32_t row,
    float best
  ) noexcept
  {
    const __m128 normalX = _mm_set1_ps(plane.normal.x);
    const __m128 normalY = _mm_set1_ps(plane.normal.y);
    const __m128 planeZ = _mm_set1_ps(plane.normal.z * static_cast<float>(row));
    const __m128 planeDistance = _mm_set1_ps(plane.distance);
    const __m128 scale = _mm_set1_ps(kHeightWordScale);
    const __m128 signBit = _mm_set1_ps(-0.0f);
    __m128 bestWide = _mm_set1_ps(best);
    std::int32_t x = x0;
    for (; x + 3 <= x1; x += 4) {
      const __m128i words = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(samples + x));
      const __m128 height = _mm_mul_ps(_mm_cvtepi32_ps(_mm_unpacklo_epi16(words, _mm_setzero_si128())), scale);
      const __m128 column = _mm_cvtepi32_ps(_mm_setr_epi32(x, x + 1, x + 2, x + 3));
      const __m128 sum = _mm_add_ps(_mm_mul_ps(normalX, column), _mm_mul_ps(normalY, height));
      const __m128 distance = _mm_andnot_ps(signBit, _mm_sub_ps(_mm_add_ps(sum, planeZ), planeDistance));
      bestWide = _mm_max_ps(distance, bestWide); // keeps the best for a NaN distance, as the comparison does
    }
    alignas(16) float lanes[4];
    _mm_store_ps(lanes, bestWide);
    for (const float lane : lanes) {
      if (lane > best) {
        best = lane;
      }
    }
    for (; x <= x1; ++x) {
      const float height = static_cast<float>(samples[x]) * kHeightWordScale;
      const float distance = PlaneDistanceAbs(plane, static_cast<float>(x), height, static_cast<float>(row));
      if (distance > best) {
        best = distance;
      }
    }
    return best;
  }
#endif

  void UpdateErrorKernel(
    moho::CHeightField& field,
    moho::CBackgroundTaskControl* const loadControl,
    std::int32_t minX,
    std::int32_t minZ,
    std::int32_t maxX,
    std::int32_t maxZ
  )
  {
    if (!field.data || !field.mGrids.begin()) {
      return;
    }

    const std::int32_t tierCount = static_cast<std::int32_t>(field.mGrids.end() - field.mGrids.begin());
    if (tierCount <= 0) {
      return;
    }
#if SCFA_ARCH_X64
    const bool wide = moho::map_HeightErrorWide;
#endif

    for (std::int32_t tier = 1; tier <= tierCount; ++tier) {
      minX >>= 1;
      maxX = (maxX + 1) >> 1;
      minZ >>= 1;
      maxZ = (maxZ + 1) >> 1;

      moho::CHeightFieldTier& outTier = field.mGrids[static_cast<std::size_t>(tier - 1)];
      for (std::int32_t gridZ = minZ; gridZ < maxZ; ++gridZ) {
        TickLoadingProgress(loadControl);

        for (std::int32_t gridX = minX; gridX < maxX; ++gridX) {
          const std::int32_t clampedX0 = ClampIndex(gridX << tier, field.width - 1);
          const std::int32_t clampedX1 = ClampIndex((gridX + 1) << tier, field.width - 1);
          const std::int32_t clampedZ0 = ClampIndex(gridZ << tier, field.height - 1);
          const std::int32_t clampedZ1 = ClampIndex((gridZ + 1) << tier, field.height - 1);

          const float h00 = static_cast<float>(SampleHeightWord(field, clampedX0, clampedZ0)) * kHeightWordScale;
          const float h10 = static_cast<float>(SampleHeightWord(field, clampedX1, clampedZ0)) * kHeightWordScale;
          const float h11 = static_cast<float>(SampleHeightWord(field, clampedX1, clampedZ1)) * kHeightWordScale;
          const float h01 = static_cast<float>(SampleHeightWord(field, clampedX0, clampedZ1)) * kHeightWordScale;

          const float fx0 = static_cast<float>(clampedX0);
          const float fx1 = static_cast<float>(clampedX1);
          const float fz0 = static_cast<float>(clampedZ0);
          const float fz1 = static_cast<float>(clampedZ1);

          const moho::math::Vector3f p00{fx0, h00, fz0};
          const moho::math::Vector3f p10{fx1, h10, fz0};
          const moho::math::Vector3f p11{fx1, h11, fz1};
          const moho::math::Vector3f p01{fx0, h01, fz1};

          const PlaneEquation upperPlane = BuildPlane(p00, p10, p11);
          const PlaneEquation lowerPlane = BuildPlane(p00, p11, p01);

          float maxDistance = 0.0f;
          std::int32_t row = clampedZ0;
          if (clampedZ0 <= clampedZ1) {
            const std::int32_t zSpan = clampedZ1 - clampedZ0;
            const std::int32_t xSpan = clampedX1 - clampedX0;
            std::int32_t splitAccum = 0;

            while (true) {
              const std::int32_t split = (zSpan != 0) ? (splitAccum / zSpan) : 0;

#if SCFA_ARCH_X64 // map_HeightErrorWide
              if (wide) {
                // Both corners of a cell are clamped to the field, so no sample of a row needs clamping.
                const std::uint16_t* const samples = field.data + row * field.width;
                maxDistance = MaxPlaneDistance(samples, clampedX0, split, lowerPlane, row, maxDistance);
                maxDistance = MaxPlaneDistance(samples, clampedX0 + split, clampedX1, upperPlane, row, maxDistance);
              } else
#endif
              {
                for (std::int32_t x = clampedX0; x <= split; ++x) {
                  const std::int32_t sampleX = ClampIndex(x, field.width - 1);
                  const std::int32_t sampleZ = ClampIndex(row, field.height - 1);
                  const float sampleH =
                    static_cast<float>(field.data[sampleX + sampleZ * field.width]) * kHeightWordScale;
                  const float distance =
                    PlaneDistanceAbs(lowerPlane, static_cast<float>(x), sampleH, static_cast<float>(row));
                  if (distance > maxDistance) {
                    maxDistance = distance;
                  }
                }

                for (std::int32_t x = clampedX0 + split; x <= clampedX1; ++x) {
                  const std::int32_t sampleX = ClampIndex(x, field.width - 1);
                  const std::int32_t sampleZ = ClampIndex(row, field.height - 1);
                  const float sampleH =
                    static_cast<float>(field.data[sampleX + sampleZ * field.width]) * kHeightWordScale;
                  const float distance =
                    PlaneDistanceAbs(upperPlane, static_cast<float>(x), sampleH, static_cast<float>(row));
                  if (distance > maxDistance) {
                    maxDistance = distance;
                  }
                }
              }

              splitAccum += xSpan;
              ++row;
              if (row > clampedZ1) {
                break;
              }
            }
          }

          std::uint16_t errorWord = ClampWordFromFloat(maxDistance * 128.0f);
          if (tier > 1) {
            const moho::CHeightFieldTier& childTier = field.mGrids[static_cast<std::size_t>(tier - 2)];

            const std::int32_t childX0 = 2 * gridX;
            const std::int32_t childX1 = ClampIndex(childX0 + 1, childTier.data2.width - 1);
            const std::int32_t childZ0 = 2 * gridZ;
            const std::int32_t childZ1 = ClampIndex(childZ0 + 1, childTier.data2.height - 1);

            const std::uint16_t c00 =
              static_cast<std::uint16_t>(childTier.data2.data[childX0 + childZ0 * childTier.data2.width]);
            const std::uint16_t c10 =
              static_cast<std::uint16_t>(childTier.data2.data[childX1 + childZ0 * childTier.data2.width]);
            const std::uint16_t c01 =
              static_cast<std::uint16_t>(childTier.data2.data[childX0 + childZ1 * childTier.data2.width]);
            const std::uint16_t c11 =
              static_cast<std::uint16_t>(childTier.data2.data[childX1 + childZ1 * childTier.data2.width]);

            const std::uint16_t childMax = std::max(std::max(c00, c10), std::max(c01, c11));
            if (errorWord < childMax) {
              errorWord = childMax;
            }
          }

          outTier.data2.data[gridX + gridZ * outTier.data2.width] = static_cast<std::int16_t>(errorWord);
        }
      }
    }
  }

  using moho::AdvanceGridTraversalEdge;
  using moho::GetGridTraversalCell;
  using moho::GridTraversalLine;
  using moho::InitGridTraversalLine;
  using moho::IsGridTraversalBeyondEnd;

  [[nodiscard]] std::int32_t HighestBitIndex(
    std::int32_t value
  ) noexcept
  {
    if (value <= 0) {
      return -1;
    }

    std::int32_t index = -1;
    while (value != 0) {
      ++index;
      value >>= 1;
    }
    return index;
  }

  /**
   * The terrain-triangle tests sum every dot with the normal as (z + y) + x.
   */
  [[nodiscard]] float Dot3(
    const moho::math::Vector3f& a,
    const moho::math::Vector3f& b
  ) noexcept
  {
    return ((a.z * b.z) + (a.y * b.y)) + (a.x * b.x);
  }

  [[nodiscard]] float PlaneSide(
    const moho::math::Vector3f& point,
    const moho::math::Vector3f& normal,
    const float planeDistance
  ) noexcept
  {
    return Dot3(point, normal) - planeDistance;
  }

  /**
   * The triangle's plane offset is summed (z + x) + y.
   */
  [[nodiscard]] float TrianglePlaneDistance(
    const moho::math::Vector3f& normal,
    const moho::math::Vector3f& basePoint
  ) noexcept
  {
    return ((normal.z * basePoint.z) + (normal.x * basePoint.x)) + (normal.y * basePoint.y);
  }

  /**
   * Re-aligns grid-walker state when the traversal step is reduced/increased.
   */
  void UpdateGridTraversalStep(
    GridTraversalLine& line,
    const std::int32_t newStep
  )
  {
    if (newStep < line.step) {
      if (line.x0 < static_cast<float>(line.xEdge) || line.z0 < static_cast<float>(line.zEdge)) {
        const float zMax = line.z1;
        const float xSpan = line.dx;
        const float xMax = line.x1;
        const float zSpan = line.dz;

        do {
          line.step >>= 1;
          const std::int32_t halfStep = line.step;
          const std::int32_t currentZEdge = line.zEdge;
          const std::int32_t currentXEdge = line.xEdge;
          line.xMask >>= 1;
          line.zMask >>= 1;

          const float lhs = (static_cast<float>(currentXEdge) - xMax) * zSpan;
          const float rhs = (static_cast<float>(halfStep + currentZEdge) - zMax) * xSpan;
          if (lhs < rhs) {
            const std::int32_t candidate = halfStep + currentXEdge;
            const float candidateCmp = (static_cast<float>(candidate) - xMax) * zSpan;
            const float edgeCmp = (static_cast<float>(currentZEdge) - zMax) * xSpan;
            if (edgeCmp >= candidateCmp) {
              line.xEdge = candidate;
            }
          } else {
            line.zEdge = halfStep + currentZEdge;
          }
        } while (newStep < line.step);
      } else {
        line.step = newStep;
        line.xMask = (line.xMask == 0) ? 0 : -newStep;
        line.zMask = (line.zMask == 0) ? 0 : -newStep;

        const std::int32_t alignMask = -newStep;
        line.xEdge = fa::FloorToIntX87(line.x0) & alignMask;
        line.zEdge = fa::FloorToIntX87(line.z0) & alignMask;
      }
      return;
    }

    const std::int32_t alignMask = -newStep;
    line.xMask &= alignMask;
    line.zMask &= alignMask;
    line.xEdge &= alignMask;
    line.zEdge &= alignMask;
    line.step = newStep;
  }

  /**
   * Backs up one grid-boundary edge (X or Z) before descending traversal tier.
   */
  void RetreatGridTraversalEdge(
    GridTraversalLine& line
  ) noexcept
  {
    const float xMetric = (static_cast<float>(line.xEdge) - line.x1) * line.dz;
    const float zMetric = (static_cast<float>(line.zEdge) - line.z1) * line.dx;

    if (zMetric <= xMetric) {
      line.xEdge -= line.step;
    } else {
      line.zEdge -= line.step;
    }
  }

  /**
   * Recursively descends tier cells intersecting the convex solid and expands
   * `inOutBounds` with accepted leaf/intersection cells.
   */
  void AccumulateConvexIntersectionRecursive(
    const moho::CHeightField& field,
    const std::int32_t tierX,
    const std::int32_t tierZ,
    const std::int32_t tier,
    const moho::CGeomSolid3& solid,
    const std::uint32_t activePlaneMask,
    moho::math::AxisAlignedBox3f& inOutBounds
  )
  {
    if ((tierX << tier) >= (field.width - 1) || (tierZ << tier) >= (field.height - 1)) {
      return;
    }

    const moho::math::AxisAlignedBox3f tierBox = field.GetTierBox(tierX, tierZ, tier);
    std::uint32_t mask = activePlaneMask;
    if (!solid.Intersects(tierBox, &mask)) {
      return;
    }

    if (tier != 0 && mask != 0u) {
      if (
        tierBox.Min.x < inOutBounds.Min.x || inOutBounds.Max.x < tierBox.Max.x || tierBox.Min.y < inOutBounds.Min.y ||
        inOutBounds.Max.y < tierBox.Max.y || tierBox.Min.z < inOutBounds.Min.z || inOutBounds.Max.z < tierBox.Max.z
      ) {
        const std::int32_t childX = tierX * 2;
        const std::int32_t childZ = tierZ * 2;
        const std::int32_t childTier = tier - 1;
        AccumulateConvexIntersectionRecursive(field, childX, childZ, childTier, solid, mask, inOutBounds);
        AccumulateConvexIntersectionRecursive(field, childX + 1, childZ, childTier, solid, mask, inOutBounds);
        AccumulateConvexIntersectionRecursive(field, childX, childZ + 1, childTier, solid, mask, inOutBounds);
        AccumulateConvexIntersectionRecursive(field, childX + 1, childZ + 1, childTier, solid, mask, inOutBounds);
      }
      return;
    }

    if (tierBox.Min.x < inOutBounds.Min.x) {
      inOutBounds.Min.x = tierBox.Min.x;
    }
    if (tierBox.Min.y < inOutBounds.Min.y) {
      inOutBounds.Min.y = tierBox.Min.y;
    }
    if (tierBox.Min.z < inOutBounds.Min.z) {
      inOutBounds.Min.z = tierBox.Min.z;
    }

    if (tierBox.Max.x > inOutBounds.Max.x) {
      inOutBounds.Max.x = tierBox.Max.x;
    }
    if (tierBox.Max.y > inOutBounds.Max.y) {
      inOutBounds.Max.y = tierBox.Max.y;
    }
    if (tierBox.Max.z > inOutBounds.Max.z) {
      inOutBounds.Max.z = tierBox.Max.z;
    }
  }
} // namespace

namespace moho
{
  /**
   * see the header - same body as the file-private copy this TU already uses internally (`PlaneIntersection` in the
   * anonymous namespace above), duplicated here as a public sibling for cross-TU callers rather than relocated.
   */
  moho::math::Vector3f PlaneIntersection(
    const GeomLine3& line,
    const VecDist& plane,
    CGeomHitResult* const outHit
  )
  {
    const float dotDen = ((line.dir.y * plane.dir.y) + (line.dir.z * plane.dir.z)) + (line.dir.x * plane.dir.x);
    if (dotDen == 0.0f) {
      return moho::math::Vector3f::NaN();
    }

    const float dotPos = line.pos.x * plane.dir.x + line.pos.y * plane.dir.y + line.pos.z * plane.dir.z;
    const float t = (plane.dist - dotPos) / dotDen;
    if (!(t >= line.closest) || !(line.farthest >= t)) {
      return moho::math::Vector3f::NaN();
    }

    if (outHit) {
      outHit->distance = t;
    }

    return moho::math::Vector3f{line.pos.x + line.dir.x * t, line.pos.y + line.dir.y * t, line.pos.z + line.dir.z * t};
  }

  /**
   * int width, int height
   *
   * Builds base + tier grids used by terrain sampling and broad collision logic.
   */
  CHeightFieldTier::~CHeightFieldTier()
  {
    delete[] data2.data;
    delete[] data1.data;
  }

  /**
   * Deep-copies both owned grids; on a failure part way through, the already
   * copied min/max grid is released before the exception leaves.
   */
  CHeightFieldTier::CHeightFieldTier(
    const CHeightFieldTier& other
  )
  {
    CopyMinMaxGridDeep(other.data1, data1);
    try {
      CopyHeightWordGridDeep(other.data2, data2);
    } catch (...) {
      delete[] data1.data;
      data1 = {};
      throw;
    }
  }

  CHeightFieldTier& CHeightFieldTier::operator=(
    const CHeightFieldTier& other
  )
  {
    if (this != &other) {
      CHeightFieldTier copy(other);
      std::swap(data1, copy.data1);
      std::swap(data2, copy.data2);
    }
    return *this;
  }

  CHeightField::CHeightField(
    const std::int32_t widthArg,
    const std::int32_t heightArg
  )
    : data(nullptr)
    , width(0)
    , height(0)
    , mGrids()
  {
    InitField(widthArg + 1, heightArg + 1);

    const std::int32_t largest = (widthArg < heightArg) ? heightArg : widthArg;
    std::int32_t numSubgrids = 0;
    if (largest > 1) {
      std::uint32_t v = static_cast<std::uint32_t>(largest - 1);
      while (v != 0u) {
        ++numSubgrids;
        v >>= 1u;
      }
    }

    mGrids.resize(static_cast<std::size_t>(numSubgrids), CHeightFieldTier{});
    for (std::int32_t level = 0; level < numSubgrids; ++level) {
      const std::int32_t shift = level + 1;
      const std::int32_t levelHeight = std::max(heightArg >> shift, 1);
      const std::int32_t levelWidth = std::max(widthArg >> shift, 1);

      CHeightFieldTier& tier = mGrids[static_cast<std::size_t>(level)];
      // The tiers arrive already zeroed from the zero-template vector fill, so
      // there is no per-level clear. A ResetTierMetadata call sat between the
      // two here and zeroed data1.width/height immediately after
      // ResetMinMaxGrid had set them, leaving every tier with an allocated but
      // 0x0 min/max grid: GetTierBoundsUWord then took its `data1.width <= 0`
      // bail-out and reported {0, 0} for the whole field, so
      // CHeightField::GetBounds3D returned an empty elevation range.
      ResetMinMaxGrid(tier.data1, levelWidth, levelHeight);
      (void)ResetHeightWordGrid(tier.data2, levelWidth, levelHeight);
    }
  }

  /**
   * Releases all tier subgrid buffers and base height data. The compiler additionally re-inlined this same release
   * sequence a second time, fused with a trailing `operator delete(this)`.
   */
  CHeightField::~CHeightField()
  {
    delete[] data;
    data = nullptr;
    mGrids.tidy();
  }

  /**
   * int width, int height
   *
   * Allocates and zeroes 16-bit base height samples.
   */
  namespace
  {
    std::atomic<std::uint64_t> sHeightFieldRevision{0U};

    /**
     * The revision of each field, found by its address: a slot is claimed once and kept. A new field at the address of
     * a freed one takes its slot over with a higher revision (InitField). With no slot left, a field reads as the
     * counter of all fields.
     */
    struct FieldRevisionSlot
    {
      std::atomic<const CHeightField*> field{nullptr};
      std::atomic<std::uint64_t> revision{0U};
    };
    constexpr std::size_t kFieldRevisionSlots = 64U;
    FieldRevisionSlot sFieldRevisions[kFieldRevisionSlots];

    void BumpHeightFieldRevision(
      const CHeightField* const field
    ) noexcept
    {
      const std::uint64_t revision = sHeightFieldRevision.fetch_add(1U, std::memory_order_relaxed) + 1U;
      for (FieldRevisionSlot& slot : sFieldRevisions) {
        const CHeightField* owner = slot.field.load(std::memory_order_acquire);
        if (owner == nullptr && slot.field.compare_exchange_strong(owner, field, std::memory_order_acq_rel)) {
          owner = field;
        }
        if (owner == field) {
          slot.revision.store(revision, std::memory_order_release);
          return;
        }
      }
    }

    /**
     * Added in our engine implementation (sim_PlaceCheckMemo): which parts of one height field (the one the memo
     * last used) changed, per block of kHeightBlockShift cells, as `gHeightWriteEpoch` values; the rectangle writers
     * stamp them. `accountedRevision` is the field's revision after the last write the stamps account for; any other
     * write moves the revision past it (every writer bumps it), and the memo then forgets everything.
     */
    constexpr std::uint32_t kHeightBlockShift = 4u; // 16 cells
    struct SHeightWriteStamps
    {
      const CHeightField* field = nullptr;
      std::uint32_t width = 0u;
      std::uint32_t height = 0u;
      std::vector<std::uint32_t> stamps;
      std::uint64_t accountedRevision = 0u;
    };
    SHeightWriteStamps gHeightStamps;
    std::uint32_t gHeightWriteEpoch = 0u;

    /**
     * A rectangle writer of `field` changed samples in [x0, x1] x [z0, z1] (any order, unclamped).
     */
    void NoteHeightRectWrite(
      const CHeightField* const field,
      std::int32_t x0,
      std::int32_t z0,
      std::int32_t x1,
      std::int32_t z1
    ) noexcept
    {
      if (field != gHeightStamps.field || gHeightStamps.width == 0u) {
        return;
      }
      if (x0 > x1) {
        std::swap(x0, x1);
      }
      if (z0 > z1) {
        std::swap(z0, z1);
      }
      const std::int32_t maxX = static_cast<std::int32_t>(gHeightStamps.width) - 1;
      const std::int32_t maxZ = static_cast<std::int32_t>(gHeightStamps.height) - 1;
      const std::int32_t bx0 = std::clamp(x0 >> static_cast<int>(kHeightBlockShift), 0, maxX);
      const std::int32_t bx1 = std::clamp(x1 >> static_cast<int>(kHeightBlockShift), 0, maxX);
      const std::int32_t bz0 = std::clamp(z0 >> static_cast<int>(kHeightBlockShift), 0, maxZ);
      const std::int32_t bz1 = std::clamp(z1 >> static_cast<int>(kHeightBlockShift), 0, maxZ);
      const std::uint32_t epoch = ++gHeightWriteEpoch;
      for (std::int32_t bz = bz0; bz <= bz1; ++bz) {
        for (std::int32_t bx = bx0; bx <= bx1; ++bx) {
          gHeightStamps.stamps[static_cast<std::size_t>(bz) * gHeightStamps.width + static_cast<std::size_t>(bx)] =
            epoch;
        }
      }
    }

    /**
     * The write that just bumped `field`'s revision is accounted for (stamped, or it changes no sample).
     */
    void NoteHeightWriteAccounted(
      const CHeightField* const field
    ) noexcept
    {
      if (field == gHeightStamps.field) {
        gHeightStamps.accountedRevision = HeightFieldRevision(field);
      }
    }
  } // namespace

  std::uint64_t HeightFieldRevision() noexcept
  {
    return sHeightFieldRevision.load(std::memory_order_relaxed);
  }

  std::uint64_t HeightFieldRevision(
    const CHeightField* const field
  ) noexcept
  {
    if (map_FieldRevisions) {
      for (const FieldRevisionSlot& slot : sFieldRevisions) {
        const CHeightField* const owner = slot.field.load(std::memory_order_acquire);
        if (owner == field) {
          return slot.revision.load(std::memory_order_acquire);
        }
        if (owner == nullptr) {
          return 0U; // never changed
        }
      }
    }
    return sHeightFieldRevision.load(std::memory_order_relaxed);
  }

  void CHeightField::InitField(
    const std::int32_t widthArg,
    const std::int32_t heightArg
  )
  {
    BumpHeightFieldRevision(this); // Added in our engine implementation, see HeightFieldRevision
    width = widthArg;
    height = heightArg;

    const std::size_t sampleCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    data = sampleCount != 0u ? new std::uint16_t[sampleCount] : nullptr;

    const std::int32_t size = width * height;
    for (std::int32_t i = 0; i < size; ++i) {
      data[i] = 0u;
    }
  }

  /**
   * Returns a clamped sample from the base 16-bit height grid.
   */
  std::uint16_t CHeightField::GetHeightAt(
    std::int32_t x,
    std::int32_t z
  ) const
  {
    if (!data || width <= 0 || height <= 0) {
      return 0u;
    }

    if (x < 0) {
      x = 0;
    } else if (x >= width) {
      x = width - 1;
    }

    if (z < 0) {
      z = 0;
    } else if (z >= height) {
      z = height - 1;
    }

    return data[static_cast<std::size_t>(z) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
  }

  /**
   * Returns `{x, clampedSample / 128.0f, z}` -- the world-space corner point
   * the debug overlays build their decal quads from.
   */
  moho::math::Vector3f CHeightField::GetClampedSamplePoint(
    const std::int32_t x,
    const std::int32_t z
  ) const
  {
    const std::int32_t clampedX = std::clamp(x, 0, width - 1);
    const std::int32_t clampedZ = std::clamp(z, 0, height - 1);
    const std::uint16_t sample =
      data[static_cast<std::size_t>(clampedZ) * static_cast<std::size_t>(width) + static_cast<std::size_t>(clampedX)];

    moho::math::Vector3f point{};
    point.x = static_cast<float>(x);
    point.y = static_cast<float>(sample) * kHeightWordScale;
    point.z = static_cast<float>(z);
    return point;
  }

  /**
   * Returns pointer to one base-grid sample at `(x,z)` without clamping.
   */
  std::uint16_t* CHeightField::GetArrayAt(
    const std::int32_t x,
    const std::int32_t z
  )
  {
    return &GetHeightWordDataVariant1(*this)[x + z * width];
  }

  /**
   * float x, float z
   *
   * Bilinearly samples scaled terrain elevation at world coordinates.
   */
  namespace
  {
    [[nodiscard]] height::Sample SampleElevation(
      const CHeightField& field,
      const float x,
      const float z
    ) noexcept
    {
      // Frndint, the -1 borrow and fistp. Outside the int range (and for NaN)
      // that is not std::floor, and the fraction below is `x + 2^31`, not 0
      // (difffuzz, plan WPR.21).
      const int fx = fa::FloorToIntX87(x);
      const int fz = fa::FloorToIntX87(z);

      const int wMax = field.width - 1;
      const int hMax = field.height - 1;

      const int fxNext = static_cast<int>(static_cast<std::uint32_t>(fx) + 1u);
      const int fzNext = static_cast<int>(static_cast<std::uint32_t>(fz) + 1u);
      const int x0 = ClampIndex(fx, wMax);
      const int x1 = ClampIndex(fxNext, wMax);
      const int z0 = ClampIndex(fz, hMax);
      const int z1 = ClampIndex(fzNext, hMax);

      // Sample scaling by 1/128 is exact in every precision.
      height::Sample sample{};
      sample.h00 = static_cast<float>(field.data[x0 + z0 * field.width]) * 0.0078125f;
      sample.h01 = static_cast<float>(field.data[x0 + z1 * field.width]) * 0.0078125f;
      sample.h10 = static_cast<float>(field.data[x1 + z0 * field.width]) * 0.0078125f;
      sample.h11 = static_cast<float>(field.data[x1 + z1 * field.width]) * 0.0078125f;
      sample.fracX = x - static_cast<float>(fx);
      sample.fracZ = z - static_cast<float>(fz);
      return sample;
    }
  } // namespace

  float CHeightField::GetElevation(
    const float x,
    const float z
  ) const
  {
    // The simulation sets PC24: double intermediates ignore that control and
    // produce different heights. Preserve the original arithmetic explicitly.
    return height::Interpolate(SampleElevation(*this, x, z));
  }

  /**
   * float x, float z Samples four neighboring elevations around `(x,z)`, builds one terrain gradient normal, and
   * normalizes the output vector.
   */
  moho::math::Vector3f CHeightField::GetNormal(
    const float x,
    const float z
  ) const
  {
    const float top = GetElevation(x, z - 0.5f);
    const float left = GetElevation(x - 0.5f, z);
    const float right = GetElevation(x + 0.5f, z);
    const height::Sample bottom = SampleElevation(*this, x, z + 0.5f);

    moho::math::Vector3f out{};
    out.x = left - right;
    out.y = 1.0f;
    out.z = height::SubtractFrom(top, bottom);
    (void)out.Normalize();
    return out;
  }

  /**
   * int x, int z, int tier
   *
   * Returns tier-cell min/max heights scaled into world units (`x=min`, `y=max`).
   */
  moho::math::Vector2f CHeightField::GetTierBounds(
    const std::int32_t x,
    const std::int32_t z,
    const std::int32_t tier
  ) const
  {
    const SMinMax<std::uint16_t> bounds = GetTierBoundsUWord(tier, x, z);

    moho::math::Vector2f out{};
    (void)StoreVec2fPair(
      out, static_cast<float>(bounds.min) * kHeightWordScale, static_cast<float>(bounds.max) * kHeightWordScale
    );
    return out;
  }

  /**
   * int tier, int x, int z
   *
   * Returns min/max height word pair for one tier cell (or 2x2 base sample block for tier 0).
   */
  SMinMax<std::uint16_t> CHeightField::GetTierBoundsUWord(
    const std::int32_t tier,
    const std::int32_t x,
    const std::int32_t z
  ) const
  {
    SMinMax<std::uint16_t> out{};
    if (!data || width <= 0 || height <= 0) {
      return out;
    }

    if (tier <= 0) {
      const int wMax = width - 1;
      const int hMax = height - 1;

      const int x0 = ClampIndex(x, wMax);
      const int x1 = ClampIndex(x + 1, wMax);
      const int z0 = ClampIndex(z, hMax);
      const int z1 = ClampIndex(z + 1, hMax);

      const std::uint16_t a = data[x0 + z0 * width];
      const std::uint16_t b = data[x1 + z0 * width];
      const std::uint16_t c = data[x0 + z1 * width];
      const std::uint16_t d = data[x1 + z1 * width];

      const std::uint16_t maxWord = std::max(std::max(a, b), std::max(c, d));
      const std::uint16_t minWord = std::min(std::min(a, b), std::min(c, d));
      (void)StoreMinMaxWordPair(out, maxWord, minWord);
      return out;
    }

    if (!mGrids.begin()) {
      return out;
    }

    const std::ptrdiff_t gridCount = mGrids.end() - mGrids.begin();
    if (tier - 1 >= gridCount) {
      return out;
    }

    const CHeightFieldTier& sub = mGrids[static_cast<std::size_t>(tier - 1)];
    const int subWMax = sub.data1.width - 1;
    const int subHMax = sub.data1.height - 1;
    const int sx = ClampIndex(x, subWMax);
    const int sz = ClampIndex(z, subHMax);
    if (!sub.data1.data || sub.data1.width <= 0 || sub.data1.height <= 0) {
      return out;
    }

    CopyClampedMinMaxGridCell(out, sub.data1, sx, sz);
    return out;
  }

  /**
   * int tier, int x, int z Reads tier error word from `data2` for one tier-cell and scales it into world-space error
   * units.
   */
  float CHeightField::GetTierMaxError(
    const std::int32_t tier,
    const std::int32_t x,
    const std::int32_t z
  ) const
  {
    const CHeightFieldTier& grid = mGrids[static_cast<std::size_t>(tier - 1)];
    const std::int32_t index = x + (z * grid.data2.width);
    return static_cast<float>(static_cast<std::uint16_t>(grid.data2.data[index])) * 0.0078125f;
  }

  /**
   * int x, int z, int tier
   *
   * Builds clamped world-space AABB for one tier cell with min/max sampled heights.
   */
  moho::math::AxisAlignedBox3f CHeightField::GetTierBox(
    const std::int32_t x,
    const std::int32_t z,
    const std::int32_t tier
  ) const
  {
    const SMinMax<std::uint16_t> bounds = GetTierBoundsUWord(tier, x, z);
    const float minY = static_cast<float>(bounds.min) * 0.0078125f;
    const float maxY = static_cast<float>(bounds.max) * 0.0078125f;

    const int safeTier = (tier < 0) ? 0 : tier;
    const float step = static_cast<float>(1 << safeTier);
    const float mapMaxX = static_cast<float>(width - 1);
    const float mapMaxZ = static_cast<float>(height - 1);

    float minX = static_cast<float>(x << safeTier);
    float minZ = static_cast<float>(z << safeTier);
    float maxX = minX + step;
    float maxZ = minZ + step;

    if (mapMaxX <= maxX) {
      maxX = mapMaxX;
    }
    if (maxX < 0.0f) {
      maxX = 0.0f;
    }
    if (mapMaxX <= minX) {
      minX = mapMaxX;
    }
    if (minX < 0.0f) {
      minX = 0.0f;
    }

    if (mapMaxZ <= maxZ) {
      maxZ = mapMaxZ;
    }
    if (maxZ < 0.0f) {
      maxZ = 0.0f;
    }
    if (mapMaxZ <= minZ) {
      minZ = mapMaxZ;
    }
    if (minZ < 0.0f) {
      minZ = 0.0f;
    }

    moho::math::AxisAlignedBox3f out{};
    out.Min.x = minX;
    out.Min.y = minY;
    out.Min.z = minZ;
    out.Max.x = maxX;
    out.Max.y = maxY;
    out.Max.z = maxZ;
    return out;
  }

  /**
   * Computes `tierCount` from `mGrids` and returns `GetTierBox(0, 0, tierCount)`.
   */
  moho::math::AxisAlignedBox3f CHeightField::GetBounds3D() const
  {
    const CHeightFieldTier* const firstTier = mGrids.begin();
    const std::int32_t tierCount = firstTier != nullptr ? static_cast<std::int32_t>(mGrids.end() - firstTier) : 0;
    return GetTierBox(0, 0, tierCount);
  }

  /**
   * Clamps a base-sample rectangle and recomputes tier error data without
   * background progress callbacks.
   */
  void CHeightField::UpdateError(
    scfa::Rect2i rect
  )
  {
    BumpHeightFieldRevision(this);  // Added in our engine implementation, see HeightFieldRevision
    NoteHeightWriteAccounted(this); // sim_PlaceCheckMemo: tier data only, no sample changes
    std::int32_t x0 = rect.x0;
    if (x0 < 0) {
      x0 = 0;
    }

    std::int32_t x1 = rect.x1;
    if (x1 >= width - 1) {
      x1 = width - 1;
    }

    std::int32_t z0 = rect.z0;
    if (z0 < 0) {
      z0 = 0;
    }

    std::int32_t z1 = rect.z1;
    if (z1 >= height - 1) {
      z1 = height - 1;
    }

    UpdateErrorKernel(*this, nullptr, x0, z0, x1, z1);
  }

  /**
   * Clamps a base-sample rectangle and recomputes tier error data while
   * ticking scenario-load progress.
   */
  void CHeightField::UpdateError(
    CBackgroundTaskControl& loadControl,
    scfa::Rect2i rect
  )
  {
    BumpHeightFieldRevision(this);  // Added in our engine implementation, see HeightFieldRevision
    NoteHeightWriteAccounted(this); // sim_PlaceCheckMemo: tier data only, no sample changes
    std::int32_t x0 = rect.x0;
    if (x0 < 0) {
      x0 = 0;
    }

    std::int32_t x1 = rect.x1;
    if (x1 >= width - 1) {
      x1 = width - 1;
    }

    std::int32_t z0 = rect.z0;
    if (z0 < 0) {
      z0 = 0;
    }

    std::int32_t z1 = rect.z1;
    if (z1 >= height - 1) {
      z1 = height - 1;
    }

    UpdateErrorKernel(*this, &loadControl, x0, z0, x1, z1);
  }

  /**
   * Rebuilds per-tier geometric error cells for a clamped base-sample range.
   */
  void CHeightField::UpdateError(
    CBackgroundTaskControl& loadControl,
    const std::int32_t x0,
    const std::int32_t z0,
    const std::int32_t x1,
    const std::int32_t z1
  )
  {
    BumpHeightFieldRevision(this);  // Added in our engine implementation, see HeightFieldRevision
    NoteHeightWriteAccounted(this); // sim_PlaceCheckMemo: tier data only, no sample changes
    UpdateErrorKernel(*this, &loadControl, x0, z0, x1, z1);
  }

  /**
   * Recomputes tier min/max bounds over the affected base-sample rectangle.
   */
  void CHeightField::UpdateBounds(
    scfa::Rect2i rect
  )
  {
    BumpHeightFieldRevision(this);  // Added in our engine implementation, see HeightFieldRevision
    NoteHeightWriteAccounted(this); // sim_PlaceCheckMemo: tier data only, no sample changes
    std::int32_t x0 = rect.x0;
    if (x0 < 0) {
      x0 = 0;
    }

    std::int32_t x1 = rect.x1;
    if (x1 >= width - 1) {
      x1 = width - 1;
    }

    std::int32_t z0 = rect.z0;
    if (z0 < 0) {
      z0 = 0;
    }

    std::int32_t z1 = rect.z1;
    if (z1 >= height - 1) {
      z1 = height - 1;
    }

    if (x0 >= x1 || z0 >= z1 || !mGrids.begin()) {
      return;
    }

    std::int32_t tierMinX = x0 >> 1;
    std::int32_t tierMaxX = (x1 + 1) >> 1;
    std::int32_t tierMinZ = z0 >> 1;
    std::int32_t tierMaxZ = (z1 + 1) >> 1;

    CHeightFieldTier* const tiers = mGrids.begin();
    CHeightFieldTier& baseTier = tiers[0];
    for (std::int32_t z = tierMinZ; z < tierMaxZ; ++z) {
      const std::int32_t srcZStart = 2 * z;
      const std::int32_t srcZEnd = std::min(srcZStart + 3, height);

      for (std::int32_t x = tierMinX; x < tierMaxX; ++x) {
        const std::int32_t srcXStart = 2 * x;
        const std::int32_t srcXEnd = std::min(srcXStart + 3, width);

        std::uint16_t minValue = 0xFFFFu;
        std::uint16_t maxValue = 0u;
        for (std::int32_t srcZ = srcZStart; srcZ < srcZEnd; ++srcZ) {
          const std::uint16_t* const row = &data[srcZ * width];
          for (std::int32_t srcX = srcXStart; srcX < srcXEnd; ++srcX) {
            const std::uint16_t value = row[srcX];
            if (value < minValue) {
              minValue = value;
            }
            if (value > maxValue) {
              maxValue = value;
            }
          }
        }

        baseTier.data1.data[x + z * baseTier.data1.width] = {minValue, maxValue};
      }
    }

    const std::int32_t tierCount = static_cast<std::int32_t>(mGrids.end() - mGrids.begin());
    for (std::int32_t tier = 1; tier < tierCount; ++tier) {
      tierMinX >>= 1;
      tierMinZ >>= 1;
      const std::int32_t nextTierMaxX = (tierMaxX + 1) >> 1;
      const std::int32_t nextTierMaxZ = (tierMaxZ + 1) >> 1;

      const CHeightFieldTier& srcTier = tiers[tier - 1];
      CHeightFieldTier& dstTier = tiers[tier];

      for (std::int32_t z = tierMinZ; z < nextTierMaxZ; ++z) {
        const std::int32_t srcZStart = 2 * z;
        const std::int32_t srcZEnd = std::min(srcZStart + 2, srcTier.data1.height);

        for (std::int32_t x = tierMinX; x < nextTierMaxX; ++x) {
          const std::int32_t srcXStart = 2 * x;
          const std::int32_t srcXEnd = std::min(srcXStart + 2, srcTier.data1.width);

          std::uint16_t minValue = 0xFFFFu;
          std::uint16_t maxValue = 0u;
          for (std::int32_t srcZ = srcZStart; srcZ < srcZEnd; ++srcZ) {
            const SMinMax<std::uint16_t>* const row = &srcTier.data1.data[srcZ * srcTier.data1.width];
            for (std::int32_t srcX = srcXStart; srcX < srcXEnd; ++srcX) {
              const SMinMax<std::uint16_t>& value = row[srcX];
              if (value.min < minValue) {
                minValue = value.min;
              }
              if (value.max > maxValue) {
                maxValue = value.max;
              }
            }
          }

          dstTier.data1.data[x + z * dstTier.data1.width] = {minValue, maxValue};
        }
      }

      tierMaxX = nextTierMaxX;
      tierMaxZ = nextTierMaxZ;
    }
  }

  /**
   * Writes one scaled height value into each cell of a clamped rectangle and
   * refreshes affected tier bounds.
   */
  void CHeightField::SetElevationRect(
    const scfa::Rect2i& rect,
    const float* const sourceHeights
  )
  {
    BumpHeightFieldRevision(this); // Added in our engine implementation, see HeightFieldRevision
    NoteHeightRectWrite(
      this, rect.x0, rect.z0, rect.x1, rect.z1
    ); // Added in our engine implementation, sim_PlaceCheckMemo
    NoteHeightWriteAccounted(this);
    UNIT_NoteGround(rect);
    std::int32_t x0 = rect.x0;
    if (x0 < 0) {
      x0 = 0;
    }

    std::int32_t x1 = rect.x1;
    if (x1 >= height) {
      x1 = height;
    }

    std::int32_t z0 = rect.z0;
    if (z0 < 0) {
      z0 = 0;
    }

    std::int32_t z1 = rect.z1;
    if (z1 >= height) {
      z1 = height;
    }

    if (x0 >= x1 || z0 >= z1) {
      return;
    }

    float scaledHeight = (*sourceHeights) * 128.0f;
    if (!(scaledHeight < 65535.0f)) {
      scaledHeight = 65535.0f;
    }
    if (scaledHeight < 0.0f) {
      scaledHeight = 0.0f;
    }
    const std::uint16_t heightWord = static_cast<std::uint16_t>(scaledHeight);
    for (std::int32_t z = z0; z < z1; ++z) {
      for (std::int32_t x = x0; x < x1; ++x) {
        data[x + z * width] = heightWord;
      }
    }

    UpdateBounds({x0 - 1, z0 - 1, x1, z1});
  }

  /**
   * Copies raw 16-bit heights from a source rectangle and refreshes affected
   * tier bounds.
   */
  void CHeightField::SetElevationRectRaw(
    const scfa::Rect2i& rect,
    const std::uint16_t* sourceHeights,
    const std::int32_t sourceRowStride
  )
  {
    BumpHeightFieldRevision(this); // Added in our engine implementation, see HeightFieldRevision
    NoteHeightRectWrite(
      this, rect.x0, rect.z0, rect.x1, rect.z1
    ); // Added in our engine implementation, sim_PlaceCheckMemo
    NoteHeightWriteAccounted(this);
    UNIT_NoteGround(rect);
    std::int32_t x0 = rect.x0;
    if (x0 < 0) {
      x0 = 0;
    }

    std::int32_t x1 = rect.x1;
    if (x1 >= height) {
      x1 = height;
    }

    std::int32_t z0 = rect.z0;
    if (z0 < 0) {
      z0 = 0;
    }

    std::int32_t z1 = rect.z1;
    if (z1 >= height) {
      z1 = height;
    }

    if (x0 >= x1 || z0 >= z1) {
      return;
    }

    const std::uint16_t* sourceRow = sourceHeights + (x0 + sourceRowStride * (z0 - rect.z0) - rect.x0);
    for (std::int32_t z = z0; z <= z1; ++z) {
      const std::uint16_t* source = sourceRow;
      for (std::int32_t x = x0; x <= x1; ++x) {
        data[x + z * width] = *source++;
      }
      sourceRow += sourceRowStride;
    }

    UpdateBounds({x0 - 1, z0 - 1, x1, z1});
  }

  /**
   * Scales every raw height sample by `scale` and clamps the stored 16-bit
   * range to `[0, 65535]`.
   */
  void CHeightField::Rescale(
    const float scale
  )
  {
    BumpHeightFieldRevision(this); // Added in our engine implementation, see HeightFieldRevision
    if (!data) {
      return;
    }

    UNIT_NoteGround(scfa::Rect2i{0, 0, width, height});
    const std::int32_t sampleCount = width * height;
    for (std::int32_t i = 0; i < sampleCount; ++i) {
      float value = static_cast<float>(data[i]) * scale;
      if (value >= 65535.0f) {
        value = 65535.0f;
      }
      if (value < 0.0f) {
        value = 0.0f;
      }
      data[i] = static_cast<std::uint16_t>(value);
    }
  }

  /**
   * Builds the terrain AABB covered by cells intersecting the provided convex
   * clipping solid.
   */
  moho::math::AxisAlignedBox3f CHeightField::ConvexIntersection(
    const CGeomSolid3& solid
  ) const
  {
    moho::math::AxisAlignedBox3f out{};
    out.Min.x = std::numeric_limits<float>::max();
    out.Min.y = std::numeric_limits<float>::max();
    out.Min.z = std::numeric_limits<float>::max();
    out.Max.x = -std::numeric_limits<float>::max();
    out.Max.y = -std::numeric_limits<float>::max();
    out.Max.z = -std::numeric_limits<float>::max();

    const std::int32_t tierCount = mGrids.begin() ? static_cast<std::int32_t>(mGrids.end() - mGrids.begin()) : 0;
    const std::uint32_t planeCount = static_cast<std::uint32_t>(solid.planes_.size());
    const std::uint32_t activeMask = (planeCount >= 32u) ? 0xFFFFFFFFu : ((1u << planeCount) - 1u);
    AccumulateConvexIntersectionRecursive(*this, 0, 0, tierCount, solid, activeMask, out);
    return out;
  }

  /**
   * Clips `[min,max]` segment parameter range to map XY bounds and top-height ceiling. The far limit is taken unless it
   * is greater than max. A NaN dir.y takes the far-limit side.
   */
  bool CHeightField::ClipSegmentToWorld(
    const moho::math::Vector3f& pos,
    const moho::math::Vector3f& dir,
    float& min,
    float& max
  ) const
  {
    float newMin = min;
    float newMax = max;

    if (dir.x == 0.0f) {
      if (pos.x < 0.0f || pos.x > static_cast<float>(width - 1)) {
        return false;
      }
    } else {
      const float t0 = (-1.0f / dir.x) * pos.x;
      const float t1 = (static_cast<float>(width - 1) - pos.x) / dir.x;
      const bool swapped = !(t1 > t0);
      const float nearT = swapped ? t1 : t0;
      const float farT = swapped ? t0 : t1;

      if (nearT > newMin) {
        newMin = nearT;
      }
      if (!(farT > newMax)) {
        newMax = farT;
      }
    }

    if (dir.z == 0.0f) {
      if (pos.z < 0.0f || pos.z > static_cast<float>(height - 1)) {
        return false;
      }
    } else {
      const float t0 = (-1.0f / dir.z) * pos.z;
      const float t1 = (static_cast<float>(height - 1) - pos.z) / dir.z;
      const bool swapped = !(t1 > t0);
      const float nearT = swapped ? t1 : t0;
      const float farT = swapped ? t0 : t1;

      if (nearT > newMin) {
        newMin = nearT;
      }
      if (!(farT > newMax)) {
        newMax = farT;
      }
    }

    if (dir.y != 0.0f) {
      const std::int32_t tierCount = mGrids.begin() ? static_cast<std::int32_t>(mGrids.end() - mGrids.begin()) : 0;
      const SMinMax<std::uint16_t> topBounds = GetTierBoundsUWord(tierCount, 0, 0);
      const float maxTerrainY = static_cast<float>(topBounds.max) * 0.0078125f;
      const float t = (maxTerrainY - pos.y) / dir.y;

      if (!(0.0f > dir.y)) {
        if (!(t > newMax)) {
          newMax = t;
        }
      } else if (t > newMin) {
        newMin = t;
      }
    }

    min = newMin;
    max = newMax;
    return newMax >= newMin;
  }

  /**
   * Tests line chunk against the lower-left terrain triangle in cell `(x,z)`.
   */
  bool CHeightField::DoIntersectionLL(
    const moho::math::Vector3f& pos,
    const moho::math::Vector3f& dir,
    const moho::math::Vector3f& p1,
    const moho::math::Vector3f& p2,
    const std::int32_t x,
    const std::int32_t z,
    const float def,
    CGeomHitResult* const res
  ) const
  {
    if (!res) {
      return false;
    }

    const float y00 = static_cast<float>(GetHeightAt(x, z)) * kHeightWordScale;
    const float y01 = static_cast<float>(GetHeightAt(x, z + 1)) * kHeightWordScale;
    const float y11 = static_cast<float>(GetHeightAt(x + 1, z + 1)) * kHeightWordScale;

    moho::math::Vector3f normal{};
    normal.x = y01 - y11;
    normal.y = 1.0f;
    normal.z = y00 - y01;
    moho::math::Vector3f::Normalize(&normal);

    const moho::math::Vector3f basePoint{static_cast<float>(x), y00, static_cast<float>(z)};
    const float planeDistance = TrianglePlaneDistance(normal, basePoint);

    const float sideP1 = PlaneSide(p1, normal, planeDistance);
    if (sideP1 < 0.0f) {
      res->distance = def;
      return true;
    }

    // A NaN end point -- the diagonal split of a line running exactly along x
    // == z divides by zero -- is a miss, not a hit on the unbounded line far
    // past the segment.
    const float sideP2 = PlaneSide(p2, normal, planeDistance);
    if (!(sideP2 < 0.0f)) {
      return false;
    }

    const float numerator = PlaneSide(pos, normal, planeDistance);
    const float denominator = Dot3(dir, normal);
    res->distance = platform::Minus(numerator / denominator);
    return true;
  }

  /**
   * Tests line chunk against the upper-right terrain triangle in cell `(x,z)`.
   */
  bool CHeightField::DoIntersectionUR(
    const moho::math::Vector3f& pos,
    const moho::math::Vector3f& dir,
    const moho::math::Vector3f& p1,
    const moho::math::Vector3f& p2,
    const std::int32_t x,
    const std::int32_t z,
    const float def,
    CGeomHitResult* const res
  ) const
  {
    if (!res) {
      return false;
    }

    const float y00 = static_cast<float>(GetHeightAt(x, z)) * kHeightWordScale;
    const float y10 = static_cast<float>(GetHeightAt(x + 1, z)) * kHeightWordScale;
    const float y11 = static_cast<float>(GetHeightAt(x + 1, z + 1)) * kHeightWordScale;

    moho::math::Vector3f normal{};
    normal.x = y00 - y10;
    normal.y = 1.0f;
    normal.z = y10 - y11;
    moho::math::Vector3f::Normalize(&normal);

    const moho::math::Vector3f basePoint{static_cast<float>(x), y00, static_cast<float>(z)};
    const float planeDistance = TrianglePlaneDistance(normal, basePoint);

    const float sideP1 = PlaneSide(p1, normal, planeDistance);
    if (sideP1 < 0.0f) {
      res->distance = def;
      return true;
    }

    const float sideP2 = PlaneSide(p2, normal, planeDistance);
    if (!(sideP2 < 0.0f)) {
      return false;
    }

    const float numerator = PlaneSide(pos, normal, planeDistance);
    const float denominator = Dot3(dir, normal);
    res->distance = platform::Minus(numerator / denominator);
    return true;
  }

  /**
   * Walks a clipped line segment through terrain cells/subgrids and resolves
   * the first terrain-triangle intersection distance.
   */
  bool CHeightField::DoIntersection(
    const moho::math::Vector3f& pos,
    const moho::math::Vector3f& dir,
    float start,
    float end,
    CGeomHitResult* const res
  ) const
  {
    if (!res) {
      return false;
    }

    if (!ClipSegmentToWorld(pos, dir, start, end)) {
      return false;
    }

    if (dir.x == 0.0f && dir.z == 0.0f) {
      const float elevation = GetElevation(pos.x, pos.z);
      const float t = (elevation - pos.y) / dir.y;
      if (t >= start && end >= t) {
        res->distance = t;
        return true;
      }
      return false;
    }

    const float absX = platform::Abs(dir.x);
    const float absZ = platform::Abs(dir.z);
    const float dirMax = (absZ <= absX) ? absX : absZ;

    const std::int32_t tierCount = mGrids.begin() ? static_cast<std::int32_t>(mGrids.end() - mGrids.begin()) : 0;

    std::int32_t tier = tierCount;
    const float scaledSpan = (end - start) * dirMax * 2.0f;
    const std::int32_t walkSpanCeil = fa::CeilToIntX87(scaledSpan);
    const std::int32_t spanBit = HighestBitIndex(walkSpanCeil);
    if (spanBit < tier) {
      tier = spanBit;
    }
    if (tier < 0) {
      tier = 0;
    }

    GridTraversalLine walkLine{};
    InitGridTraversalLine(
      walkLine,
      1 << tier,
      pos.x + (dir.x * end),
      pos.x + (dir.x * start),
      pos.z + (dir.z * start),
      pos.z + (dir.z * end)
    );

    std::int32_t cellX = 0;
    std::int32_t cellZ = 0;
    GetGridTraversalCell(walkLine, cellX, cellZ);

    // A ray with an infinite direction may never pass its end: it stops once it has left the map.
    const bool endsInReach = moho::GridTraversalReaches(walkLine.x1) && moho::GridTraversalReaches(walkLine.z1);
    std::int32_t cellsOutside = 0;

    while (true) {
      bool reachedEnd = false;
      float nextT = end;
      std::int32_t nextCellX = cellX;
      std::int32_t nextCellZ = cellZ;

      while (true) {
        while (true) {
          AdvanceGridTraversalEdge(walkLine);

          if (IsGridTraversalBeyondEnd(walkLine)) {
            nextT = end;
            reachedEnd = true;
          } else {
            reachedEnd = false;
            GetGridTraversalCell(walkLine, nextCellX, nextCellZ);
            if (cellX == nextCellX) {
              std::int32_t boundary = cellZ;
              if (cellZ < nextCellZ) {
                boundary = nextCellZ;
              }
              nextT = (static_cast<float>(boundary) - pos.z) / dir.z;
            } else {
              std::int32_t boundary = cellX;
              if (cellX < nextCellX) {
                boundary = nextCellX;
              }
              nextT = (static_cast<float>(boundary) - pos.x) / dir.x;
            }
          }

          if (cellX >= 0 && cellX < width - 1 && cellZ >= 0 && cellZ < height - 1) {
            break;
          }

          if (reachedEnd || (!endsInReach && ++cellsOutside > width + height)) {
            return false;
          }

          cellX = nextCellX;
          cellZ = nextCellZ;
          start = nextT;
        }

        if (tier <= 0) {
          break;
        }

        const SMinMax<std::uint16_t> tierBounds = GetTierBoundsUWord(tier, cellX >> tier, cellZ >> tier);
        const float cellMaxY = static_cast<float>(tierBounds.max) * kHeightWordScale;
        if (cellMaxY >= (dir.y * start + pos.y) || cellMaxY >= (dir.y * nextT + pos.y)) {
          RetreatGridTraversalEdge(walkLine);

          const std::int32_t newStep = 1 << --tier;
          UpdateGridTraversalStep(walkLine, newStep);
          GetGridTraversalCell(walkLine, cellX, cellZ);
        } else {
          if (reachedEnd) {
            return false;
          }
          cellX = nextCellX;
          cellZ = nextCellZ;
          start = nextT;
        }
      }

      moho::math::Vector3f pStart{};
      pStart.x = pos.x + (dir.x * start);
      pStart.y = pos.y + (dir.y * start);
      pStart.z = pos.z + (dir.z * start);

      moho::math::Vector3f pEnd{};
      pEnd.x = pos.x + (dir.x * nextT);
      pEnd.y = pos.y + (dir.y * nextT);
      pEnd.z = pos.z + (dir.z * nextT);

      const float cellDiag = static_cast<float>(cellX - cellZ);
      const float startDiag = pStart.x - pStart.z;
      const float endDiag = pEnd.x - pEnd.z;

      bool hit = false;
      if (cellDiag <= startDiag) {
        if (endDiag < cellDiag) {
          const float splitT = (cellDiag - (pos.x - pos.z)) / (dir.x - dir.z);
          moho::math::Vector3f split{};
          split.x = pos.x + (dir.x * splitT);
          split.y = pos.y + (dir.y * splitT);
          split.z = pos.z + (dir.z * splitT);

          if (DoIntersectionUR(pos, dir, pStart, split, cellX, cellZ, start, res)) {
            return true;
          }
          hit = DoIntersectionLL(pos, dir, split, pEnd, cellX, cellZ, start, res);
        } else {
          hit = DoIntersectionUR(pos, dir, pStart, pEnd, cellX, cellZ, start, res);
        }
      } else if (cellDiag <= endDiag) {
        const float splitT = (cellDiag - (pos.x - pos.z)) / (dir.x - dir.z);
        moho::math::Vector3f split{};
        split.x = pos.x + (dir.x * splitT);
        split.y = pos.y + (dir.y * splitT);
        split.z = pos.z + (dir.z * splitT);

        if (DoIntersectionLL(pos, dir, pStart, split, cellX, cellZ, start, res)) {
          return true;
        }
        hit = DoIntersectionUR(pos, dir, split, pEnd, cellX, cellZ, start, res);
      } else {
        hit = DoIntersectionLL(pos, dir, pStart, pEnd, cellX, cellZ, start, res);
      }

      if (hit) {
        return true;
      }

      if (reachedEnd) {
        return false;
      }

      start = nextT;
      cellX = nextCellX;
      cellZ = nextCellZ;
    }
  }

  /**
   * Intersects segment line with terrain surface and returns hit point or NaN vector.
   */
  moho::math::Vector3f CHeightField::Intersection(
    const GeomLine3& line,
    CGeomHitResult* res
  ) const
  {
    CGeomHitResult temp{};
    temp.distance = scfa::NaN;
    temp.v1 = scfa::NaN;

    CGeomHitResult* const hit = res ? res : &temp;
    if (!DoIntersection(line.pos, line.dir, line.closest, line.farthest, hit)) {
      return moho::math::Vector3f::NaN();
    }

    return PointOnLine(line, hit->distance);
  }

  /**
   * Calls `CHeightField::Intersection` and tags hit-kind `1` when the
   * returned vector is valid.
   */
  [[nodiscard]] moho::math::Vector3f IntersectHeightFieldAndMarkTerrainHit(
    const CHeightField& field,
    const GeomLine3& line,
    CColHitResult* res
  )
  {
    const moho::math::Vector3f hitPoint = field.Intersection(line, res);
    if (res != nullptr && IsValidVector3f(hitPoint)) {
      res->hitKind = 1;
    }
    return hitPoint;
  }

  /**
   * unsigned int width, unsigned int height
   *
   * Initializes playable rect, terrain type bytes, water defaults, and height-field store.
   */
  STIMap::STIMap(
    const std::uint32_t width,
    const std::uint32_t height
  )
    : mHeightField()
    , mPlayableRect{}
    , mTerrainTypes{}
    , mTerrainType{}
    , mBlocking{}
    , mWaterEnabled(0u)
    , mWaterElevation(0.0f)
    , mWaterElevationDeep(0.0f)
    , mWaterElevationAbyss(0.0f)
  {
    const scfa::RefusalEndsGame refusals; // Added in our engine implementation (issue #1415): the sim's map
    mPlayableRect.x0 = 0;
    mPlayableRect.z0 = 0;
    mPlayableRect.x1 = static_cast<std::int32_t>(width);
    mPlayableRect.z1 = static_cast<std::int32_t>(height);

    InitTerrainTypes(mTerrainTypes);

    mTerrainType.width = static_cast<std::int32_t>(width);
    mTerrainType.height = static_cast<std::int32_t>(height);
    const std::size_t terrainByteCount =
      static_cast<std::size_t>(mTerrainType.width) * static_cast<std::size_t>(mTerrainType.height);
    mTerrainType.data = terrainByteCount != 0u ? new std::uint8_t[terrainByteCount] : nullptr;
    for (std::size_t i = 0; i < terrainByteCount; ++i) {
      mTerrainType.data[i] = 1u;
    }

    CHeightField* const field = new CHeightField(static_cast<std::int32_t>(width), static_cast<std::int32_t>(height));
    mHeightField.reset(field);

    std::memset(mBlocking, 0, sizeof(mBlocking));
  }

  /**
   * Creates a map clone using source dimensions/height samples and water settings.
   */
  STIMap::STIMap(
    STIMap* src
  )
    : mHeightField()
    , mPlayableRect{}
    , mTerrainTypes{}
    , mTerrainType{}
    , mBlocking{}
    , mWaterEnabled(0u)
    , mWaterElevation(0.0f)
    , mWaterElevationDeep(0.0f)
    , mWaterElevationAbyss(0.0f)
  {
    const scfa::RefusalEndsGame refusals; // Added in our engine implementation (issue #1415): the sim's map
    CHeightField* const sourceField = src ? src->mHeightField.get() : nullptr;
    const std::int32_t sourceWidth = sourceField ? sourceField->width : 1;
    const std::int32_t sourceHeight = sourceField ? sourceField->height : 1;

    mPlayableRect.x0 = 0;
    mPlayableRect.z0 = 0;
    mPlayableRect.x1 = sourceWidth - 1;
    mPlayableRect.z1 = sourceHeight - 1;

    InitTerrainTypes(mTerrainTypes);
    if (src) {
      CopyTerrainTypeGrid(src->mTerrainType, mTerrainType);
      mWaterEnabled = src->mWaterEnabled;
      mWaterElevation = src->mWaterElevation;
      mWaterElevationDeep = src->mWaterElevationDeep;
      mWaterElevationAbyss = src->mWaterElevationAbyss;
      // Added in our engine implementation: a clone keeps the source's water
      // bodies.
      if (src->mWaterBodies) {
        mWaterBodies = std::make_unique<CWaterBodies>(*src->mWaterBodies);
      }
    }

    CHeightField* const copiedField = new CHeightField(sourceWidth - 1, sourceHeight - 1);
    mHeightField.reset(copiedField);

    if (src && sourceField && copiedField && sourceField->data && copiedField->data) {
      const std::size_t sampleCount =
        static_cast<std::size_t>(sourceField->width) * static_cast<std::size_t>(sourceField->height);
      // Raw u16 sample-grid blob copy between shadow-map field buffers.
      std::copy_n(sourceField->data, sampleCount, copiedField->data);
    }

    std::memset(mBlocking, 0, sizeof(mBlocking));
  }

  /**
   * Releases terrain byte-grid and Lua terrain type table entries.
   */
  STIMap::~STIMap()
  {
    delete[] mTerrainType.data;
    mTerrainType.data = nullptr;
    DestroyTerrainTypes(mTerrainTypes);
  }

  /**
   * Clamps playable rect to valid sample bounds and stores it when non-empty.
   */
  bool STIMap::SetPlayableMapRect(
    const scfa::Rect2i& rect
  )
  {
    CHeightField* const field = mHeightField.get();
    if (!field || field->width <= 0 || field->height <= 0) {
      return false;
    }

    const std::int32_t maxX = field->width - 1;
    const std::int32_t maxZ = field->height - 1;

    std::int32_t x0 = rect.x0;
    std::int32_t z0 = rect.z0;
    std::int32_t x1 = maxX;
    std::int32_t z1 = rect.z1;

    if (x0 >= maxX) {
      x0 = maxX;
    }
    if (x0 < 0) {
      x0 = 0;
    }

    if (z0 >= maxZ) {
      z0 = maxZ;
    }
    if (z0 < 0) {
      z0 = 0;
    }

    if (rect.x1 < maxX) {
      x1 = rect.x1;
    }
    if (x1 < 0) {
      x1 = 0;
    }

    if (z1 >= maxZ) {
      z1 = maxZ;
    }
    if (z1 < 0) {
      z1 = 0;
    }

    if (x1 <= x0 || z1 <= z0) {
      return false;
    }

    mPlayableRect.x0 = x0;
    mPlayableRect.z0 = z0;
    mPlayableRect.x1 = x1;
    mPlayableRect.z1 = z1;
    return true;
  }

  /**
   * Returns whether a circle at `position` with `border` radius fits either
   * the whole terrain bounds or the playable-rect bounds.
   */
  bool STIMap::IsWithin(
    const moho::math::Vector3f& position,
    const float border,
    const bool wholeMap
  ) const
  {
    return ground::IsWithin(*mHeightField, mPlayableRect, position, border, wholeMap);
  }

  /**
   * unsigned int x, unsigned int z, unsigned char type
   *
   * Writes terrain type map byte for one in-bounds cell.
   */
  void STIMap::SetTerrainType(
    const std::uint32_t x,
    const std::uint32_t z,
    const std::uint8_t type
  )
  {
    CHeightField* const field = mHeightField.get();
    if (!field || !mTerrainType.data) {
      return;
    }

    if (field->width <= 0 || field->height <= 0) {
      return;
    }

    if (x < static_cast<std::uint32_t>(field->width - 1) && z < static_cast<std::uint32_t>(field->height - 1)) {
      if (x >= static_cast<std::uint32_t>(mTerrainType.width) || z >= static_cast<std::uint32_t>(mTerrainType.height)) {
        scfa::HandleAssertFailure("invariant broken: x < mSizeX && y < mSizeY", 135, __FILE__);
      }

      const std::size_t index = static_cast<std::size_t>(z) * static_cast<std::size_t>(mTerrainType.width) + x;
      mTerrainType.data[index] = type;
      ++mTerrainTypeRevision;
      const auto cellX = static_cast<std::int32_t>(x);
      const auto cellZ = static_cast<std::int32_t>(z);
      UNIT_NoteGround(scfa::Rect2i{cellX, cellZ, cellX + 1, cellZ + 1});
    }
  }

  void STIMap::SetTerrainTypeRect(
    const scfa::Rect2i& rect,
    const std::uint8_t type
  )
  {
    const scfa::Rect2i cells{
      std::max(rect.x0, 0),
      std::max(rect.z0, 0),
      std::min(rect.x1, mTerrainType.width),
      std::min(rect.z1, mTerrainType.height)
    };
    if (mTerrainType.data == nullptr || cells.x0 >= cells.x1 || cells.z0 >= cells.z1) {
      return;
    }
    for (std::int32_t z = cells.z0; z < cells.z1; ++z) {
      const std::size_t row = static_cast<std::size_t>(z) * static_cast<std::size_t>(mTerrainType.width);
      std::fill_n(mTerrainType.data + row + cells.x0, cells.x1 - cells.x0, type);
    }
    // Added in our engine implementation: what was worked out from the types is told, as by one cell's change.
    ++mTerrainTypeRevision;
    UNIT_NoteGround(cells);
  }

  /**
   * unsigned int z, unsigned int x
   *
   * Returns whether terrain cell `(x,z)` is blocked by map terrain-type flags.
   */
  bool STIMap::IsBlockingTerrain(
    const std::uint32_t z,
    const std::uint32_t x
  ) const
  {
    return ground::IsBlocking(*mHeightField, mTerrainType.data, mTerrainType.width, mBlocking, z, x);
  }

  /**
   * Computes terrain/water/slope occupancy caps for one footprint origin.
   */
  EOccupancyCaps STIMap::OccupancyCapsOfFootprintAt(
    const SOCellPos& pos,
    const SFootprint& footprint
  ) const
  {
    const CHeightField* const field = mHeightField.get();
    const std::uint32_t x = static_cast<std::uint32_t>(static_cast<std::int32_t>(pos.x));
    const std::uint32_t z = static_cast<std::uint32_t>(static_cast<std::int32_t>(pos.z));
    if (
      x >= static_cast<std::uint32_t>(field->width - 1) || z >= static_cast<std::uint32_t>(field->height - 1) ||
      IsBlockingTerrain(z, x)
    ) {
      return static_cast<EOccupancyCaps>(0u);
    }
    // Added in our engine implementation (rivers): the cell is a fall.
    if (mWaterBodies && mWaterBodies->IsFallCell(static_cast<std::int32_t>(x), static_cast<std::int32_t>(z))) {
      return static_cast<EOccupancyCaps>(0u);
    }

    const float waterElevation = (mWaterEnabled != 0u) ? mWaterElevation : kNoWaterElevation;
    const std::size_t row0 = static_cast<std::size_t>(z) * static_cast<std::size_t>(field->width);
    const std::size_t row1 = static_cast<std::size_t>(z + 1u) * static_cast<std::size_t>(field->width);

    const std::uint16_t h00 = field->data[row0 + x];
    const std::uint16_t h10 = field->data[row0 + x + 1u];
    const std::uint16_t h01 = field->data[row1 + x];
    const std::uint16_t h11 = field->data[row1 + x + 1u];

    const std::uint16_t minHeight = std::min(std::min(h00, h10), std::min(h01, h11));
    const std::uint16_t maxHeight = std::max(std::max(h00, h10), std::max(h01, h11));

    std::uint8_t capsMask = OccupancyMask(footprint.mOccupancyCaps);
    if (mWaterBodies) {
      // Added in our engine implementation: each corner under its own water
      // level.
      const WaterDepthRange depth =
        WaterDepthUnder(*this, static_cast<std::int32_t>(x), static_cast<std::int32_t>(z), 1, 1);
      capsMask = ApplyWaterDepthRange(capsMask, footprint, depth);
    } else {
      if (footprint.mMinWaterDepth > (waterElevation - static_cast<float>(maxHeight) * kHeightWordScale)) {
        capsMask = RemoveCaps(capsMask, kOccWaterSubSeabed);
      }
      if ((waterElevation - static_cast<float>(minHeight) * kHeightWordScale) > footprint.mMaxWaterDepth) {
        capsMask = RemoveCaps(capsMask, kOccLandSeabed);
      }
    }

    if ((capsMask & kOccLandSeabed) != 0u && footprint.mMaxSlope != 0.0f) {
      int maxDelta = std::abs(static_cast<int>(h11) - static_cast<int>(h01));
      maxDelta = std::max(maxDelta, std::abs(static_cast<int>(h11) - static_cast<int>(h10)));
      maxDelta = std::max(maxDelta, std::abs(static_cast<int>(h01) - static_cast<int>(h00)));
      maxDelta = std::max(maxDelta, std::abs(static_cast<int>(h10) - static_cast<int>(h00)));
      if (static_cast<float>(maxDelta) * kHeightWordScale > footprint.mMaxSlope) {
        capsMask = RemoveCaps(capsMask, kOccLandSeabed);
      }
    }

    return ToOccupancyCaps(capsMask);
  }

  /**
   * Loads `/lua/TerrainTypes.lua`, filters valid entries by `TypeCode`, then
   * writes terrain type descriptors + blocking flags.
   */
  void STIMap::LoadTerrainTypes(
    LuaPlus::LuaState* state
  )
  {
    if (!state) {
      scfa::Warnf("No terrain types exist.");
      return;
    }

    LuaPlus::LuaObject scriptEnv{};
    scriptEnv.AssignNewTable(state, 0, 0);

    // The engine loader, with `scriptEnv` as the script's globals table, so
    // `TerrainTypes` is read back out of a table private to this load rather
    // than out of the shared module cache.
    if (!moho::SCR_LuaDoScript(state, "/lua/TerrainTypes.lua", &scriptEnv)) {
      scfa::Warnf("No terrain types exist.");
      return;
    }

    LuaPlus::LuaObject terrainTypesTable = moho::SCR_GetLuaTableField(state, scriptEnv, "TerrainTypes");
    if (!terrainTypesTable || !terrainTypesTable.IsTable()) {
      scriptEnv.Reset();
      return;
    }

    fa::vector<LuaPlus::LuaObject> parsedEntries{};
    for (LuaPlus::LuaTableIterator iter(&terrainTypesTable, 1); !iter.m_isDone; iter.Next()) {
      LuaPlus::LuaObject entry = iter.GetValue();
      if (!entry || !entry.IsTable()) {
        continue;
      }

      LuaPlus::LuaObject typeCodeObj = moho::SCR_GetLuaTableField(state, entry, "TypeCode");
      if (typeCodeObj.IsNil()) {
        continue;
      }

      parsedEntries.push_back(entry);
    }

    LuaPlus::LuaObject defaultTerrainType(state);
    ConstructTerrainTypes(mTerrainTypes, static_cast<std::uint32_t>(kTerrainTypeCount), defaultTerrainType);

    for (LuaPlus::LuaObject* it = parsedEntries.begin(); it != parsedEntries.end(); ++it) {
      LuaPlus::LuaObject typeCodeObj = moho::SCR_GetLuaTableField(state, *it, "TypeCode");
      const std::uint8_t typeCode = static_cast<std::uint8_t>(static_cast<int>(typeCodeObj.GetNumber()));
      mTerrainTypes.ttvec.begin()[typeCode] = *it;

      LuaPlus::LuaObject blockingObj = moho::SCR_GetLuaTableField(state, *it, "Blocking");
      if (!blockingObj.IsNil() && blockingObj.GetBoolean()) {
        mBlocking[typeCode] = 1u;
      }
    }
    ++mTerrainTypeRevision;

    scriptEnv.Reset();
  }

  /**
   * unsigned int x, unsigned int z
   *
   * Returns terrain-type Lua descriptor for cell `(x,z)`, defaulting to type `1`.
   */
  LuaPlus::LuaObject STIMap::GetTerrainType(
    const std::uint32_t x,
    const std::uint32_t z
  ) const
  {
    std::uint8_t terrainType = 1u;

    CHeightField* const field = mHeightField.get();
    if (
      field && mTerrainType.data && field->width > 0 && field->height > 0 &&
      x < static_cast<std::uint32_t>(field->width - 1) && z < static_cast<std::uint32_t>(field->height - 1)
    ) {
      const std::size_t index =
        static_cast<std::size_t>(x) + static_cast<std::size_t>(z) * static_cast<std::size_t>(mTerrainType.width);
      terrainType = mTerrainType.data[index];

      // Added in our engine implementation (rivers): a fall reports the first blocking terrain type, so
      // a navigation mesh built from `GetTerrainType(x, z).Blocking` (FAF's NavGenerator) agrees with
      // the occupancy check.
      if (
        mWaterBodies && mWaterBodies->HasFalls() &&
        mWaterBodies->IsFallCell(static_cast<std::int32_t>(x), static_cast<std::int32_t>(z))
      ) {
        for (std::size_t type = 0; type < kTerrainTypeCount; ++type) {
          if (mBlocking[type] != 0u) {
            terrainType = static_cast<std::uint8_t>(type);
            break;
          }
        }
      }
    }

    return GetTerrainType(terrainType);
  }

  /**
   * unsigned char typeIndex
   *
   * Returns terrain-type Lua descriptor by direct type index.
   */
  LuaPlus::LuaObject STIMap::GetTerrainType(
    const std::uint8_t typeIndex
  ) const
  {
    if (mTerrainTypes.ttvec.begin() == nullptr) {
      return {};
    }
    return LuaPlus::LuaObject(mTerrainTypes.ttvec.begin()[typeIndex]);
  }

  /**
   * float x, float z
   *
   * Reads optional per-terrain-type `HeightOffset`; defaults to 0.0f.
   */
  float STIMap::GetTerrainTypeOffset(
    const float x,
    const float z
  ) const
  {
    float value = 0.0f;

    // Both coordinates go through x87 `fistp qword` with truncation and keep
    // the low dword, so a negative coordinate wraps to a huge unsigned index
    // (and falls back to type 1) instead of saturating.
    LuaPlus::LuaObject terrainType = GetTerrainType(
      static_cast<std::uint32_t>(static_cast<std::int64_t>(x)), static_cast<std::uint32_t>(static_cast<std::int64_t>(z))
    );
    if (terrainType.IsTable()) {
      LuaPlus::LuaState* const state = terrainType.GetActiveState();
      LuaPlus::LuaObject heightOffset = moho::SCR_GetLuaTableField(state, terrainType, "HeightOffset");
      if (!heightOffset.IsNil()) {
        value = static_cast<float>(heightOffset.GetNumber());
      }
    }

    return value;
  }

  /**
   * Returns terrain normal sampled from the backing height field at `(x, z)`.
   */
  moho::math::Vector3f STIMap::GetTerrainNormal(
    const float x,
    const float z
  ) const
  {
    return mHeightField.get()->GetNormal(x, z);
  }

  /**
   * Returns map world bounds from coarsest height tier and extends top Y by water level.
   */
  moho::math::AxisAlignedBox3f STIMap::GetBounds3D() const
  {
    moho::math::AxisAlignedBox3f out{};
    CHeightField* const field = mHeightField.get();
    if (!field) {
      return out;
    }

    const std::int32_t tierCount =
      field->mGrids.begin() ? static_cast<std::int32_t>(field->mGrids.end() - field->mGrids.begin()) : 0;
    out = field->GetTierBox(0, 0, tierCount);

    if (mWaterEnabled != 0u && mWaterElevation > out.Max.y) {
      out.Max.y = mWaterElevation;
    }
    // Added in our engine implementation: water bodies above the terrain's top.
    if (mWaterBodies && mWaterBodies->HighestLevel() > out.Max.y) {
      out.Max.y = mWaterBodies->HighestLevel();
    }
    return out;
  }

  /**
   * Intersects line segment against terrain/water and falls back to plane hit when needed.
   */
  moho::math::Vector3f STIMap::SurfaceIntersection(
    const GeomLine3& line,
    CColHitResult* res
  ) const
  {
    CHeightField* const field = mHeightField.get();
    if (!field) {
      return moho::math::Vector3f::NaN();
    }

    if (mWaterBodies) {
      return SurfaceIntersectionWithWaterBodies(line, res);
    }

    if (mWaterEnabled == 0u) {
      const std::int32_t tierCount =
        field->mGrids.begin() ? static_cast<std::int32_t>(field->mGrids.end() - field->mGrids.begin()) : 0;
      const moho::math::AxisAlignedBox3f terrainBounds = field->GetTierBox(0, 0, tierCount);
      const moho::math::Vector3f terrainHit = IntersectHeightFieldAndMarkTerrainHit(*field, line, res);

      if (moho::math::Vector3f::IsntNaN(terrainHit) && terrainHit.y > terrainBounds.Min.y) {
        return terrainHit;
      }

      VecDist plane{};
      plane.dir.x = 0.0f;
      plane.dir.y = 1.0f;
      plane.dir.z = 0.0f;
      plane.dist = terrainBounds.Min.y;
      if (res) {
        res->hitKind = 3;
      }
      return PlaneIntersection(line, plane, static_cast<CGeomHitResult*>(res));
    }

    if (line.closest > -std::numeric_limits<float>::max()) {
      const moho::math::Vector3f closestPoint = PointOnLine(line, line.closest);
      if (mWaterElevation > closestPoint.y) {
        if (res) {
          res->distance = line.closest;
        }
        return closestPoint;
      }
    }

    const moho::math::Vector3f terrainHit = IntersectHeightFieldAndMarkTerrainHit(*field, line, res);

    if (terrainHit.y < mWaterElevation || !moho::math::Vector3f::IsntNaN(terrainHit)) {
      VecDist plane{};
      plane.dir.x = 0.0f;
      plane.dir.y = 1.0f;
      plane.dir.z = 0.0f;
      plane.dist = mWaterElevation;
      if (res) {
        res->hitKind = 3;
      }
      return PlaneIntersection(line, plane, static_cast<CGeomHitResult*>(res));
    }

    if (res) {
      res->hitKind = 1;
    }
    return terrainHit;
  }

  /**
   * Added in our engine implementation (water bodies): `SurfaceIntersection` when water lies at more than one level.
   * The line hits the first water surface it enters before the terrain: the sea's or a body's plane.
   */
  moho::math::Vector3f STIMap::SurfaceIntersectionWithWaterBodies(
    const GeomLine3& line,
    CColHitResult* const res
  ) const
  {
    CHeightField& field = *mHeightField;
    if (line.closest > -std::numeric_limits<float>::max()) {
      const moho::math::Vector3f closestPoint = PointOnLine(line, line.closest);
      if (GetWaterElevationAt(closestPoint.x, closestPoint.z) > closestPoint.y) {
        if (res) {
          res->distance = line.closest;
        }
        return closestPoint;
      }
    }

    CColHitResult terrainResult{};
    const moho::math::Vector3f terrainHit = IntersectHeightFieldAndMarkTerrainHit(field, line, &terrainResult);
    const bool terrainFound = moho::math::Vector3f::IsntNaN(terrainHit);

    bool waterFound = false;
    moho::math::Vector3f waterHit{};
    CGeomHitResult waterResult{};
    const auto tryLevel = [&](const float level) {
      if (!(level > kWaterBodyNoWater)) {
        return;
      }
      VecDist plane{};
      plane.dir.x = 0.0f;
      plane.dir.y = 1.0f;
      plane.dir.z = 0.0f;
      plane.dist = level;
      CGeomHitResult hit{};
      const moho::math::Vector3f point = PlaneIntersection(line, plane, &hit);
      if (!moho::math::Vector3f::IsntNaN(point) || GetWaterElevationAt(point.x, point.z) != level) {
        return;
      }
      if (terrainFound && !(hit.distance < terrainResult.distance)) {
        return;
      }
      if (!waterFound || hit.distance < waterResult.distance) {
        waterFound = true;
        waterHit = point;
        waterResult = hit;
      }
    };
    // A river's surface is not a plane: the line is followed over the river's cells until it goes under
    // the surface there (fixed steps of half a unit across the ground, then a bisection; float
    // arithmetic only, as the sim needs).
    const auto tryRiver = [&](const std::uint8_t number) {
      const SWaterBody& body = mWaterBodies->Body(number);
      if (body.cellCount == 0u) {
        return;
      }
      float ta = line.closest;
      // A hit at or beyond the ground does not count (below), so the march ends at it.
      float tb = terrainFound ? std::min(line.farthest, terrainResult.distance) : line.farthest;
      const auto clip = [&](const float start, const float direction, const float low, const float high) {
        if (direction == 0.0f) {
          if (!(start >= low && start <= high)) {
            tb = -std::numeric_limits<float>::infinity();
          }
          return;
        }
        const float t0 = (low - start) / direction;
        const float t1 = (high - start) / direction;
        ta = std::max(ta, std::min(t0, t1));
        tb = std::min(tb, std::max(t0, t1));
      };
      // A unit beyond the river's levels at both ends: the stored levels are rounded (to 1/128), so a line cut exactly
      // at the lowest level could stop short of the surface and go on to the bed.
      constexpr float kLevelSlack = 1.0f;
      clip(line.pos.y, line.dir.y, body.levelMin - kLevelSlack, body.levelMax + kLevelSlack);
      clip(line.pos.x, line.dir.x, static_cast<float>(body.x0), static_cast<float>(body.x1));
      clip(line.pos.z, line.dir.z, static_cast<float>(body.z0), static_cast<float>(body.z1));
      if (!std::isfinite(ta) || !std::isfinite(tb) || ta > tb) {
        return;
      }
      const float cellsX = static_cast<float>(mWaterBodies->CellWidth());
      const float cellsZ = static_cast<float>(mWaterBodies->CellHeight());
      const auto under = [&](const float t) {
        const moho::math::Vector3f point = PointOnLine(line, t);
        if (!(point.x >= 0.0f && point.x < cellsX && point.z >= 0.0f && point.z < cellsZ)) {
          return false;
        }
        if (
          mWaterBodies->BodyOfCell(static_cast<std::int32_t>(point.x), static_cast<std::int32_t>(point.z)) != number
        ) {
          return false;
        }
        return point.y <= mWaterBodies->LevelAt(point.x, point.z, kWaterBodyNoWater);
      };

      constexpr float kHorizontalStep = 0.5f;
      constexpr std::int32_t kMaxSteps = 8192;
      const float horizontal = std::sqrt((line.dir.x * line.dir.x) + (line.dir.z * line.dir.z));
      const float length = tb - ta;
      const float wanted = std::ceil((length * horizontal) / kHorizontalStep);
      const std::int32_t steps =
        wanted >= static_cast<float>(kMaxSteps) ? kMaxSteps : std::max(1, static_cast<std::int32_t>(wanted));

      float hitT = 0.0f;
      bool hit = false;
      float previous = ta;
      for (std::int32_t index = 0; index <= steps; ++index) {
        const float t = index == steps ? tb : ta + (length * (static_cast<float>(index) / static_cast<float>(steps)));
        if (under(t)) {
          hit = true;
          float outside = previous;
          float inside = t;
          for (std::int32_t pass = 0; index != 0 && pass < 20; ++pass) {
            const float middle = outside + ((inside - outside) * 0.5f);
            if (under(middle)) {
              inside = middle;
            } else {
              outside = middle;
            }
          }
          hitT = inside;
          break;
        }
        previous = t;
      }
      if (!hit) {
        return;
      }
      if (terrainFound && !(hitT < terrainResult.distance)) {
        return;
      }
      if (!waterFound || hitT < waterResult.distance) {
        waterFound = true;
        waterHit = PointOnLine(line, hitT);
        waterResult = {};
        waterResult.distance = hitT;
      }
    };

    tryLevel(mWaterEnabled != 0u ? mWaterElevation : kWaterBodyNoWater);
    for (std::size_t number = 1; number <= mWaterBodies->BodyCount(); ++number) {
      if (mWaterBodies->IsRiver(static_cast<std::uint8_t>(number))) {
        tryRiver(static_cast<std::uint8_t>(number));
      } else {
        tryLevel(mWaterBodies->Body(static_cast<std::uint8_t>(number)).elevation);
      }
    }

    if (waterFound) {
      if (res) {
        res->distance = waterResult.distance;
        res->hitKind = 3;
      }
      return waterHit;
    }
    if (terrainFound) {
      if (res) {
        *res = terrainResult;
        res->hitKind = 1;
      }
      return terrainHit;
    }

    // Nothing hit: the plane under the lowest terrain, as the single-level code without water.
    const std::int32_t tierCount =
      field.mGrids.begin() ? static_cast<std::int32_t>(field.mGrids.end() - field.mGrids.begin()) : 0;
    VecDist plane{};
    plane.dir.x = 0.0f;
    plane.dir.y = 1.0f;
    plane.dir.z = 0.0f;
    plane.dist = field.GetTierBox(0, 0, tierCount).Min.y;
    if (res) {
      res->hitKind = 3;
    }
    return PlaneIntersection(line, plane, static_cast<CGeomHitResult*>(res));
  }

  /**
   * Returns whether terrain elevation at `position` is above the active water
   * elevation (or `-10000.0f` when water is disabled).
   */
  bool STIMap::AboveWater(
    const moho::math::Vector3f& position
  ) const
  {
    const float terrainElevation = mHeightField->GetElevation(position.x, position.z);
    const float waterElevation =
      GetWaterElevationAt(position.x, position.z); // Added in our engine implementation: per position
    return terrainElevation > waterElevation;
  }

  /**
   * Truncates world-space `x/z` to ints and checks they lie inside
   * `mPlayableRect` using `[min,max)` bounds.
   */
  bool STIMap::IsPlayable(
    const moho::math::Vector3f& position
  ) const
  {
    const std::int32_t z = static_cast<std::int32_t>(position.z);
    const std::int32_t x = static_cast<std::int32_t>(position.x);
    return x >= mPlayableRect.x0 && x < mPlayableRect.x1 && z >= mPlayableRect.z0 && z < mPlayableRect.z1;
  }

  /**
   * Samples terrain elevation at world `(x,z)` and applies map water-floor
   * clamping when water is enabled.
   */
  float STIMap::GetSurface(
    const float x,
    const float z
  ) const
  {
    const float terrainElevation = mHeightField->GetElevation(x, z);
    // Added in our engine implementation: the water level at (x, z); -10000 without water, which
    // no terrain is under.
    const float waterElevation = GetWaterElevationAt(x, z);
    return waterElevation > terrainElevation ? waterElevation : terrainElevation;
  }

  /**
   * Returns max(terrain elevation, water elevation when water is enabled).
   */
  float STIMap::GetSurface(
    const moho::math::Vector3f& position
  ) const
  {
    return GetSurface(position.x, position.z);
  }

  /**
   * Samples terrain ahead of movement. For short lookahead ranges it reads direct elevation; for long ranges it samples
   * tier max-bounds and then applies water-floor policy when the mover cannot fly in water.
   */
  float STIMap::LookAheadForMaxTerrain(
    const moho::math::Vector3f& position,
    const bool flyInWater,
    const float lookahead
  ) const
  {
    const float terrain = ground::HighestAround(*mHeightField, position, lookahead);
    if (flyInWater) {
      return terrain;
    }

    // Added in our engine implementation: the water level at the position; -10000 without water.
    const float waterElevation = GetWaterElevationAt(position.x, position.z);
    return (waterElevation > terrain) ? waterElevation : terrain;
  }

  /**
   * Computes dynamic occupancy caps for multi-cell footprints using terrain,
   * blocking-map, depth, and slope checks.
   */
  EOccupancyCaps OCCUPY_MobileCheck(
    const SFootprint& footprint,
    const STIMap& map,
    const SOCellPos& pos
  )
  {
    const float waterElevation = map.mWaterEnabled != 0u ? map.mWaterElevation : kNoWaterElevation;
    return ground::MobileCheck(
      footprint,
      *map.mHeightField,
      map.mTerrainType.data,
      map.mTerrainType.width,
      map.mBlocking,
      pos,
      [&](
        std::uint8_t& capsMask,
        const std::uint32_t minHeight,
        const std::uint32_t maxHeight,
        const int x0,
        const int z0,
        const int x1,
        const int z1
      ) {
      if (map.mWaterBodies) {
        // Added in our engine implementation (rivers): the footprint covers a
        // fall.
        if (FootprintTouchesFall(*map.mWaterBodies, x0, z0, x1, z1)) {
          return false;
        }
        // Added in our engine implementation: each vertex under its own water
        // level.
        const WaterDepthRange depth = WaterDepthUnder(map, x0, z0, x1 - x0, z1 - z0);
        capsMask = ApplyWaterDepthRange(capsMask, footprint, depth);
      } else {
        capsMask = ground::CapsUnderLevel(capsMask, footprint, waterElevation, minHeight, maxHeight);
      }
      return true;
    }
    );
  }

  /**
   * Converts world-space center coordinates to footprint-origin grid cell.
   */
  SOCellPos SFootprint::ToCellPos(
    const moho::math::Vector3f& worldPos
  ) const
  {
    SOCellPos cellPos{};
    const float originX = worldPos.x - (static_cast<float>(mSizeX) * 0.5f);
    const float originZ = worldPos.z - (static_cast<float>(mSizeZ) * 0.5f);
    cellPos.x = static_cast<std::int16_t>(std::lrintf(originX));
    cellPos.z = static_cast<std::int16_t>(std::lrintf(originZ));
    return cellPos;
  }

  /**
   * Computes footprint origin cell from world-space center coordinates and
   * forwards to `OCCUPY_FootprintFits(..., OC_ANY)`.
   */
  EOccupancyCaps SFootprint::FitsAt(
    const SCoordsVec2& worldPos,
    const COGrid& grid
  ) const
  {
    const SOCellPos cellPos = ToCellPos(moho::math::Vector3f{worldPos.x, 0.0f, worldPos.z});
    return OCCUPY_FootprintFits(grid, cellPos, *this, EOccupancyCaps::OC_ANY);
  }

  /**
   * Applies single-cell occupancy filtering against terrain/water occupation bitmaps.
   */
  EOccupancyCaps OCCUPY_Filter(
    const SFootprint& footprint,
    const COGrid& grid,
    const SOCellPos& pos,
    EOccupancyCaps occupancyCaps
  )
  {
    EOccupancyCaps caps = occupancyCaps;
    if (caps == EOccupancyCaps::OC_ANY) {
      caps = grid.sim->mMapData->OccupancyCapsOfFootprintAt(pos, footprint);
    }

    return ground::CapsNotOccupied(grid.terrainOccupation, grid.waterOccupation, pos, footprint, caps, true);
  }

  namespace
  {
    /**
     * The lowest height word or height difference for which `holds` is true; it stays true for all above.
     */
    template <class Holds>
    [[nodiscard]] std::int32_t LowestWord(
      const Holds& holds
    )
    {
      std::int32_t low = 0;
      std::int32_t high = 0x10000; // no word
      while (low < high) {
        const std::int32_t middle = (low + high) / 2;
        if (holds(static_cast<float>(middle) * kHeightWordScale)) {
          high = middle;
        } else {
          low = middle + 1;
        }
      }
      return low;
    }
  } // namespace

  void OCCUPY_ClosedCells(
    const SFootprint& footprint,
    const COGrid& grid,
    const int x,
    const int z,
    const std::uint32_t count,
    const std::uint32_t rows,
    std::uint32_t* const closed
  )
  {
    constexpr std::uint32_t kMost = 32u;
    const STIMap& map = *grid.sim->mMapData;
    const CHeightField& field = *map.mHeightField;
    const int endX = x + static_cast<int>(count);
    const int endZ = z + static_cast<int>(rows);
    const auto holds = [&](const scfa::BitArray2D& bits) {
      return endX <= bits.width && endZ <= bits.height;
    };
    if (
      x < 0 || z < 0 || endX > field.width - 1 || endZ > field.height - 1 || count > kMost || map.mWaterBodies ||
      !holds(grid.terrainOccupation) || !holds(grid.waterOccupation)
    ) {
      for (std::uint32_t row = 0; row < rows; ++row) {
        closed[row] = 0u;
        for (std::uint32_t at = 0; at < count; ++at) {
          const SOCellPos cell{
            static_cast<std::int16_t>(x + static_cast<int>(at)), static_cast<std::int16_t>(z + static_cast<int>(row))
          };
          if (std::to_underlying(OCCUPY_Filter(footprint, grid, cell, EOccupancyCaps::OC_ANY)) == 0u) {
            closed[row] |= 1u << at;
          }
        }
      }
      return;
    }

    // Each test of `OccupancyCapsOfFootprintAt` turns once as the heights grow: where, is all a cell needs to know.
    const float water = (map.mWaterEnabled != 0u) ? map.mWaterElevation : kNoWaterElevation;
    const std::int32_t shallowFrom = LowestWord([&](const float height) {
      return footprint.mMinWaterDepth > (water - height);
    });
    const std::int32_t deepBelow = LowestWord([&](const float height) {
      return !((water - height) > footprint.mMaxWaterDepth);
    });
    const std::int32_t steepFrom = LowestWord([&](const float height) {
      return footprint.mMaxSlope != 0.0f && height > footprint.mMaxSlope;
    });
    const std::uint32_t caps = OccupancyMask(footprint.mOccupancyCaps);
    const std::uint32_t standsOnGround = (static_cast<std::uint8_t>(footprint.mFlags) &
                                          static_cast<std::uint8_t>(EFootprintFlags::FPFLAG_IgnoreStructures)) == 0u
      ? 1u
      : 0u;

    for (std::uint32_t row = 0; row < rows; ++row) {
      const auto cellZ = static_cast<std::size_t>(z) + row;
      const std::uint16_t* const upper = field.data + cellZ * static_cast<std::size_t>(field.width) + x;
      const std::uint16_t* const lower = upper + field.width;
      std::array<std::uint32_t, kMost> left;
      for (std::uint32_t at = 0; at < count; ++at) {
        const std::int32_t h00 = upper[at];
        const std::int32_t h10 = upper[at + 1u];
        const std::int32_t h01 = lower[at];
        const std::int32_t h11 = lower[at + 1u];
        const std::int32_t lowest = std::min(std::min(h00, h10), std::min(h01, h11));
        const std::int32_t highest = std::max(std::max(h00, h10), std::max(h01, h11));
        const std::int32_t steepest = std::max(
          std::max(std::abs(h11 - h01), std::abs(h11 - h10)), std::max(std::abs(h01 - h00), std::abs(h10 - h00))
        );
        std::uint32_t mask = caps;
        mask &= highest >= shallowFrom ? ~std::uint32_t{kOccWaterSubSeabed} : ~0u;
        mask &= lowest < deepBelow || steepest >= steepFrom ? ~std::uint32_t{kOccLandSeabed} : ~0u;
        left[at] = mask;
      }

      const std::size_t word = (cellZ >> 5) * static_cast<std::size_t>(grid.terrainOccupation.width) + x;
      const std::int32_t* const land = grid.terrainOccupation.ptr + word;
      const std::int32_t* const surface =
        grid.waterOccupation.ptr + (cellZ >> 5) * static_cast<std::size_t>(grid.waterOccupation.width) + x;
      const std::uint32_t bit = static_cast<std::uint32_t>(cellZ & 31u);
      for (std::uint32_t at = 0; at < count; ++at) {
        const std::uint32_t onGround = (static_cast<std::uint32_t>(land[at]) >> bit) & standsOnGround;
        const std::uint32_t onWater = (static_cast<std::uint32_t>(surface[at]) >> bit) & 1u;
        left[at] &= ~(onGround * ground::kLandSeabed) & ~(onWater * ground::kWater);
      }

      const std::uint8_t* const types =
        map.mTerrainType.data + cellZ * static_cast<std::size_t>(map.mTerrainType.width) + x;
      std::uint32_t none = 0u;
      for (std::uint32_t at = 0; at < count; ++at) {
        none |= (left[at] == 0u || map.mBlocking[types[at]] != 0u ? 1u : 0u) << at;
      }
      closed[row] = none;
    }
  }

  namespace
  {
    /**
     * Bit n of each row takes the bits n to n + `count` - 1 of `count` rows from it on.
     */
    template <std::size_t Rows>
    [[nodiscard]] std::uint64_t AnyBitUnder(
      const std::array<std::uint64_t, Rows>& rows,
      const std::size_t row,
      const std::int32_t countX,
      const std::int32_t countZ
    ) noexcept
    {
      std::uint64_t bits = 0u;
      for (std::int32_t z = 0; z < countZ; ++z) {
        bits |= rows[row + static_cast<std::size_t>(z)];
      }
      std::int32_t covered = 1;
      for (; covered * 2 <= countX; covered *= 2) {
        bits |= bits >> covered;
      }
      return bits | (bits >> (countX - covered));
    }
  } // namespace

  void OCCUPY_FitCells(
    const SFootprint& footprint,
    const EFitsAs as,
    const COGrid& grid,
    const std::int32_t x,
    const std::int32_t z,
    std::array<std::uint32_t, CFootprintFits::kSide>& fits
  )
  {
    constexpr std::int32_t kSide = CFootprintFits::kSide;
    constexpr std::size_t kMostRows = static_cast<std::size_t>(kSide + CFootprintFits::kLongestSide);
    const STIMap& map = *grid.sim->mMapData;
    const CHeightField& field = *map.mHeightField;
    const std::int32_t cellsX = field.width - 1;
    const std::int32_t cellsZ = field.height - 1;
    const std::int32_t sizeX = footprint.mSizeX;
    const std::int32_t sizeZ = footprint.mSizeZ;
    const bool oneType = as == EFitsAs::Place && sizeX == 1 && sizeZ == 1;

    // Every limit turns once as the heights grow, and a footprint is refused as soon as one of its corners, edges or
    // cells is past it: so each limit is a bit, and a footprint asks whether any bit under it is set.
    const float water = map.mWaterEnabled != 0u ? map.mWaterElevation : kNoWaterElevation;
    const std::int32_t shallowFrom = LowestWord([&](const float height) {
      return footprint.mMinWaterDepth > (water - height);
    });
    const std::int32_t deepBelow = LowestWord([&](const float height) {
      return !((water - height) > footprint.mMaxWaterDepth);
    });
    const std::int32_t steepFrom = LowestWord([&](const float height) {
      return footprint.mMaxSlope != 0.0f && height > footprint.mMaxSlope;
    });

    std::array<std::uint64_t, kMostRows> blocked; // corner: its terrain type, or it lies off the map
    std::array<std::uint64_t, kMostRows> shallow; // corner
    std::array<std::uint64_t, kMostRows> deep;    // corner
    std::array<std::uint64_t, kMostRows> steepX;  // the edge from a corner to the next one in x
    std::array<std::uint64_t, kMostRows> steepZ;  // the same in z
    std::array<std::uint64_t, kMostRows> onLand;  // cell: a structure on the ground
    std::array<std::uint64_t, kMostRows> onWater; // cell: a structure on the water
    const std::int32_t columns = kSide + sizeX;
    const std::int32_t rows = kSide + sizeZ;
    // The corners with a height, and those before the last ones, which are cells too.
    const std::int32_t firstX = std::max(0, -x);
    const std::int32_t lastHeightX = std::min(columns, cellsX + 1 - x);
    const std::int32_t lastCellX = std::min(columns, cellsX - x);
    for (std::int32_t row = 0; row < rows; ++row) {
      const auto at = static_cast<std::size_t>(row);
      blocked[at] = ~std::uint64_t{0u};
      shallow[at] = deep[at] = steepX[at] = steepZ[at] = onLand[at] = onWater[at] = 0u;
      const std::int32_t cornerZ = z + row;
      if (cornerZ < 0 || cornerZ > cellsZ) {
        continue;
      }
      const std::uint16_t* const heights =
        field.data + static_cast<std::ptrdiff_t>(cornerZ) * static_cast<std::ptrdiff_t>(field.width) + x;
      const std::uint16_t* const below = cornerZ < cellsZ ? heights + field.width : heights;
      for (std::int32_t column = firstX; column < lastHeightX; ++column) {
        const std::int32_t height = heights[column];
        const std::uint64_t bit = std::uint64_t{1u} << column;
        shallow[at] |= height >= shallowFrom ? bit : 0u;
        deep[at] |= height < deepBelow ? bit : 0u;
        steepZ[at] |= std::abs(height - below[column]) >= steepFrom ? bit : 0u;
      }
      for (std::int32_t column = firstX; column < lastCellX; ++column) {
        steepX[at] |= std::abs(heights[column + 1] - heights[column]) >= steepFrom ? std::uint64_t{1u} << column : 0u;
      }
      if (cornerZ >= cellsZ) {
        continue;
      }
      const std::uint8_t* const types = map.mTerrainType.data +
        static_cast<std::ptrdiff_t>(cornerZ) * static_cast<std::ptrdiff_t>(map.mTerrainType.width) + x;
      const std::ptrdiff_t word = static_cast<std::ptrdiff_t>(cornerZ >> 5) * cellsX + x;
      const std::int32_t* const land = grid.terrainOccupation.ptr + word;
      const std::int32_t* const surface = grid.waterOccupation.ptr + word;
      const std::uint32_t shift = static_cast<std::uint32_t>(cornerZ) & 31u;
      for (std::int32_t column = firstX; column < lastCellX; ++column) {
        const std::uint64_t bit = std::uint64_t{1u} << column;
        blocked[at] ^= map.mBlocking[types[column]] == 0u ? bit : 0u;
        onLand[at] |= ((static_cast<std::uint32_t>(land[column]) >> shift) & 1u) != 0u ? bit : 0u;
        onWater[at] |= ((static_cast<std::uint32_t>(surface[column]) >> shift) & 1u) != 0u ? bit : 0u;
      }
    }

    const std::uint32_t dives = as == EFitsAs::Swimmer ? std::to_underlying(EOccupancyCaps::OC_SUB) : 0u;
    const std::uint32_t caps = OccupancyMask(footprint.mOccupancyCaps) & ~dives;
    const auto has = [&](const EOccupancyCaps cap) {
      return (caps & std::to_underlying(cap)) != 0u ? ~std::uint64_t{0u} : std::uint64_t{0u};
    };
    const std::uint64_t standsOnGround = (static_cast<std::uint8_t>(footprint.mFlags) &
                                          static_cast<std::uint8_t>(EFootprintFlags::FPFLAG_IgnoreStructures)) == 0u
      ? ~std::uint64_t{0u}
      : std::uint64_t{0u};
    constexpr std::uint32_t kNeverRefused = ~std::uint32_t{ground::kLandSeabed | ground::kWaterSubSeabed};
    const std::uint64_t others = (caps & kNeverRefused) != 0u ? ~std::uint64_t{0u} : std::uint64_t{0u};
    for (std::size_t row = 0u; row < static_cast<std::size_t>(kSide); ++row) {
      // A place of one cell asks for the terrain type of that cell only, everything else for its corners' too.
      const std::uint64_t noGround = oneType ? blocked[row] : AnyBitUnder(blocked, row, sizeX + 1, sizeZ + 1);
      const std::uint64_t noDepth = AnyBitUnder(shallow, row, sizeX + 1, sizeZ + 1);
      const std::uint64_t noStand = AnyBitUnder(deep, row, sizeX + 1, sizeZ + 1) |
        AnyBitUnder(steepX, row, sizeX, sizeZ + 1) | AnyBitUnder(steepZ, row, sizeX + 1, sizeZ) |
        (AnyBitUnder(onLand, row, sizeX, sizeZ) & standsOnGround);
      const std::uint64_t layers = (has(EOccupancyCaps::OC_LAND) & ~noStand) |
        (has(EOccupancyCaps::OC_SEABED) & ~noStand & ~noDepth) | (has(EOccupancyCaps::OC_SUB) & ~noDepth) |
        (has(EOccupancyCaps::OC_WATER) & ~noDepth & ~AnyBitUnder(onWater, row, sizeX, sizeZ)) | others;
      fits[row] = static_cast<std::uint32_t>(layers & ~noGround);
    }
  }

  std::size_t CFootprintFits::ShapeOf(
    const SFootprint& footprint,
    const EFitsAs as
  )
  {
    const auto isIt = [&](const SShape& shape) {
      const SFootprint& kept = shape.footprint;
      return kept.mSizeX == footprint.mSizeX && kept.mSizeZ == footprint.mSizeZ &&
        kept.mOccupancyCaps == footprint.mOccupancyCaps && kept.mFlags == footprint.mFlags &&
        std::bit_cast<std::uint32_t>(kept.mMaxSlope) == std::bit_cast<std::uint32_t>(footprint.mMaxSlope) &&
        std::bit_cast<std::uint32_t>(kept.mMinWaterDepth) == std::bit_cast<std::uint32_t>(footprint.mMinWaterDepth) &&
        std::bit_cast<std::uint32_t>(kept.mMaxWaterDepth) == std::bit_cast<std::uint32_t>(footprint.mMaxWaterDepth) &&
        shape.as == as;
    };
    if (mLastShape < mShapes.size() && isIt(mShapes[mLastShape])) {
      return mLastShape;
    }
    mLastShape = static_cast<std::size_t>(std::ranges::find_if(mShapes, isIt) - mShapes.begin());
    if (mLastShape == mShapes.size()) {
      SShape& shape = mShapes.emplace_back();
      shape.footprint = footprint;
      shape.as = as;
      shape.tiles.assign(static_cast<std::size_t>(mTilesX) * static_cast<std::size_t>(mTilesZ), 0u);
    }
    return mLastShape;
  }

  std::uint32_t CFootprintFits::Fill(
    SShape& shape,
    const std::size_t place,
    const COGrid& grid
  )
  {
    std::uint32_t kept = 0u;
    if (!mFree.empty()) {
      kept = mFree.back();
      mFree.pop_back();
    } else {
      mTiles.emplace_back();
      kept = static_cast<std::uint32_t>(mTiles.size());
    }
    const auto at = static_cast<std::int32_t>(place);
    OCCUPY_FitCells(
      shape.footprint, shape.as, grid, at % mTilesX * kSide - kMargin, at / mTilesX * kSide - kMargin, mTiles[kept - 1u]
    );
    ++mFilled;
    const bool empty = std::ranges::all_of(mTiles[kept - 1u], [](const std::uint32_t row) {
      return row == 0u;
    });
    shape.tiles[place] = kept | (empty ? kEmpty : 0u);
    return shape.tiles[place];
  }

  bool CFootprintFits::Prepare(
    const COGrid& grid,
    const SFootprint& footprint
  )
  {
    constexpr std::size_t kMostTiles = 8192u; // 1 MB
    constexpr std::size_t kMostShapes = 64u;
    const STIMap& map = *grid.sim->mMapData;
    const CHeightField& field = *map.mHeightField;
    const std::int32_t cellsX = field.width - 1;
    const std::int32_t cellsZ = field.height - 1;
    const auto covers = [&](const scfa::BitArray2D& bits) {
      return bits.width == cellsX && bits.height == cellsZ;
    };
    if (
      map.mWaterBodies || footprint.mSizeX < 1u || footprint.mSizeZ < 1u || footprint.mSizeX > kLongestSide ||
      footprint.mSizeZ > kLongestSide || !covers(grid.terrainOccupation) || !covers(grid.waterOccupation) ||
      map.mTerrainType.width < cellsX || map.mTerrainType.height < cellsZ
    ) {
      return false;
    }

    const SGround ground{
      &field,
      HeightFieldRevision(&field),
      map.mTerrainTypeRevision,
      cellsX,
      cellsZ,
      map.mWaterEnabled != 0u ? map.mWaterElevation : kNoWaterElevation
    };
    if (ground != mGround || mShapes.size() > kMostShapes || mTiles.size() - mFree.size() > kMostTiles) {
      ForgetAll();
      mGround = ground;
      mTilesX = (cellsX + 2 * kMargin + kSide - 1) / kSide;
      mTilesZ = (cellsZ + 2 * kMargin + kSide - 1) / kSide;
    }
    return true;
  }

  const CFootprintFits::Tile* CFootprintFits::TileOf(
    const std::size_t shape,
    const std::uint32_t place,
    const COGrid& grid
  )
  {
    static constexpr Tile kNothingFits{};
    std::uint32_t kept = mShapes[shape].tiles[place];
    if (kept == 0u || (kept & kAsked) != 0u) {
      const std::uint32_t asks = (kept & ~kAsked) + 1u;
      if (asks < kAsksToFill) {
        mShapes[shape].tiles[place] = kAsked | asks;
        return nullptr;
      }
      kept = Fill(mShapes[shape], place, grid);
    }
    return (kept & kEmpty) != 0u ? &kNothingFits : &mTiles[kept - 1u];
  }

  bool CFootprintFits::CAsker::NoneIn(
    const scfa::Rect2i& cells
  )
  {
    // Nothing fits outside the cells that can be asked for.
    const auto tileOf = [](const std::int32_t cell, const std::uint32_t end) {
      return static_cast<std::uint32_t>(std::clamp(cell + kMargin, 0, static_cast<std::int32_t>(end) - 1)) / kTile;
    };
    if (mEndX == 0u || mEndZ == 0u || cells.x0 >= cells.x1 || cells.z0 >= cells.z1) {
      return false;
    }
    const std::uint32_t lastX = tileOf(cells.x1 - 1, mEndX);
    const std::uint32_t lastZ = tileOf(cells.z1 - 1, mEndZ);
    const std::vector<std::uint32_t>& tiles = mTable.mShapes[mShape].tiles;
    for (std::uint32_t z = tileOf(cells.z0, mEndZ); z <= lastZ; ++z) {
      for (std::uint32_t x = tileOf(cells.x0, mEndX); x <= lastX; ++x) {
        if ((tiles[z * mTilesX + x] & kEmpty) == 0u) {
          return false;
        }
      }
    }
    return true;
  }

  CFootprintFits::CAsker::CAsker(
    CFootprintFits& table,
    const COGrid& grid,
    const SFootprint& footprint,
    const EFitsAs as
  )
    : mTable(table)
    , mGrid(grid)
  {
    if (!table.Prepare(grid, footprint)) {
      return;
    }
    // Mostly all three ask the same: only a footprint of one cell fits elsewhere as a walker.
    const bool dives = (OccupancyMask(footprint.mOccupancyCaps) & std::to_underlying(EOccupancyCaps::OC_SUB)) != 0u;
    const bool oneCell = footprint.mSizeX == 1u && footprint.mSizeZ == 1u;
    const EFitsAs walks = as == EFitsAs::Swimmer && !dives ? EFitsAs::Walker : as;
    mShape = table.ShapeOf(footprint, walks == EFitsAs::Walker && !oneCell ? EFitsAs::Place : walks);
    mTilesX = static_cast<std::uint32_t>(table.mTilesX);
    mEndX = static_cast<std::uint32_t>(table.mGround.width + 2 * kMargin);
    mEndZ = static_cast<std::uint32_t>(table.mGround.height + 2 * kMargin);
  }

  bool CFootprintFits::Read(
    const COGrid& grid,
    const SFootprint& footprint,
    const std::int32_t x,
    const std::int32_t z,
    const std::uint32_t count,
    const std::uint32_t rows,
    std::uint64_t* const fits,
    const bool knownOnly
  )
  {
    const std::int32_t endX = x + static_cast<std::int32_t>(count);
    const std::int32_t endZ = z + static_cast<std::int32_t>(rows);
    if (x < -kMargin || z < -kMargin || count > 64u || !Prepare(grid, footprint)) {
      return false;
    }
    if (endX > mGround.width + kMargin || endZ > mGround.height + kMargin) {
      return false;
    }

    SShape& shape = mShapes[ShapeOf(footprint, EFitsAs::Place)];
    std::fill_n(fits, rows, std::uint64_t{0u});
    for (std::int32_t tileZ = (z + kMargin) / kSide; tileZ * kSide - kMargin < endZ; ++tileZ) {
      const std::int32_t fromZ = tileZ * kSide - kMargin;
      for (std::int32_t tileX = (x + kMargin) / kSide; tileX * kSide - kMargin < endX; ++tileX) {
        const std::int32_t fromX = tileX * kSide - kMargin;
        const std::size_t place =
          static_cast<std::size_t>(tileZ) * static_cast<std::size_t>(mTilesX) + static_cast<std::size_t>(tileX);
        std::uint32_t kept = shape.tiles[place];
        if (kept == 0u || (kept & kAsked) != 0u) {
          if (knownOnly) {
            return false;
          }
          kept = Fill(shape, place, grid);
        }
        const Tile& tile = mTiles[(kept & ~kEmpty) - 1u];
        const std::int32_t lastRow = std::min(endZ, fromZ + kSide);
        for (std::int32_t row = std::max(z, fromZ); row < lastRow; ++row) {
          const std::uint64_t bits = tile[static_cast<std::size_t>(row - fromZ)];
          fits[row - z] |= fromX >= x ? bits << (fromX - x) : bits >> (x - fromX);
        }
      }
    }
    if (count < 64u) {
      const std::uint64_t asked = (std::uint64_t{1u} << count) - 1u;
      for (std::uint32_t row = 0u; row < rows; ++row) {
        fits[row] &= asked;
      }
    }
    return true;
  }

  void CFootprintFits::Forget(
    const scfa::Rect2i& cells
  )
  {
    if (mTiles.size() == mFree.size() || cells.x1 <= cells.x0 || cells.z1 <= cells.z0) {
      return;
    }
    for (SShape& shape : mShapes) {
      // A place touches the cells from its own one on, so the first that can lie before them.
      const auto tileOf = [](const std::int32_t cell, const std::int32_t tiles) {
        return std::clamp((std::clamp(cell, -kMargin, 0xFFFF) + kMargin) / kSide, 0, tiles - 1);
      };
      const std::int32_t firstX = tileOf(std::max(cells.x0, 0) - shape.footprint.mSizeX + 1, mTilesX);
      const std::int32_t firstZ = tileOf(std::max(cells.z0, 0) - shape.footprint.mSizeZ + 1, mTilesZ);
      const std::int32_t lastX = tileOf(cells.x1 - 1, mTilesX);
      const std::int32_t lastZ = tileOf(cells.z1 - 1, mTilesZ);
      for (std::int32_t tileZ = firstZ; tileZ <= lastZ; ++tileZ) {
        for (std::int32_t tileX = firstX; tileX <= lastX; ++tileX) {
          std::uint32_t& kept =
            shape.tiles
              [static_cast<std::size_t>(tileZ) * static_cast<std::size_t>(mTilesX) + static_cast<std::size_t>(tileX)];
          if (kept != 0u && (kept & kAsked) == 0u) {
            mFree.push_back(kept & ~kEmpty);
          }
          kept = 0u;
        }
      }
    }
  }

  void CFootprintFits::ForgetHeights(
    const CHeightField& field,
    const std::uint64_t before,
    const scfa::Rect2i& corners
  )
  {
    if (mGround.field != &field || mGround.heights != before) {
      return; // the next question finds another revision and forgets everything
    }
    // A corner belongs to the cells before it too.
    Forget(scfa::Rect2i{corners.x0 - 1, corners.z0 - 1, corners.x1, corners.z1});
    mGround.heights = HeightFieldRevision(&field);
  }

  void CFootprintFits::ForgetTypes(
    const STIMap& map,
    const std::uint32_t before,
    const scfa::Rect2i& cells
  )
  {
    if (mGround.field != map.mHeightField.get() || mGround.types != before) {
      return;
    }
    // A footprint also asks for the types just past its far sides.
    Forget(scfa::Rect2i{cells.x0 - 1, cells.z0 - 1, cells.x1, cells.z1});
    mGround.types = map.mTerrainTypeRevision;
  }

  void CFootprintFits::ForgetAll() noexcept
  {
    mGround = SGround{};
    mShapes.clear();
    mTiles.clear();
    mFree.clear();
  }

  /**
   * Returns occupancy-fit caps for a footprint at one origin using mobile
   * terrain checks plus terrain/water occupation bit arrays.
   */
  EOccupancyCaps OCCUPY_FootprintFits(
    const COGrid& grid,
    const SOCellPos& pos,
    const SFootprint& footprint,
    const EOccupancyCaps occupancyCaps
  )
  {
    const std::uint8_t sizeX = footprint.mSizeX;
    const std::uint8_t sizeZ = footprint.mSizeZ;
    const std::uint8_t sizeMax = sizeX > sizeZ ? sizeX : sizeZ;
    if (sizeMax == 1u) {
      return OCCUPY_Filter(footprint, grid, pos, occupancyCaps);
    }

    EOccupancyCaps caps = occupancyCaps;
    if (caps == EOccupancyCaps::OC_ANY) {
      caps = OCCUPY_MobileCheck(footprint, *grid.sim->mMapData, pos);
    }

    return ground::CapsNotOccupied(grid.terrainOccupation, grid.waterOccupation, pos, footprint, caps, false);
  }

  /**
   * Computes mobile occupancy caps, clears `OC_SUB` for water-layer callers,
   * then forwards the narrowed caps into `OCCUPY_FootprintFits`.
   */
  EOccupancyCaps OCCUPY_HoverFootprintFits(
    const SOCellPos& pos,
    const COGrid& grid,
    const SFootprint& footprint,
    EOccupancyCaps occupancyCaps
  )
  {
    EOccupancyCaps caps = OCCUPY_MobileCheck(footprint, *grid.sim->mMapData, pos);
    if (occupancyCaps == EOccupancyCaps::OC_WATER) {
      caps = static_cast<EOccupancyCaps>(std::to_underlying(caps) & ~std::to_underlying(EOccupancyCaps::OC_SUB));
    }
    return OCCUPY_FootprintFits(grid, pos, footprint, caps);
  }

  /**
   * Copies this map's shared height-field ownership lane into
   * `outHeightField`.
   */
  void STIMap::GetHeightField(
    std::shared_ptr<CHeightField>& outHeightField
  ) const
  {
    outHeightField = mHeightField;
  }

  CHeightField* STIMap::GetHeightField() const noexcept
  {
    return mHeightField.get();
  }

  /**
   * Clamps one integer terrain sample coordinate pair into this map's heightfield bounds, scales the raw uint16 height
   * word to world units, and enforces the water-floor when water is active.
   */
  float STIMap::GetElevation(
    const std::int32_t x,
    const std::int32_t z
  ) const
  {
    constexpr float kHeightWordScale = 1.0f / 128.0f;

    const CHeightField* const field = mHeightField.get();
    const std::int32_t clampedX = std::clamp(x, 0, field->width - 1);
    const std::int32_t clampedZ = std::clamp(z, 0, field->height - 1);
    const std::size_t sampleIndex = static_cast<std::size_t>(clampedX) +
      (static_cast<std::size_t>(clampedZ) * static_cast<std::size_t>(field->width));

    float terrainElevation = static_cast<float>(field->data[sampleIndex]) * kHeightWordScale;
    const float waterElevation =
      GetWaterElevationAtVertex(clampedX, clampedZ); // Added in our engine implementation: per vertex
    if (waterElevation > terrainElevation) {
      terrainElevation = waterElevation;
    }
    return terrainElevation;
  }

  bool STIMap::IsWaterEnabled() const noexcept
  {
    return mWaterEnabled != 0u;
  }

  float STIMap::GetWaterElevation() const noexcept
  {
    return mWaterElevation;
  }

  /**
   * Samples terrain elevation through the shared-pointer wrapper.
   */
  float GetHeightFieldElevation(
    const std::shared_ptr<CHeightField>& heightField,
    const float x,
    const float z
  )
  {
    return heightField->GetElevation(x, z);
  }

  /**
   * Stores one raw water-enabled byte flag (`mWaterEnabled`).
   */
  STIMap* STIMap::SetWaterEnabledRaw(
    const std::uint8_t enabled
  ) noexcept
  {
    mWaterEnabled = enabled;
    return this;
  }

  /**
   * Stores one water-elevation float lane.
   */
  STIMap* STIMap::SetWaterElevation(
    const float elevation
  ) noexcept
  {
    mWaterElevation = elevation;
    return this;
  }

  /**
   * Stores one deep-water elevation float lane.
   */
  STIMap* STIMap::SetWaterElevationDeep(
    const float elevation
  ) noexcept
  {
    mWaterElevationDeep = elevation;
    return this;
  }

  /**
   * Stores one abyss-water elevation float lane.
   */
  STIMap* STIMap::SetWaterElevationAbyss(
    const float elevation
  ) noexcept
  {
    mWaterElevationAbyss = elevation;
    return this;
  }

  namespace
  {
    /**
     * Terrain samples in CHeightField are stored as quantized uint16 values;
     * 1.0f world unit = 128 quantized units, so one sample scaled by 1/128
     * (0.0078125f) gives the real elevation.
     */
    constexpr float kHeightSampleToWorld = 1.0f / 128.0f;
    [[maybe_unused]] constexpr int kWorldToCollisionCellShift = 2;
    [[maybe_unused]] constexpr int kCollisionCellMax = 0xFFFF;

    [[nodiscard]] float SampleClampedElevation(
      const CHeightField& field,
      const int cellX,
      const int cellZ
    ) noexcept
    {
      const int clampedX = std::clamp(cellX, 0, field.width - 1);
      const int clampedZ = std::clamp(cellZ, 0, field.height - 1);
      const std::uint16_t raw = field.data
                                  [static_cast<std::size_t>(clampedX) +
                                   static_cast<std::size_t>(clampedZ) * static_cast<std::size_t>(field.width)];
      return static_cast<float>(raw) * kHeightSampleToWorld;
    }
  } // namespace

  /**
   * Scans every quantized heightfield sample inside `rect` (inclusive on both axes), tracks min and max elevation,
   * writes them to `outMinHeight`/`outMaxHeight`.
   */
  bool OCCUPY_CheckAreaFlatness(
    const scfa::Rect2f& rect,
    const RUnitBlueprint& blueprint,
    const STIMap& map,
    float* const outMinHeight,
    float* const outMaxHeight
  )
  {
    const int x0 = static_cast<int>(rect.x0);
    const int x1 = static_cast<int>(rect.x1);
    const int z0 = static_cast<int>(rect.z0);
    const int z1 = static_cast<int>(rect.z1);

    float minHeight = std::numeric_limits<float>::max();
    float maxHeight = -std::numeric_limits<float>::max();

    const CHeightField* const field = map.mHeightField.get();
    for (int cellX = x0; cellX <= x1; ++cellX) {
      for (int cellZ = z0; cellZ <= z1; ++cellZ) {
        const float elevation = SampleClampedElevation(*field, cellX, cellZ);
        if (elevation < minHeight) {
          minHeight = elevation;
        }
        if (elevation > maxHeight) {
          maxHeight = elevation;
        }
      }
    }

    *outMinHeight = minHeight;
    *outMaxHeight = maxHeight;
    return blueprint.Physics.MaxGroundVariation >= (maxHeight - minHeight);
  }

  /**
   * Walks only the 1-cell-wider perimeter of `rect` (the horizontal bands at `z0-1` and `z1+1`, then the vertical bands
   * at `x0-1` and `x1+1`), finds min/max elevation along the edge.
   */
  bool OCCUPY_CheckEdgeFlatness(
    const scfa::Rect2f& rect,
    const RUnitBlueprint& blueprint,
    const STIMap& map,
    float* const outMinHeight,
    float* const outMaxHeight
  )
  {
    const int x0 = static_cast<int>(rect.x0);
    const int x1 = static_cast<int>(rect.x1);
    const int z0 = static_cast<int>(rect.z0);
    const int z1 = static_cast<int>(rect.z1);

    float minHeight = std::numeric_limits<float>::max();
    float maxHeight = -std::numeric_limits<float>::max();

    const CHeightField* const field = map.mHeightField.get();

    // Horizontal perimeter bands at (z0 - 1) and (z1 + 1), walked from
    // (x0 - 1) through (x1 + 1).
    for (int cellX = x0 - 1; cellX <= x1 + 1; ++cellX) {
      const float topSample = SampleClampedElevation(*field, cellX, z0 - 1);
      const float bottomSample = SampleClampedElevation(*field, cellX, z1 + 1);
      minHeight = std::min({minHeight, topSample, bottomSample});
      maxHeight = std::max({maxHeight, topSample, bottomSample});
    }

    // Vertical perimeter bands at (x0 - 1) and (x1 + 1), walked from z0
    // through z1 (inclusive).
    for (int cellZ = z0; cellZ <= z1; ++cellZ) {
      const float leftSample = SampleClampedElevation(*field, x0 - 1, cellZ);
      const float rightSample = SampleClampedElevation(*field, x1 + 1, cellZ);
      minHeight = std::min({minHeight, leftSample, rightSample});
      maxHeight = std::max({maxHeight, leftSample, rightSample});
    }

    *outMinHeight = minHeight;
    *outMaxHeight = maxHeight;

    // The skirt is flattened up to the next whole height above the lowest edge
    // sample.
    const float pivot = std::ceil(minHeight);
    const float deviationFromPivot = std::max(maxHeight - pivot, pivot - minHeight);
    return blueprint.Physics.MaxGroundVariation >= deviationFromPivot;
  }

  /**
   * Picks the right placement check for `blueprint` at `worldPos`: - For mobile blueprints, snaps to the
   * footprint-origin cell, computes dynamic occupancy caps via `OCCUPY_MobileCheck`.
   */
  bool OCCUPY_Check(
    STIMap& map,
    const RUnitBlueprint& blueprint,
    const SCoordsVec2& worldPos,
    ISimResources& resources,
    SOccupationResult& dest
  )
  {
    if (blueprint.IsMobile()) {
      const SOCellPos originCell{
        static_cast<std::int16_t>(
          static_cast<int>(std::lrintf(worldPos.x - (static_cast<float>(blueprint.mFootprint.mSizeX) * 0.5f)))
        ),
        static_cast<std::int16_t>(
          static_cast<int>(std::lrintf(worldPos.z - (static_cast<float>(blueprint.mFootprint.mSizeZ) * 0.5f)))
        ),
      };
      const EOccupancyCaps mobileCaps = OCCUPY_MobileCheck(blueprint.mFootprint, map, originCell);
      dest.pos =
        COORDS_GridSnap(&map, worldPos, blueprint.mFootprint, static_cast<ELayer>(std::to_underlying(mobileCaps)));
      dest.layers = static_cast<std::int32_t>(mobileCaps);
      return static_cast<std::int32_t>(mobileCaps) != LAYER_None;
    }

    // Static structure path.
    dest.layers = LAYER_None;

    const SOCellPos originCell{
      static_cast<std::int16_t>(
        static_cast<int>(std::lrintf(worldPos.x - (static_cast<float>(blueprint.mFootprint.mSizeX) * 0.5f)))
      ),
      static_cast<std::int16_t>(
        static_cast<int>(std::lrintf(worldPos.z - (static_cast<float>(blueprint.mFootprint.mSizeZ) * 0.5f)))
      ),
    };
    dest.pos = COORDS_ToWorldPos(
      &map,
      originCell,
      static_cast<ELayer>(std::to_underlying(blueprint.mFootprint.mOccupancyCaps)),
      static_cast<int>(blueprint.mFootprint.mSizeX),
      static_cast<int>(blueprint.mFootprint.mSizeZ)
    );

    const scfa::Rect2f skirtWorldRect = blueprint.GetSkirtRect(worldPos);

    // Integer skirt rect: floor the top-left and ceil the bottom-right for the
    // map-bounds check.
    const std::int32_t skirtCellX0 = fa::FloorToIntX87(skirtWorldRect.x0);
    const std::int32_t skirtCellZ0 = fa::FloorToIntX87(skirtWorldRect.z0);
    const std::int32_t skirtCellX1 = fa::CeilToIntX87(skirtWorldRect.x1);
    const std::int32_t skirtCellZ1 = fa::CeilToIntX87(skirtWorldRect.z1);

    const CHeightField* const field = map.mHeightField.get();
    if (skirtCellX0 < 0 || skirtCellX1 > (field->width - 1) || skirtCellZ0 < 0 || skirtCellZ1 > (field->height - 1)) {
      return false;
    }

    float skirtMinHeight = 0.0f;
    float skirtMaxHeight = 0.0f;
    const bool flatnessOk = blueprint.Physics.FlattenSkirt != 0u
      ? OCCUPY_CheckEdgeFlatness(skirtWorldRect, blueprint, map, &skirtMinHeight, &skirtMaxHeight)
      : OCCUPY_CheckAreaFlatness(skirtWorldRect, blueprint, map, &skirtMinHeight, &skirtMaxHeight);

    std::int32_t layerCaps = blueprint.Physics.BuildOnLayerCapsMask;
    if (!flatnessOk) {
      layerCaps &= ~(std::to_underlying(LAYER_Land) | std::to_underlying(LAYER_Seabed));
    }

    // Added in our engine implementation: the water level at the structure's
    // position.
    const float effectiveWaterElevation = map.GetWaterElevationAt(worldPos.x, worldPos.z);
    if (effectiveWaterElevation > skirtMinHeight) {
      layerCaps &= ~std::to_underlying(LAYER_Land);
    }
    if (skirtMaxHeight > (effectiveWaterElevation - blueprint.mFootprint.mMinWaterDepth)) {
      layerCaps &=
        ~(std::to_underlying(LAYER_Seabed) | std::to_underlying(LAYER_Sub) | std::to_underlying(LAYER_Water));
    }
    if (layerCaps == 0) {
      return false;
    }
    // Added in our engine implementation (rivers): nothing is built on a fall.
    if (
      map.mWaterBodies &&
      FootprintTouchesFall(
        *map.mWaterBodies,
        originCell.x,
        originCell.z,
        originCell.x + blueprint.mFootprint.mSizeX,
        originCell.z + blueprint.mFootprint.mSizeZ
      )
    ) {
      return false;
    }
    dest.layers = layerCaps;

    switch (blueprint.Physics.BuildRestriction) {
    case RULEUBR_OnMassDeposit: {
      if (CFG_GetArgOption("/nomass", 0u, nullptr)) {
        return true;
      }
      scfa::Rect2i footprintRect{};
      (void)COORDS_ToGridRect(&footprintRect, worldPos, blueprint.mFootprint);
      return resources.DepositIsInArea(kMass, &footprintRect);
    }
    case RULEUBR_OnHydrocarbonDeposit: {
      scfa::Rect2i footprintRect{};
      (void)COORDS_ToGridRect(&footprintRect, worldPos, blueprint.mFootprint);
      return resources.DepositIsInArea(kHydrocarbon, &footprintRect);
    }
    default: {
      scfa::Rect2f skirtCheckRect = blueprint.GetSkirtRect(worldPos);
      if (resources.AreaHasDeposit(kMass, &skirtCheckRect)) {
        return false;
      }
      skirtCheckRect = blueprint.GetSkirtRect(worldPos);
      if (resources.AreaHasDeposit(kHydrocarbon, &skirtCheckRect)) {
        return false;
      }
      return true;
    }
    }
  }

  /**
   * Decides whether `blueprint` can be placed at `pos` on `grid` and fills
   * `dest` with the resolved placement. First runs `OCCUPY_Check`; then,
   * for mobile blueprints, narrows the layer mask against the terrain/water
   * occupancy bitmaps of the footprint rect; for static blueprints, re-runs
   * `OCCUPY_Check` against a scratch result, verifies the skirt rect isn't
   * blocked by any existing static unit, and then narrows the layer mask
   * the same way.
   */
  bool sim_PlaceCheckOnce = true;
  TConVar<bool> gTConVar_sim_PlaceCheckOnce(
    "sim_PlaceCheckOnce",
    "A structure placement test (func_LocationIsFree) reuses its first terrain and deposit check instead of running "
    "the same check a second time (same result).",
    &sim_PlaceCheckOnce
  );
  bool sim_PlaceCheckOnceCheck = false;
  TConVar<bool> gTConVar_sim_PlaceCheckOnceCheck(
    "sim_PlaceCheckOnceCheck",
    "With sim_PlaceCheckOnce, also runs the second check and logs a PLACECHECK mismatch when it differs (for tests).",
    &sim_PlaceCheckOnceCheck
  );

  bool sim_PlaceCheckMemo = true;
  TConVar<bool> gTConVar_sim_PlaceCheckMemo(
    "sim_PlaceCheckMemo",
    "A structure placement test keeps its terrain and deposit check per blueprint and position and reuses it while no "
    "height near the site, no deposit and no water level changed (same result).",
    &sim_PlaceCheckMemo
  );
  bool sim_PlaceCheckMemoCheck = false;
  TConVar<bool> gTConVar_sim_PlaceCheckMemoCheck(
    "sim_PlaceCheckMemoCheck",
    "With sim_PlaceCheckMemo, also runs every reused check and logs a PLACEMEMO mismatch when it differs (for tests).",
    &sim_PlaceCheckMemoCheck
  );

  namespace
  {
    /**
     * sim_PlaceCheckMemo: one static-structure OCCUPY_Check, by blueprint and position bits.
     */
    struct SPlaceMemoKey
    {
      const RUnitBlueprint* blueprint;
      std::uint32_t x;
      std::uint32_t z;
      bool operator==(const SPlaceMemoKey&) const = default;
    };
    struct SPlaceMemoKeyHash
    {
      std::size_t operator()(
        const SPlaceMemoKey& key
      ) const noexcept
      {
        std::uint64_t h = reinterpret_cast<std::uintptr_t>(key.blueprint) * 0x9E3779B97F4A7C15ull;
        h ^= (static_cast<std::uint64_t>(key.x) << 32u | key.z) * 0xC2B2AE3D27D4EB4Full;
        return static_cast<std::size_t>(h ^ (h >> 29u));
      }
    };
    struct SPlaceMemoEntry
    {
      SPlaceMemoKey key{};
      std::uint32_t generation = 0u; // SPlaceMemo::generation when stored; another value: empty
      SOccupationResult result{};
      bool ok = false;
      std::uint32_t epoch = 0u;                        // gHeightWriteEpoch when it was computed
      std::int32_t bx0 = 0, bz0 = 0, bx1 = 0, bz1 = 0; // the height blocks it read
    };
    struct SPlaceMemo
    {
      const STIMap* map = nullptr;
      const ISimResources* resources = nullptr;
      std::uint32_t depositEpoch = 0u;
      std::uint32_t waterEnabled = 0u;
      float waterElevation = 0.0f;
      /**
       * Direct-mapped by the key's hash: a new check overwrites whatever shares its slot. A generation change
       * empties every slot at once.
       */
      static constexpr std::size_t kSlots = 16384u;
      std::vector<SPlaceMemoEntry> entries;
      std::uint32_t generation = 1u;
      std::uint64_t hits = 0u;
      std::uint64_t calls = 0u;
    };
    SPlaceMemo gPlaceMemo;

    /**
     * The height blocks OCCUPY_Check's static path can read for `blueprint` at `worldPos`: the skirt's cells (and the
     * row and column around it the edge test reads), the footprint centre's samples, two cells of margin.
     */
    void PlaceCheckBlocks(
      const RUnitBlueprint& blueprint,
      const SCoordsVec2& worldPos,
      SPlaceMemoEntry& entry
    )
    {
      const scfa::Rect2f skirt = blueprint.GetSkirtRect(worldPos);
      const float lowX = std::min(skirt.x0, worldPos.x) - 3.0f;
      const float lowZ = std::min(skirt.z0, worldPos.z) - 3.0f;
      const float highX = std::max(skirt.x1, worldPos.x) + 3.0f;
      const float highZ = std::max(skirt.z1, worldPos.z) + 3.0f;
      const auto cell = [](const float value) {
        return static_cast<std::int32_t>(std::clamp(value, -1.0e6f, 1.0e6f));
      };
      entry.bx0 = std::max(cell(lowX), 0) >> static_cast<int>(kHeightBlockShift);
      entry.bz0 = std::max(cell(lowZ), 0) >> static_cast<int>(kHeightBlockShift);
      entry.bx1 = std::max(cell(highX), 0) >> static_cast<int>(kHeightBlockShift);
      entry.bz1 = std::max(cell(highZ), 0) >> static_cast<int>(kHeightBlockShift);
    }

    [[nodiscard]] bool PlaceBlocksUnchanged(
      const SPlaceMemoEntry& entry
    ) noexcept
    {
      const std::int32_t maxX = static_cast<std::int32_t>(gHeightStamps.width) - 1;
      const std::int32_t maxZ = static_cast<std::int32_t>(gHeightStamps.height) - 1;
      for (std::int32_t bz = std::min(entry.bz0, maxZ); bz <= std::min(entry.bz1, maxZ); ++bz) {
        for (std::int32_t bx = std::min(entry.bx0, maxX); bx <= std::min(entry.bx1, maxX); ++bx) {
          if (
            gHeightStamps.stamps[static_cast<std::size_t>(bz) * gHeightStamps.width + static_cast<std::size_t>(bx)] >
            entry.epoch
          ) {
            return false;
          }
        }
      }
      return true;
    }

    /**
     * OCCUPY_Check for a static blueprint, from the memo when nothing it reads changed since: the heights near the site
     * (block stamps), the deposits (their epoch), the water level and enable flag; the map.
     */
    [[nodiscard]] bool OCCUPY_CheckMemo(
      STIMap& map,
      const RUnitBlueprint& blueprint,
      const SCoordsVec2& worldPos,
      ISimResources& resources,
      SOccupationResult& dest
    )
    {
      const CHeightField* const field = map.mHeightField.get();
      if (!sim_PlaceCheckMemo || blueprint.IsMobile() || map.HasWaterBodies() || field == nullptr) {
        return OCCUPY_Check(map, blueprint, worldPos, resources, dest);
      }
      SPlaceMemo& memo = gPlaceMemo;
      const std::uint32_t depositEpoch = RES_DepositEpoch();
      const bool fieldChanged =
        gHeightStamps.field != field || gHeightStamps.accountedRevision != HeightFieldRevision(field);
      if (
        fieldChanged || memo.map != &map || memo.resources != &resources || memo.depositEpoch != depositEpoch ||
        memo.waterEnabled != map.mWaterEnabled ||
        std::memcmp(&memo.waterElevation, &map.mWaterElevation, sizeof(float)) != 0 || memo.entries.empty()
      ) {
        if (memo.entries.empty()) {
          memo.entries.resize(SPlaceMemo::kSlots);
        }
        if (++memo.generation == 0u) {
          memo.generation = 1u;
          for (SPlaceMemoEntry& stale : memo.entries) {
            stale.generation = 0u;
          }
        }
        memo.map = &map;
        memo.resources = &resources;
        memo.depositEpoch = depositEpoch;
        memo.waterEnabled = map.mWaterEnabled;
        memo.waterElevation = map.mWaterElevation;
        if (fieldChanged) {
          gHeightStamps.field = field;
          gHeightStamps.width = static_cast<std::uint32_t>((field->width >> kHeightBlockShift) + 1);
          gHeightStamps.height = static_cast<std::uint32_t>((field->height >> kHeightBlockShift) + 1);
          gHeightStamps.stamps.assign(static_cast<std::size_t>(gHeightStamps.width) * gHeightStamps.height, 0u);
          gHeightStamps.accountedRevision = HeightFieldRevision(field);
        }
      }

      SPlaceMemoKey key{&blueprint, 0u, 0u};
      std::memcpy(&key.x, &worldPos.x, sizeof(float));
      std::memcpy(&key.z, &worldPos.z, sizeof(float));
      ++memo.calls;
      SPlaceMemoEntry& slot = memo.entries[SPlaceMemoKeyHash{}(key) & (SPlaceMemo::kSlots - 1u)];
      if (slot.generation == memo.generation && slot.key == key && PlaceBlocksUnchanged(slot)) {
        ++memo.hits;
        if (sim_PlaceCheckMemoCheck) {
          SOccupationResult again{};
          const bool againOk = OCCUPY_Check(map, blueprint, worldPos, resources, again);
          if (
            againOk != slot.ok || again.layers != slot.result.layers ||
            std::memcmp(&again.pos, &slot.result.pos, sizeof(again.pos)) != 0
          ) {
            scfa::Logf(
              "PLACEMEMO mismatch: blueprint %p at (%f, %f)",
              static_cast<const void*>(&blueprint),
              worldPos.x,
              worldPos.z
            );
          }
        }
        dest = slot.result;
        return slot.ok;
      }

      SPlaceMemoEntry entry{};
      entry.key = key;
      entry.generation = memo.generation;
      entry.epoch = gHeightWriteEpoch;
      entry.ok = OCCUPY_Check(map, blueprint, worldPos, resources, dest);
      entry.result = dest;
      PlaceCheckBlocks(blueprint, worldPos, entry);
      slot = entry;
      if ((memo.calls % 200000u) == 0u) {
        scfa::Logf(
          "sim_PlaceCheckMemo: %llu of %llu structure checks reused",
          static_cast<unsigned long long>(memo.hits),
          static_cast<unsigned long long>(memo.calls)
        );
      }
      return entry.ok;
    }
  } // namespace

  bool func_LocationIsFree(
    const RUnitBlueprint& blueprint,
    COGrid& grid,
    const SCoordsVec2& pos,
    SOccupationResult& dest
  )
  {
    ISimResources* const resources = static_cast<ISimResources*>(grid.sim->mSimResources.get());
    STIMap* const map = grid.sim->mMapData;
    if (resources == nullptr || map == nullptr) {
      return false;
    }

    // Changed in our engine implementation (sim_PlaceCheckMemo): a structure's check may come from
    // the memo (same result).
    if (!OCCUPY_CheckMemo(*map, blueprint, pos, *resources, dest)) {
      return false;
    }

    // Integer footprint rect at the resolved dest position.
    const int footprintX0 =
      static_cast<int>(std::lrintf(dest.pos.x - (static_cast<float>(blueprint.mFootprint.mSizeX) * 0.5f)));
    const int footprintZ0 =
      static_cast<int>(std::lrintf(dest.pos.z - (static_cast<float>(blueprint.mFootprint.mSizeZ) * 0.5f)));
    const int footprintWidth = static_cast<int>(blueprint.mFootprint.mSizeX);
    const int footprintHeight = static_cast<int>(blueprint.mFootprint.mSizeZ);

    if (blueprint.IsMobile()) {
      if (
        (dest.layers & (LAYER_Land | LAYER_Seabed)) != 0 &&
        grid.terrainOccupation.GetRectOr(footprintX0, footprintZ0, footprintWidth, footprintHeight, true)
      ) {
        dest.layers &= ~(LAYER_Land | LAYER_Seabed);
      }
      if (
        (dest.layers & LAYER_Water) != 0 &&
        grid.waterOccupation.GetRectOr(footprintX0, footprintZ0, footprintWidth, footprintHeight, true)
      ) {
        dest.layers &= ~LAYER_Water;
      }
      return dest.layers != LAYER_None;
    }

    // Static path: second OCCUPY_Check into a scratch buffer gives us the
    // snapped skirt position to query units against.
    //
    // Changed in our engine implementation (sim_PlaceCheckOnce): the second check has the inputs of the first (map,
    // blueprint, position, deposits; nothing between them writes any) and OCCUPY_Check reads only those, so it
    // returns true again with the same result, which `dest` still holds.
    SOccupationResult scratchResult{};
    if (sim_PlaceCheckOnce) {
      scratchResult = dest;
      if (sim_PlaceCheckOnceCheck) {
        SOccupationResult again{};
        const bool againOk = OCCUPY_Check(*map, blueprint, pos, *resources, again);
        if (!againOk || again.layers != dest.layers || std::memcmp(&again.pos, &dest.pos, sizeof(dest.pos)) != 0) {
          scfa::Logf(
            "PLACECHECK mismatch: blueprint %p at (%f, %f)", static_cast<const void*>(&blueprint), pos.x, pos.z
          );
        }
      }
    } else if (!OCCUPY_Check(*map, blueprint, pos, *resources, scratchResult)) {
      return false;
    }

    const SCoordsVec2 scratchPosXZ{scratchResult.pos.x, scratchResult.pos.z};
    const scfa::Rect2f skirtRect = blueprint.GetSkirtRect(scratchPosXZ);
    if (COGrid_RectHasBlockingUnit(skirtRect, grid)) {
      return false;
    }

    const scfa::Rect2i footprintRect{
      footprintX0, footprintZ0, footprintX0 + footprintWidth, footprintZ0 + footprintHeight
    };
    if ((dest.layers & (LAYER_Land | LAYER_Seabed)) != 0 && grid.terrainOccupation.GetRectNeg(footprintRect)) {
      dest.layers &= ~(LAYER_Land | LAYER_Seabed);
    }
    if ((dest.layers & LAYER_Water) != 0 && grid.waterOccupation.GetRectNeg(footprintRect)) {
      dest.layers &= ~LAYER_Water;
    }
    return dest.layers != LAYER_None;
  }
} // namespace moho
