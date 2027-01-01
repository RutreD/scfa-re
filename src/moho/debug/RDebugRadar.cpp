// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/debug/RDebugRadar.h"

#include "moho/debug/RDebugOverlayReflectionHelpers.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "moho/ai/IAiReconDB.h"
#include "moho/collision/CGeomSolid3.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CDebugCanvas.h"
#include "moho/sim/CIntelGrid.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SMinMax.h"
#include "moho/ui/SDebugDecal.h"
#include "moho/math/AxisAlignedBox3.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace
{
  /**
   * Scale applied to stored 16-bit intel/height samples when converting to
   * world-space elevation.
   */
  constexpr float kHeightSampleScale = 1.0f / 128.0f;

  /**
   * Below this world-cell span the recursive radar walker stops subdividing and
   * rasterizes the recon-coverage decals.
   */
  constexpr int kRadarCellSubdivideLimit = 32;

  /**
   * ARGB coverage colors for each recon-grid lane.
   */
  constexpr std::uint32_t kVisionGridColor = 0x800000FFu; // blue
  constexpr std::uint32_t kWaterGridColor = 0x800000FFu;  // blue
  constexpr std::uint32_t kRadarGridColor = 0x8000FF00u;  // green
  constexpr std::uint32_t kSonarGridColor = 0x80FFFF00u;  // yellow
  constexpr std::uint32_t kOmniGridColor = 0x80FF0000u;   // red
  constexpr std::uint32_t kRciGridColor = 0x80FF00FFu;    // magenta
  constexpr std::uint32_t kSciGridColor = 0x80FF00FFu;    // magenta
  constexpr std::uint32_t kVciGridColor = 0x80FF80FFu;    // pink

  /**
   * One recon-coverage decal pass: the intel-grid handle whose per-cell
   * coverage byte selects set/clear, and the ARGB color used when a cell is
   * covered.
   */
  struct ReconCoverageDecalPass
  {
    std::shared_ptr<moho::CIntelGrid> grid{}; // {px, pi}
    std::uint32_t color = 0u;

    /**
     * Reads one cell's signed coverage count out of the pass's grid, or 0 when the cell lies outside the grid.
     * `CIntelGrid::Raster` applies +/-1 per covering source, so the stored byte is a count, not a flag.
     */
    [[nodiscard]] std::int8_t CoverageAt(
      const std::uint32_t cellX,
      const std::uint32_t cellZ
    ) const noexcept
    {
      const moho::CIntelGrid* const intelGrid = grid.get();
      if (cellX >= intelGrid->mWidth || cellZ >= intelGrid->mHeight) {
        return 0;
      }
      return intelGrid->mGrid[cellZ * intelGrid->mWidth + cellX];
    }

    /**
     * This pass's color for one cell: the pass color where the cell is covered, otherwise zero (whose zero alpha byte
     * makes the rasterizer skip the quad).
     */
    [[nodiscard]] std::uint32_t ColorAt(
      const std::uint32_t cellX,
      const std::uint32_t cellZ
    ) const noexcept
    {
      return CoverageAt(cellX, cellZ) != 0 ? color : 0u;
    }
  };

  /**
   * Rasterizes one recon-coverage decal quad for every intel-grid cell inside the whole height field. For each cell it
   * reads the coverage byte from the intel grid (cell size = `grid->mGridSize`); covered cells get the pass color.
   */
  void DrawReconCoverageDecalQuads(
    const ReconCoverageDecalPass& pass,
    const moho::CHeightField* const hf,
    moho::CDebugCanvas* const canvas
  ) noexcept
  {
    const int cellSize = static_cast<int>(pass.grid.get()->mGridSize);

    // Whole-field cell range in grid units (ceil-divide the far edges).
    const int cellX0 = static_cast<int>(hf->width) / cellSize;
    const int cellX1 = (static_cast<int>(hf->width) + cellSize - 1) / cellSize;
    const int cellZ0 = static_cast<int>(hf->height) / cellSize;
    const int cellZ1 = (static_cast<int>(hf->height) + cellSize - 1) / cellSize;

    // Iterate cells in `x`-major order.
    for (int cellX = cellX0; cellX < cellX1; ++cellX) {
      const int worldX = cellSize * cellX;
      for (int cellZ = cellZ0; cellZ < cellZ1; ++cellZ) {
        const int worldZ = cellSize * cellZ;

        const std::uint32_t color = pass.ColorAt(static_cast<std::uint32_t>(cellX), static_cast<std::uint32_t>(cellZ));
        if ((color & 0xFF000000u) == 0u) {
          continue;
        }

        const int worldXNext = worldX + cellSize;
        const int worldZNext = worldZ + cellSize;

        moho::SDebugDecal decal{};
        decal.corner0 = hf->GetClampedSamplePoint(worldXNext, worldZ);
        decal.corner1 = hf->GetClampedSamplePoint(worldXNext, worldZNext);
        decal.corner2 = hf->GetClampedSamplePoint(worldX, worldZNext);
        decal.corner3 = hf->GetClampedSamplePoint(worldX, worldZ);
        decal.color = color;

        canvas->decals.push_back(decal);
      }
    }
  }

  /**
   * Fetches one recon grid through the given `IAiReconDB` accessor, and if the grid handle is live, rasterizes its
   * coverage decal pass in `color`. The grid handle is held for the duration of the draw and released at scope end.
   */
  void DrawReconGrid(
    std::shared_ptr<moho::CIntelGrid> (moho::IAiReconDB::*accessor)() const,
    const moho::IAiReconDB* const reconDB,
    const std::uint32_t color,
    const moho::CHeightField* const hf,
    moho::CDebugCanvas* const canvas
  ) noexcept
  {
    std::shared_ptr<moho::CIntelGrid> grid = (reconDB->*accessor)();
    if (grid.get() != nullptr) {
      ReconCoverageDecalPass pass{};
      pass.grid = grid;
      pass.color = color;
      DrawReconCoverageDecalQuads(pass, hf, canvas);
    }
    grid.reset();
  }

  /**
   * Recursively walks one square block of the map for the radar debug overlay. It builds the block's world AABB (from
   * the covering height tier's min/max heights), frustum-culls it against the camera.
   */
  void TraverseRadarCellsRecursive(
    int x,
    int z,
    int span,
    moho::IAiReconDB* const reconDB,
    const moho::CHeightField* const hf,
    std::uint32_t activePlaneMask,
    moho::GeomCamera3* const camera,
    moho::CDebugCanvas* const canvas
  ) noexcept
  {
    // Choose the height tier whose cell covers this span, clamped to the tier
    // count. `_BitScanReverse(span-1) + 1` = ceil(log2(span)).
    const int tierCount = static_cast<int>(hf->mGrids.size());
    int tier = static_cast<int>(std::bit_width(static_cast<unsigned int>(span - 1)));
    if (tier > tierCount) {
      tier = tierCount;
    }
    if (tier < 0) {
      tier = 0;
    }

    const moho::SMinMax<std::uint16_t> tierBounds = hf->GetTierBoundsUWord(tier, x >> tier, z >> tier);
    const float minHeight = static_cast<float>(tierBounds.min) * kHeightSampleScale;
    const float maxHeight = static_cast<float>(tierBounds.max) * kHeightSampleScale;

    const int cellZEnd = std::min(z + span, hf->height - 1);
    const int cellXEnd = std::min(x + span, hf->width - 1);

    moho::math::AxisAlignedBox3f bounds{};
    bounds.Min.x = static_cast<float>(x);
    bounds.Min.y = minHeight;
    bounds.Min.z = static_cast<float>(z);
    bounds.Max.x = static_cast<float>(cellXEnd);
    bounds.Max.y = maxHeight;
    bounds.Max.z = static_cast<float>(cellZEnd);

    if (!camera->solid2.Intersects(bounds, &activePlaneMask)) {
      return;
    }

    if (span > kRadarCellSubdivideLimit) {
      const int half = span >> 1;
      TraverseRadarCellsRecursive(x, z, half, reconDB, hf, activePlaneMask, camera, canvas);
      TraverseRadarCellsRecursive(x + half, z, half, reconDB, hf, activePlaneMask, camera, canvas);
      TraverseRadarCellsRecursive(x, z + half, half, reconDB, hf, activePlaneMask, camera, canvas);
      TraverseRadarCellsRecursive(x + half, z + half, half, reconDB, hf, activePlaneMask, camera, canvas);
      return;
    }

    // Leaf block: draw each recon-coverage grid as colored decal quads.
    // Vision and water are only drawn when their grid handle is live.
    {
      std::shared_ptr<moho::CIntelGrid> visionGrid = reconDB->ReconGetVisionGrid();
      const bool visionLive = visionGrid.get() != nullptr;
      visionGrid.reset();
      if (visionLive) {
        DrawReconGrid(&moho::IAiReconDB::ReconGetVisionGrid, reconDB, kVisionGridColor, hf, canvas);
      }
    }
    {
      std::shared_ptr<moho::CIntelGrid> waterGrid = reconDB->ReconGetWaterGrid();
      const bool waterLive = waterGrid.get() != nullptr;
      waterGrid.reset();
      if (waterLive) {
        DrawReconGrid(&moho::IAiReconDB::ReconGetWaterGrid, reconDB, kWaterGridColor, hf, canvas);
      }
    }

    DrawReconGrid(&moho::IAiReconDB::ReconGetRadarGrid, reconDB, kRadarGridColor, hf, canvas);
    DrawReconGrid(&moho::IAiReconDB::ReconGetSonarGrid, reconDB, kSonarGridColor, hf, canvas);
    DrawReconGrid(&moho::IAiReconDB::ReconGetOmniGrid, reconDB, kOmniGridColor, hf, canvas);
    DrawReconGrid(&moho::IAiReconDB::ReconGetRCIGrid, reconDB, kRciGridColor, hf, canvas);
    DrawReconGrid(&moho::IAiReconDB::ReconGetSCIGrid, reconDB, kSciGridColor, hf, canvas);
    DrawReconGrid(&moho::IAiReconDB::ReconGetVCIGrid, reconDB, kVciGridColor, hf, canvas);
  }

} // namespace

