// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/terrain/water/Shoreline.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <new>

#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "moho/console/CConCommand.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/render/ID3DVertexSheet.h"
#include "moho/render/ID3DVertexStream.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DVertexSheet.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/STIMap.h"
#include "moho/terrain/water/RiverFlow.h"
#include "moho/terrain/water/ShoreCell.h"
#include "moho/terrain/water/WaterBodySurfaces.h"
#include "moho/terrain/water/WaterSurface.h"
#include "platform/Platform.h"

namespace
{
  using ShoreCellRef = std::shared_ptr<moho::ShoreCell>;

  struct ShoreCorner3
  {
    float x;
    float y;
    float z;
  };

  constexpr float kPointBias = 0.1f;
  constexpr float kSpatialPadding = 2.0f;
  constexpr float kSpatialWaterPadding = 1.0f;
  constexpr std::int32_t kSpatialRoutingMask = 0x800;
  constexpr float kNoWaterElevation = -10000.0f;
  constexpr float kHeightfieldSampleScale = 0.0078125f;
  constexpr std::uint32_t kShorelineVertexSheetUsageToken = 1U;
  constexpr std::int32_t kShorelineVertexSheetVertexCount = 0x30000;
  constexpr std::int32_t kShorelineVertexFormatToken = 0;

  moho::StatItem* sEngineStatShorelineTotalCellsStage1 = nullptr;
  moho::StatItem* sEngineStatShorelineTotalCellsStage2 = nullptr;
  moho::StatItem* sEngineStatShorelineVertices = nullptr;
  moho::StatItem* sEngineStatShorelineTriangles = nullptr;
  moho::StatItem* sEngineStatShorelineVerticesFinal = nullptr;
  moho::StatItem* sEngineStatShorelineTrianglesFinal = nullptr;

  void EnsureNamedStat(
    moho::StatItem*& slot,
    const char* const name
  )
  {
    if (slot != nullptr) {
      return;
    }

    moho::EngineStats* const stats = moho::GetEngineStats();
    if (stats == nullptr) {
      return;
    }

    slot = stats->GetItem(name, true);
    if (slot != nullptr) {
      (void)slot->Release(0);
    }
  }

  /**
   * One raw shoreline mesh record, from `Shoreline::Update`.
   */
  struct ShorelineMeshRecord
  {
    std::uint8_t bytes[0x18]; // opaque 24-byte shoreline mesh record
  };
  static_assert(sizeof(ShorelineMeshRecord) == 0x18, "ShorelineMeshRecord size must be 0x18");

  /**
   * Room for three triangles of the last cell past the cap check stays inside
   * the sheet.
   */
  constexpr std::int32_t kMaxShorelineTriangles = 65000;

  void WriteShorelineMeshRecord(
    ShorelineMeshRecord& dest,
    const moho::ShoreCellPoint2& a,
    const moho::ShoreCellPoint2& b,
    const moho::ShoreCellPoint2& c
  )
  {
    auto* const out = reinterpret_cast<float*>(dest.bytes);
    out[0] = a.x;
    out[1] = a.z;
    out[2] = b.x;
    out[3] = b.z;
    out[4] = c.x;
    out[5] = c.z;
  }

  void StoreStatCounter(
    moho::StatItem* const slot,
    const std::int32_t value
  )
  {
    if (slot == nullptr) {
      return;
    }

    slot->StorePrimaryBits(value);
  }

  [[nodiscard]] float ReadHeightSampleMeters(
    const moho::CHeightField* const heightField,
    const std::int32_t sampleX,
    const std::int32_t sampleZ
  )
  {
    if (heightField == nullptr || heightField->data == nullptr || heightField->width <= 0 || heightField->height <= 0) {
      return 0.0f;
    }

    const std::int32_t clampedX = std::clamp(sampleX, 0, heightField->width - 1);
    const std::int32_t clampedZ = std::clamp(sampleZ, 0, heightField->height - 1);
    const std::int32_t sampleIndex = clampedX + (clampedZ * heightField->width);
    return static_cast<float>(heightField->data[sampleIndex]) * kHeightfieldSampleScale;
  }

  void UpdateShoreCellCentroid(
    moho::ShoreCell& cell,
    const std::int32_t pointCount
  )
  {
    float sumX = 0.0f;
    float sumZ = 0.0f;
    for (std::int32_t i = 0; i < pointCount; ++i) {
      sumX += cell.mPoints[i].x;
      sumZ += cell.mPoints[i].z;
    }

    const float invCount = 1.0f / static_cast<float>(pointCount);
    cell.mCenterX = sumX * invCount;
    cell.mCenterZ = sumZ * invCount;
  }

  void ResetShoreCell(
    moho::ShoreCell& cell
  )
  {
    cell.mType = 0;
    cell.mCenterX = 0.0f;
    cell.mCenterZ = 0.0f;

    for (moho::ShoreCellPoint2& point : cell.mPoints) {
      point.x = 0.0f;
      point.z = 0.0f;
    }

    cell.mBounds.Min.x = 0.0f;
    cell.mBounds.Min.y = 0.0f;
    cell.mBounds.Min.z = 0.0f;
    cell.mBounds.Max.x = 0.0f;
    cell.mBounds.Max.y = 0.0f;
    cell.mBounds.Max.z = 0.0f;
  }

  /**
   * The cutout of the water pass only needs the polygon to COVER the part of the cell whose terrain is below the water:
   * the depth test against the terrain does the exact cut.
   */
  void BuildShoreCellFullQuad(
    moho::ShoreCell& cell,
    float,
    const ShoreCorner3& corner00,
    const ShoreCorner3&,
    const ShoreCorner3&,
    const ShoreCorner3& corner11
  )
  {
    cell.mType = 2;
    cell.mPoints[0] = {corner00.x - kPointBias, corner11.z + kPointBias};
    cell.mPoints[1] = {corner00.x - kPointBias, corner00.z - kPointBias};
    cell.mPoints[2] = {corner11.x + kPointBias, corner11.z + kPointBias};
    cell.mPoints[3] = {corner11.x + kPointBias, corner00.z - kPointBias};
    UpdateShoreCellCentroid(cell, 4);
  }

  /**
   * Registers one generated shoreline cell in shoreline spatial-db lanes and
   * updates its spatial bounds from centroid + water elevation.
   */
  void InitializeShoreCellSpatialEntry(
    moho::ShoreCell& cell,
    moho::SpatialDB<moho::ShoreCell>& shorelineSpatialDb,
    const float waterElevation
  )
  {
    cell.mSpatialDbEntry.Register(&shorelineSpatialDb, &cell, kSpatialRoutingMask);
    cell.mSpatialDbEntry.UpdateDissolveCutoff(moho::ren_ShorelineCutoff);

    cell.mBounds.Min.x = cell.mCenterX - kSpatialPadding;
    cell.mBounds.Min.y = waterElevation - kSpatialWaterPadding;
    cell.mBounds.Min.z = cell.mCenterZ - kSpatialPadding;
    cell.mBounds.Max.x = cell.mCenterX + kSpatialPadding;
    cell.mBounds.Max.y = waterElevation + kSpatialWaterPadding;
    cell.mBounds.Max.z = cell.mCenterZ + kSpatialPadding;
    cell.mSpatialDbEntry.UpdateBounds(cell.mBounds);
  }

  /**
   * Appends one shoreline-cell shared pointer at vector tail, using the
   * in-place lane when capacity is available and growing storage otherwise.
   */
  void AppendShoreCellRef(
    fa::vector<ShoreCellRef>& shorelineCells,
    const ShoreCellRef& cell
  )
  {
    shorelineCells.push_back(cell);
  }