namespace moho
{
  scfa::RType* RDebugRadar::sType = nullptr;

  /**
   * Initializes the radar-overlay vtable lane and inherited intrusive
   * debug-overlay links.
   */
  RDebugRadar::RDebugRadar() = default;

  scfa::RType* RDebugRadar::GetClass() const
  {
    return scfa::CachedLookup<moho::RDebugRadar>(moho::RDebugRadar::sType);
  }

  scfa::RRef RDebugRadar::GetDerivedObjectRef()
  {
    return debug_reflection::MakeRef(this, GetClass());
  }

  RDebugRadar::~RDebugRadar() = default;

  /**
   * Drives the recon-coverage debug overlay for the active sim map. If a debug canvas is active.
   */
  void RDebugRadar::Tick(
    Sim* const sim
  )
  {
    if (sim == nullptr || sim->mMapData == nullptr) {
      return;
    }

    CHeightField* const heightField = sim->mMapData->mHeightField.get();
    CDebugCanvas* const canvas = sim->GetDebugCanvas();
    GeomCamera3* const viewCamera = sim->mSyncFilter.geoCams.data();
    if (canvas == nullptr) {
      return;
    }

    // All frustum planes start active for the top-level block; the mask has one
    // bit per clipping plane in the view frustum solid.
    const unsigned int planeCount = static_cast<unsigned int>(viewCamera->solid2.planes_.size());
    const unsigned int activePlaneMask = (1u << planeCount) - 1u;

    // Recon database of the first army.
    CArmyImpl* const primaryArmy = sim->mArmiesList.empty() ? nullptr : sim->mArmiesList.front();
    IAiReconDB* const reconDB = primaryArmy->GetReconDB();

    // Square block span = larger of the two field extents; both loop bounds use
    // the same span so the whole map is covered in equal-sized blocks.
    const int width = heightField->width - 1;
    const int height = heightField->height - 1;
    const int span = std::max(width, height);

    for (int z = 0; static_cast<unsigned int>(z) < static_cast<unsigned int>(heightField->height - 1); z += span) {
      for (int x = 0; static_cast<unsigned int>(x) < static_cast<unsigned int>(heightField->width - 1); x += span) {
        TraverseRadarCellsRecursive(x, z, span, reconDB, heightField, activePlaneMask, viewCamera, canvas);
      }
    }
  }
} // namespace moho