  /**
   * Builds one shoreline cell for the mask type, registers it in spatial-db,
   * and appends it to shoreline cell storage.
   */
  void CreateShoreCellFromMask(
    moho::Shoreline& shoreline,
    moho::IWldTerrainRes* const terrainResource,
    const std::int32_t maskType,
    const float baseX,
    const float baseZ,
    const float waterElevation,
    const float height00,
    const float height10,
    const float height01,
    const float height11,
    const float drawElevation
  )
  {
    const ShoreCorner3 corner00{baseX, height00, baseZ};
    const ShoreCorner3 corner10{baseX + 2.0f, height10, baseZ};
    const ShoreCorner3 corner01{baseX, height01, baseZ + 2.0f};
    const ShoreCorner3 corner11{baseX + 2.0f, height11, baseZ + 2.0f};

    ShoreCellRef cell(new moho::ShoreCell());
    if (!cell) {
      return;
    }

    ResetShoreCell(*cell);
    if (maskType >= 0) {
      BuildShoreCellFullQuad(*cell, waterElevation, corner00, corner10, corner01, corner11);
    }

    (void)terrainResource;
    // (the level the cell is drawn at, which is the level it is cut at except for a river's: see `Generate`)
    InitializeShoreCellSpatialEntry(*cell, shoreline.mSpatialDb, drawElevation);
    AppendShoreCellRef(shoreline.mCells, cell);
  }

} // namespace

namespace moho
{
  bool ren_Shoreline = false;
  /**
   * pass vanished in blocks along far coasts. 0 = never fade (SpatialEntryLess: mFadeOut <= 0 entries do not fade).
   */
  float ren_ShorelineCutoff = 0.0f; // stock default: 1000

  bool ren_ShorelineMemo = true;
  namespace
  {
    TConVar<bool> gTConVar_ren_ShorelineMemo(
      "ren_ShorelineMemo",
      "Direct3D 12 / Vulkan: the shoreline stays in GPU memory and is rewritten only when the view changes (1, the "
      "default), "
      "or each frame (0). GPU memory is chosen when a shoreline is generated.",
      &ren_ShorelineMemo
    );

    /**
     * The view the shoreline's vertices were last written for.
     */
    struct ShorelineView
    {
      const Shoreline* owner = nullptr;
      VTransform transform{};
      scfa::gal::Matrix projection{};
    };
    ShorelineView sShorelineView;
    bool sShorelineGpuSheet = false;

    /**
     * Added in our engine implementation (water bodies): the last `Update`'s
     * vertices by water level.
     */
    struct ShorelineRuns
    {
      /**
       * `WaterBodiesGeneration` of the map the cells were generated for; 0 without bodies.
       */
      std::uint32_t generation = 0;
      std::vector<SShorelineLevelRun> runs;
    };
    ShorelineRuns sShorelineRuns;

    [[nodiscard]] float ShoreCellLevel(
      const ShoreCell& cell
    ) noexcept
    {
      return (cell.mBounds.Min.y + cell.mBounds.Max.y) * 0.5f;
    }
  } // namespace

  const std::vector<SShorelineLevelRun>* Shoreline::LevelRuns() const
  {
    return sShorelineRuns.generation != 0u ? &sShorelineRuns.runs : nullptr;
  }

  /**
   * Initializes one shoreline-cell object by setting `mType` to zero and zeroing all five shoreline point pairs; the
   * embedded spatial-db entry zeroes itself as a member (`SpatialDBEntry()`).
   */
  ShoreCell::ShoreCell()
  {
    mType = 0;

    for (ShoreCellPoint2& point : mPoints) {
      point.x = 0.0f;
      point.z = 0.0f;
    }
  }

  /**
   * Runs one shoreline-cell teardown lane; the embedded `SpatialDB_MeshInstance`
   * member handles conditional unbind/release during default destruction.
   */
  ShoreCell::~ShoreCell() = default;

  /**
   * Initializes shoreline runtime lanes, including spatial-db entry wrapper,
   * shoreline-cell vector storage, vertex-sheet shared owner, and triangle count.
   */
  Shoreline::Shoreline()
    : mSpatialDb()
    , mCells()
    , mVertexSheet()
    , mShorelineTris(0)
  {}

  /**
   * the `vector<ShoreCellRef>::erase(begin, end)` family — this full-range erase is `clear()`, which releases every
   * cell's shared reference exactly once through element destruction.
   */
  void Shoreline::Destroy()
  {
    sShorelineView.owner = nullptr;
    mVertexSheet.reset();

    mCells.clear();

    mShorelineTris = 0;
  }

  /**
   * Rebuilds shoreline cells from terrain-water heightfield masks, recreates
   * shoreline vertex-sheet ownership, and updates shoreline-cell stats.
   */
  void Shoreline::Generate(
    IWldTerrainRes* const terrainResource
  )
  {
    Destroy();

    EnsureNamedStat(sEngineStatShorelineTotalCellsStage1, "Shoreline_TotalCells");
    StoreStatCounter(sEngineStatShorelineTotalCellsStage1, 0);

    sShorelineRuns.generation = 0u;
    sShorelineRuns.runs.clear();
    STIMap* const map = (terrainResource != nullptr) ? terrainResource->mMap : nullptr;
    // Added in our engine implementation: a map with water bodies has shorelines
    // without a sea too.
    if (map == nullptr || (map->mWaterEnabled == 0u && !map->HasWaterBodies())) {
      return;
    }
    sShorelineRuns.generation = WaterBodiesGeneration(*map);

    ID3DDeviceResources* const resources = D3D_GetDevice()->GetResources();
    CD3DVertexFormat* const vertexFormat = resources->GetVertexFormat(kShorelineVertexFormatToken);
    // Changed in our engine implementation (ren_ShorelineMemo): upload memory is recycled, so a dynamic
    // sheet is copied again each frame though a still camera sees the same shoreline. In GPU memory it
    // uploads only when rewritten.
    const scfa::gal::DeviceApi deviceApi = scfa::gal::Device::GetInstance()->GetDeviceContext()->mDeviceType;
    sShorelineGpuSheet =
      ren_ShorelineMemo && (deviceApi == scfa::gal::DeviceApi::Direct3D12 || deviceApi == scfa::gal::DeviceApi::Vulkan);
    CD3DVertexSheet* const vertexSheet = resources->NewVertexSheet(
      sShorelineGpuSheet ? 0U : kShorelineVertexSheetUsageToken, kShorelineVertexSheetVertexCount, vertexFormat
    );
    mVertexSheet = std::shared_ptr<ID3DVertexSheet>(static_cast<ID3DVertexSheet*>(vertexSheet));

    const float seaElevation = (map->mWaterEnabled != 0u) ? map->mWaterElevation : kNoWaterElevation;
    CHeightField* const heightField = map->mHeightField.get();
    if (heightField != nullptr) {
      const std::int32_t width = heightField->width - 1;
      const std::int32_t height = heightField->height - 1;
      mSpatialDb.ResizeForMap(width, height);

      for (std::int32_t x = 0; x < width; x += 2) {
        for (std::int32_t z = 0; z < height; z += 2) {
          // Added in our engine implementation (water bodies): each block's shore is cut at its
          // own water's level.
          const SWaterOfBlock block = map->HasWaterBodies() ? WaterOfBlock(*map, x, z) : SWaterOfBlock{};
          const float waterElevation = map->HasWaterBodies() ? block.level : seaElevation;
          if (waterElevation == kNoWaterElevation) {
            continue;
          }
          // A river's surface slopes, and the cells are drawn grouped by level, one draw each: a river block's cut is
          // drawn at its level rounded to an eighth of a unit (the cut itself is made at the exact level), a few
          // dozen draws along a river instead of one per block.
          const float drawElevation =
            map->HasWaterBodies() && block.body != 0u && map->mWaterBodies->IsRiver(block.body)
            ? water::RiverShoreLevel(waterElevation)
            : waterElevation;
          const float height00 = ReadHeightSampleMeters(heightField, x, z);
          const float height10 = ReadHeightSampleMeters(heightField, x + 2, z);
          const float height01 = ReadHeightSampleMeters(heightField, x, z + 2);
          const float height11 = ReadHeightSampleMeters(heightField, x + 2, z + 2);

          // Nine samples of the cell, not just the corners: a ridge or pool between the corners makes the cell a shore
          // cell too. (A dry body's block has been skipped above: it has no level to cut at.)
          float lowest = height00;
          float highest = height00;
          for (std::int32_t sz = 0; sz <= 2; ++sz) {
            for (std::int32_t sx = 0; sx <= 2; ++sx) {
              const float sample = ReadHeightSampleMeters(heightField, x + sx, z + sz);
              lowest = std::min(lowest, sample);
              highest = std::max(highest, sample);
            }
          }
          const bool mixedCell = highest >= waterElevation && lowest < waterElevation;

          std::int32_t maskType = 0;
          if (height00 >= waterElevation) {
            maskType |= 1;
          }
          if (height10 >= waterElevation) {
            maskType |= 2;
          }
          if (height01 >= waterElevation) {
            maskType |= 4;
          }
          if (height11 >= waterElevation) {
            maskType |= 8;
          }

          if (mixedCell) {
            CreateShoreCellFromMask(
              *this,
              terrainResource,
              maskType,
              static_cast<float>(x),
              static_cast<float>(z),
              waterElevation,
              height00,
              height10,
              height01,
              height11,
              drawElevation
            );
          }
        }
      }
    }

    EnsureNamedStat(sEngineStatShorelineTotalCellsStage2, "Shoreline_TotalCells");
    StoreStatCounter(sEngineStatShorelineTotalCellsStage2, static_cast<std::int32_t>(mCells.size()));
    ren_Shoreline = true;
  }

  /**
   * Refreshes shoreline mesh geometry for the current camera view; see the
   * header declaration for the full behavioral summary.
   */
  void Shoreline::Update(
    const GeomCamera3& camera
  )
  {
    EnsureNamedStat(sEngineStatShorelineVertices, "Shoreline_Vertices");
    StoreStatCounter(sEngineStatShorelineVertices, 0);

    EnsureNamedStat(sEngineStatShorelineTriangles, "Shoreline_Triangles");
    StoreStatCounter(sEngineStatShorelineTriangles, 0);

    // Changed in our engine implementation (ren_ShorelineMemo): the cells only change in Generate, so the
    // same view gives the same vertices. Collecting the visible cells alone was over 2 % of a near-zoom
    // frame.
    const bool keepVertices = ren_ShorelineMemo && sShorelineGpuSheet && sShorelineView.owner == this &&
      std::memcmp(
        static_cast<const void*>(&sShorelineView.transform),
        static_cast<const void*>(&camera.tranform),
        sizeof(VTransform)
      ) == 0 &&
      std::memcmp(
        static_cast<const void*>(&sShorelineView.projection),
        static_cast<const void*>(&camera.projection),
        sizeof(scfa::gal::Matrix)
      ) == 0;
    if (keepVertices) {
      StoreStatCounter(sEngineStatShorelineVertices, mShorelineTris * 3);
      StoreStatCounter(sEngineStatShorelineTriangles, mShorelineTris);
      return;
    }
    sShorelineView.owner = nullptr;

    mShorelineTris = 0;

    if (mCells.empty()) {
      return;
    }

    scfa::fastvector<ShoreCell*> visibleCells;
    (void)mSpatialDb.CollectInView(
      const_cast<GeomCamera3*>(&camera), visibleCells, static_cast<EEntityType>(kSpatialRoutingMask)
    );

    if (sShorelineGpuSheet) {
      sShorelineView.owner = this;
      sShorelineView.transform = camera.tranform;
      sShorelineView.projection = camera.projection;
    }

    sShorelineRuns.runs.clear();
    if (visibleCells.empty()) {
      return;
    }

    // Added in our engine implementation (water bodies): the shader puts every vertex at one
    // level, so cells are written grouped by their water's level and drawn one group at a
    // time.
    if (sShorelineRuns.generation != 0u) {
      std::stable_sort(
        visibleCells.begin(), visibleCells.end(), [](const ShoreCell* const a, const ShoreCell* const b) {
        return ShoreCellLevel(*a) < ShoreCellLevel(*b);
      }
      );
    }

    // A GPU sheet's draw reads only what this writes, so only that is uploaded.
    std::int32_t lockVertices = kShorelineVertexSheetVertexCount;
    if (sShorelineGpuSheet) {
      std::int32_t triangles = 0;
      for (const ShoreCell* const cell : visibleCells) {
        triangles += 1 + (cell->mType > 1 ? 1 : 0) + (cell->mType > 2 ? 1 : 0);
      }
      lockVertices = std::min(triangles * 3, kShorelineVertexSheetVertexCount);
    }

    auto* const vertexStream = mVertexSheet->GetVertStream(0U);
    auto* writeCursor = static_cast<ShorelineMeshRecord*>(vertexStream->Lock(0, lockVertices, false, true));

    std::int32_t vertexCount = 0;
    for (ShoreCell* const cell : visibleCells) {
      if (mShorelineTris >= kMaxShorelineTriangles) {
        break;
      }

      const ShoreCellPoint2* const points = cell->mPoints;

      if (sShorelineRuns.generation != 0u) {
        const float level = ShoreCellLevel(*cell);
        if (sShorelineRuns.runs.empty() || sShorelineRuns.runs.back().level != level) {
          sShorelineRuns.runs.push_back({level, vertexCount, 0});
        }
        sShorelineRuns.runs.back().vertexCount += 3 * (1 + (cell->mType > 1 ? 1 : 0) + (cell->mType > 2 ? 1 : 0));
      }

      WriteShorelineMeshRecord(*writeCursor, points[0], points[1], points[2]);
      ++writeCursor;
      ++mShorelineTris;
      vertexCount += 3;

      if (cell->mType > 1) {
        WriteShorelineMeshRecord(*writeCursor, points[2], points[1], points[3]);
        ++writeCursor;
        ++mShorelineTris;
        vertexCount += 3;
      }

      if (cell->mType > 2) {
        WriteShorelineMeshRecord(*writeCursor, points[2], points[3], points[4]);
        ++writeCursor;
        ++mShorelineTris;
        vertexCount += 3;
      }
    }

    vertexStream->Unlock();

    EnsureNamedStat(sEngineStatShorelineVerticesFinal, "Shoreline_Vertices");
    if (sEngineStatShorelineVerticesFinal != nullptr) {
      sEngineStatShorelineVerticesFinal->mUseRealtimeSlot = 0;
    }
    StoreStatCounter(sEngineStatShorelineVerticesFinal, vertexCount);

    EnsureNamedStat(sEngineStatShorelineTrianglesFinal, "Shoreline_Triangles");
    StoreStatCounter(sEngineStatShorelineTrianglesFinal, mShorelineTris);
  }

  /**
   * Destroys shoreline runtime state by calling `Destroy`, releasing shoreline
   * cell storage, and tearing down the spatial-db entry wrapper subobject.
   */
  Shoreline::~Shoreline()
  {
    Destroy();
  }

  /**
   * Runs the non-deleting destructor and conditionally frees `this` when the
   * low delete-flag bit is set.
   */
  Shoreline* Shoreline::DeleteWithFlag(
    const std::uint8_t deleteFlags
  )
  {
    this->~Shoreline();
    if ((deleteFlags & 0x1u) != 0u) {
      ::operator delete(this);
    }
    return this;
  }
} // namespace moho
