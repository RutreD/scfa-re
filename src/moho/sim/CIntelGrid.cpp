// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CIntelGrid.h"
#include "moho/console/CConCommand.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <new>
#include <typeinfo>
#include <vector>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/math/X87Math.h"
#include "moho/math/GridPos.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/STIMapReflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/reflection/Reflection.h"

namespace moho
{
  /**
   * Added in our engine implementation: CIntelGrid::Raster's row-major pass
   * (same grid). Live.
   */
  bool sim_IntelRasterRows = true;
  TConVar<bool> gTConVar_sim_IntelRasterRows(
    "sim_IntelRasterRows",
    "Raster intel circles row by row instead of column by column (same grid).",
    &sim_IntelRasterRows
  );

  /**
   * Added in our engine implementation: a same-radius intel move across cells writes only the cells the old
   * and new circles do not share (CIntelGrid::MoveCircle), instead of the whole old circle and the whole new
   * one. Same grid. Live.
   */
  bool sim_IntelMoveDiff = true;
  TConVar<bool> gTConVar_sim_IntelMoveDiff(
    "sim_IntelMoveDiff",
    "An intel source moving to another cell changes only the cells its old and new circles do not share (same grid).",
    &sim_IntelMoveDiff
  );
  /**
   * Test mode for sim_IntelMoveDiff: every move also runs the two rasters on the same starting grid and logs
   * `INTELMOVE mismatch` when the cells, bits or changed chunks differ (copies the whole grid per move; slow).
   */
  bool sim_IntelMoveDiffCheck = false;
  TConVar<bool> gTConVar_sim_IntelMoveDiffCheck(
    "sim_IntelMoveDiffCheck",
    "With sim_IntelMoveDiff, also run the two rasters per move and log an INTELMOVE mismatch when the grids differ "
    "(slow; for tests).",
    &sim_IntelMoveDiffCheck
  );
  bool sim_IntelGridBits = true;
  TConVar<bool> gTConVar_sim_IntelGridBits(
    "sim_IntelGridBits",
    "Intel point and rectangle tests read a bit per grid cell, kept next to the cell counts (same result, 64-bit).",
    &sim_IntelGridBits
  );
} // namespace moho

namespace
{
  [[nodiscard]] moho::CIntelGridTypeInfo* AcquireCIntelGridTypeInfo()
  {
    static moho::CIntelGridTypeInfo sInstance;
    return &sInstance;
  }

  template <class TTypeInfo>
  void ResetTypeInfoVectors(
    TTypeInfo& typeInfo
  ) noexcept
  {
    typeInfo.fields_ = fa::vector<scfa::RField>{};
    typeInfo.bases_ = fa::vector<scfa::RField>{};
  }

  /**
   * Then the inlined floor or ceil.
   */
  [[nodiscard]] std::int32_t FloorScaledToGridCell(
    const std::int32_t value,
    const float reciprocal
  ) noexcept
  {
    return fa::FloorToIntX87(static_cast<float>(value) * reciprocal);
  }

  [[nodiscard]] std::int32_t CeilScaledToGridCell(
    const std::int32_t value,
    const float reciprocal
  ) noexcept
  {
    return fa::CeilToIntX87(static_cast<float>(value) * reciprocal);
  }

  /**
   * Converts world-space rect bounds into grid-space bounds using floor for
   * min coordinates and ceil for max coordinates.
   */
  [[nodiscard]] scfa::Rect2i RectToGridCellBounds(
    const scfa::Rect2<int>& rect,
    const std::int32_t gridSize
  ) noexcept
  {
    const float reciprocal = 1.0f / static_cast<float>(gridSize);
    scfa::Rect2i out{};
    out.x0 = FloorScaledToGridCell(rect.x0, reciprocal);
    out.z0 = FloorScaledToGridCell(rect.z0, reciprocal);
    out.x1 = CeilScaledToGridCell(rect.x1, reciprocal);
    out.z1 = CeilScaledToGridCell(rect.z1, reciprocal);
    return out;
  }

  [[nodiscard]] scfa::RRef MakeCIntelGridRef(
    moho::CIntelGrid* const object
  ) noexcept
  {
    scfa::RRef out{};
    out.mObj = object;
    out.mType = scfa::RTypeOf<moho::CIntelGrid>();
    return out;
  }

  template <class TObject, class TBuildRef>
  [[nodiscard]] scfa::WriteArchive* WriteUnownedPointerSlot_UsingRRefBuilder(
    TObject* const* const objectSlot,
    scfa::WriteArchive* const archive,
    const scfa::RRef& ownerRef,
    TBuildRef&& buildRef
  )
  {
    if (!archive || !objectSlot) {
      return archive;
    }

    scfa::RRef pointerRef{};
    buildRef(&pointerRef, *objectSlot);
    scfa::WriteRawPointer(archive, pointerRef, scfa::TrackedPointerState::Unowned, ownerRef);
    return archive;
  }

  [[nodiscard]] moho::STIMap* ReadUnownedSTIMapPointer(
    scfa::ReadArchive* const archive,
    const scfa::RRef& ownerRef
  )
  {
    if (!archive) {
      return nullptr;
    }
    return scfa::ReadPointerSTIMap(archive, ownerRef);
  }

  [[nodiscard]] scfa::WriteArchive* WriteUnownedSTIMapPointerVariant1(
    moho::STIMap* const* const mapSlot,
    scfa::WriteArchive* const archive,
    const scfa::RRef& ownerRef
  )
  {
    return WriteUnownedPointerSlot_UsingRRefBuilder(
      mapSlot, archive, ownerRef, [](scfa::RRef* const outRef, moho::STIMap* const value) {
      if (!outRef) {
        return;
      }
      (void)scfa::RRef_STIMap(outRef, value);
    }
    );
  }

  [[nodiscard]] scfa::ReadArchive* ReadUnownedSTIMapPointerVariant1(
    const scfa::RRef& ownerRef,
    scfa::ReadArchive* const archive,
    moho::STIMap** const mapSlot
  )
  {
    if (mapSlot) {
      *mapSlot = ReadUnownedSTIMapPointer(archive, ownerRef);
    }
    return archive;
  }

  [[nodiscard]] scfa::RRef* FillCIntelGridRef(
    moho::CIntelGrid* const value,
    scfa::RRef* const outRef
  )
  {
    return scfa::RRef_CIntelGrid(outRef, value);
  }

} // namespace

namespace moho
{
  /**
   * Binds map source, allocates byte coverage grid, and sets delayed-update
   * storage to empty.
   */
  CIntelGrid::CIntelGrid(
    const STIMap* const map,
    const std::uint32_t size
  )
  {
    mMapData = const_cast<STIMap*>(map);
    const CHeightField* const heightField = mMapData ? mMapData->mHeightField.get() : nullptr;
    SCFA_ASSERT(heightField != nullptr);

    const std::int32_t cellSize = static_cast<std::int32_t>(size);
    const std::int32_t width = (heightField->width - 1) / cellSize;
    const std::int32_t height = (heightField->height - 1) / cellSize;

    mWidth = static_cast<std::uint32_t>(width);
    mHeight = static_cast<std::uint32_t>(height);

    const std::size_t cellCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    // Added in our engine implementation: the change flags after the cells
    // (`ChangedChunks`), all set.
    const std::size_t chunks = (cellCount + kChangeChunkCells - 1u) / kChangeChunkCells;
    mGrid.reset(new std::int8_t[cellCount + chunks]);
    std::memset(mGrid.get(), 0, cellCount);
    std::memset(mGrid.get() + cellCount, 1, chunks);
#if SCFA_ARCH_64BIT
    // sim_IntelGridBits: every cell is 0, so every bit is clear.
    mBitWords = (mWidth + 63u) / 64u;
    const std::size_t bitWordCount = static_cast<std::size_t>(mBitWords) * mHeight;
    mBits.reset(new std::uint64_t[bitWordCount == 0u ? 1u : bitWordCount]());
#endif

    mGridSize = size;
  }

#if SCFA_ARCH_64BIT // sim_IntelGridBits
  void CIntelGrid::RefreshBits(
    const std::uint32_t z,
    const std::uint32_t first,
    const std::uint32_t last
  ) noexcept
  {
    const std::int8_t* const row = mGrid.get() + static_cast<std::size_t>(z) * mWidth;
    std::uint64_t* const words = mBits.get() + static_cast<std::size_t>(z) * mBitWords;
    std::uint32_t x = first;
    while (x < last) {
      const std::uint32_t wordIndex = x >> 6u;
      const std::uint32_t wordEnd = std::min(last, (wordIndex + 1u) * 64u);
      std::uint64_t set = 0u;
      std::uint64_t mask = 0u;
      for (; x < wordEnd; ++x) {
        const std::uint64_t bit = std::uint64_t{1} << (x & 63u);
        mask |= bit;
        if (row[x] != 0) {
          set |= bit;
        }
      }
      words[wordIndex] = (words[wordIndex] & ~mask) | set;
    }
  }
#endif

  CIntelGrid::~CIntelGrid() = default;

  /**
   * Inlined into `SerConstructHelper<CIntelGrid>::Construct`.
   */
  void CIntelGrid::MemberConstruct(
    scfa::ReadArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    const scfa::RRef owner{};
    STIMap* map = nullptr;
    (void)ReadUnownedSTIMapPointerVariant1(owner, &archive, &map);

    unsigned int gridSize = 0u;
    archive.ReadUInt(&gridSize);
    constexpr unsigned int kMaxGridSize = 1u << 16u;
    if (map == nullptr || map->mHeightField == nullptr || gridSize == 0u || gridSize > kMaxGridSize) {
      throw scfa::SerializationError("State check did not pass: an intel grid has a map and a cell size");
    }

    scfa::RRef gridRef{};
    (void)FillCIntelGridRef(new CIntelGrid(map, gridSize), &gridRef);
    result.SetUnowned(gridRef, 0u);
  }

  // `IsVisible(int, int)` is defined inline in CIntelGrid.h.

  /**
   * Checks one integer grid cell directly against bounds and visibility storage.
   */
  bool CIntelGrid::IsVisible(
    const moho::math::Vector2i& gridCell
  ) const
  {
    const std::uint32_t x = static_cast<std::uint32_t>(gridCell.x);
    const std::uint32_t z = static_cast<std::uint32_t>(gridCell.y);
#if SCFA_ARCH_64BIT
    if (sim_IntelGridBits) {
      return x < mWidth && z < mHeight && CellBit(x, z);
    }
#endif
    return x < mWidth && z < mHeight && mGrid[z * mWidth + x] != 0;
  }

  /**
   * Converts world-space position into one grid cell and forwards to the
   * integer-grid visibility lane.
   */
  bool CIntelGrid::IsVisible(
    const moho::math::Vector3f& position
  ) const
  {
    const GridPos gridPosition(const_cast<moho::math::Vector3f*>(&position), static_cast<int>(mGridSize));
    return IsVisible(gridPosition.x, gridPosition.z);
  }

  /**
   * Converts world-space rectangle to grid-cell bounds and returns true when any
   * covered cell in the intel grid is non-zero.
   */
  bool CIntelGrid::IsVisible(
    const scfa::Rect2<int>& rect,
    const bool /*unused*/
  ) const
  {
    if (!mGrid || mGridSize == 0u || mWidth == 0u || mHeight == 0u) {
      return false;
    }

    const scfa::Rect2i gridRect = RectToGridCellBounds(rect, static_cast<std::int32_t>(mGridSize));

    const std::int32_t minX = std::max<std::int32_t>(0, gridRect.x0);
    const std::int32_t minZ = std::max<std::int32_t>(0, gridRect.z0);
    const std::int32_t maxX = std::min<std::int32_t>(gridRect.x1, static_cast<std::int32_t>(mWidth));
    const std::int32_t maxZ = std::min<std::int32_t>(gridRect.z1, static_cast<std::int32_t>(mHeight));
    if (minX >= maxX || minZ >= maxZ) {
      return false;
    }

#if SCFA_ARCH_64BIT
    if (sim_IntelGridBits) {
      // Added in our engine implementation: a clear bit is a cell of 0, so only the cells of set bits are read, for the
      // sign that a bit doesn't hold.
      const std::uint32_t first = static_cast<std::uint32_t>(minX);
      const std::uint32_t end = static_cast<std::uint32_t>(maxX);
      for (std::uint32_t z = static_cast<std::uint32_t>(minZ); z < static_cast<std::uint32_t>(maxZ); ++z) {
        const std::uint64_t* const words = mBits.get() + static_cast<std::size_t>(z) * mBitWords;
        for (std::uint32_t word = first >> 6u; word <= (end - 1u) >> 6u; ++word) {
          std::uint64_t set = words[word];
          if (word == first >> 6u) {
            set &= ~std::uint64_t{0} << (first & 63u);
          }
          if (word == (end - 1u) >> 6u) {
            set &= ~std::uint64_t{0} >> (63u - ((end - 1u) & 63u));
          }
          for (; set != 0u; set &= set - 1u) {
            const std::uint32_t x = (word << 6u) + static_cast<std::uint32_t>(std::countr_zero(set));
            if (mGrid[static_cast<std::size_t>(z) * mWidth + x] > 0) {
              return true;
            }
          }
        }
      }
      return false;
    }
#endif

    for (std::int32_t z = minZ; z < maxZ; ++z) {
      const std::size_t rowBase = static_cast<std::size_t>(z) * static_cast<std::size_t>(mWidth);
      for (std::int32_t x = minX; x < maxX; ++x) {
        const std::size_t index = rowBase + static_cast<std::size_t>(x);
        // STRICTLY positive, and the asymmetry with the point overloads above
        // is deliberate in the original. This scan is
        // `while (*(char *)(...) <= 0) ++x;` -- a SIGNED compare that keeps
        // walking on a negative cell.
        //
        // It matters because `mGrid` is `std::int8_t` and `Raster` applies
        // `cell += ±1`, so an unbalanced SubViz can drive a cell below zero.
        // Reading that as visible handed coverage to `ReconCanDetect`'s rect
        // queries (the decal and terrain-fog reveals) over ground no army was
        // actually watching.
        if (mGrid[index] > 0) {
          return true;
        }
      }
    }
    return false;
  }

  namespace
  {
    /**
     * Added in our engine implementation (sim_ParallelIntel): this thread's held writes, when it defers them.
     */
    thread_local std::vector<CIntelGrid::SDeferredWrite>* tDeferredWrites = nullptr;
  } // namespace

  void CIntelGrid::DeferWrites(
    std::vector<SDeferredWrite>* const writes
  ) noexcept
  {
    tDeferredWrites = writes;
  }

  void CIntelGrid::ApplyDeferred(
    const SDeferredWrite& write
  )
  {
    CIntelGrid& grid = *write.mGrid;
    switch (write.mKind) {
    case 0u:
      grid.SubtractCircle(write.mFrom, write.mRadius);
      break;
    case 1u:
      grid.AddCircle(write.mFrom, write.mRadius);
      break;
    default:
      grid.MoveCircle(write.mFrom, write.mTo, write.mRadius);
      break;
    }
  }

  void CIntelGrid::AddCircle(
    const moho::math::Vector3f& position,
    const std::uint32_t radius
  )
  {
    if (std::vector<SDeferredWrite>* const deferred = tDeferredWrites; deferred != nullptr) [[unlikely]] {
      deferred->push_back(SDeferredWrite{this, position, position, radius, 1u});
      return;
    }
    Raster(position, radius / mGridSize, true);
  }

  void CIntelGrid::SubtractCircle(
    const moho::math::Vector3f& position,
    const std::uint32_t radius
  )
  {
    if (std::vector<SDeferredWrite>* const deferred = tDeferredWrites; deferred != nullptr) [[unlikely]] {
      deferred->push_back(SDeferredWrite{this, position, position, radius, 0u});
      return;
    }
    Raster(position, radius / mGridSize, false);
  }

  void CIntelGrid::Tick(
    const std::int32_t dTicks
  )
  {
    if (mUpdateList.empty()) {
      return;
    }

    for (SDelayedSubVizInfo* update = mUpdateList.begin(); update != mUpdateList.end();) {
      update->mTicksTilUpdate -= dTicks;
      if (update->mTicksTilUpdate > 0) {
        ++update;
        continue;
      }

      const auto radiusInCells = static_cast<std::uint32_t>(update->mRadius / static_cast<float>(mGridSize));
      Raster(update->mLastPos, radiusInCells, false);

      // `erase(pos)`: shift the tail down, drop the end.
      update = mUpdateList.erase(update);
    }
  }

  void CIntelGrid::UpdateChecksum(
    scfa::MD5Context& /*context*/
  )
  {
    // Binary implementation is an explicit no-op (`retn`).
  }

  void CIntelGrid::MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    int /*version*/,
    const scfa::RRef& ownerRef,
    scfa::SerSaveConstructArgsResult& result
  )
  {
    (void)WriteUnownedSTIMapPointerVariant1(&mMapData, &archive, ownerRef);
    archive.WriteInt(static_cast<std::int32_t>(mGridSize));
    result.SetUnowned(0);
  }

  namespace
  {
    /**
     * Limits of the row-major traversal: inputs where `gridPos.z +/- leg` cannot overflow and the per-column and
     * per-row buffers fit.
     */
    constexpr std::int32_t kRowMajorMaxColumns = 1024;
    constexpr std::int32_t kRowMajorMaxRows = 1024;
    constexpr std::int32_t kRowMajorMaxRadius = 1 << 15;
    constexpr std::int32_t kRowMajorMaxCenter = 1 << 24;

    /**
     * One circle as `Raster` places it: its grid cell, its cell radius and the columns [x, xMax) it covers.
     */
    struct CircleFrame
    {
      GridPos gridPos{};
      std::int32_t radius = 0;
      std::int32_t x = 0;
      std::int32_t xMax = 0;

      [[nodiscard]] bool Empty() const noexcept
      {
        return x >= xMax;
      }
    };

    [[nodiscard]] CircleFrame FrameCircle(
      const moho::math::Vector3f& position,
      const std::uint32_t radiusInCells,
      const std::uint32_t gridSize,
      const std::int32_t width
    ) noexcept
    {
      CircleFrame frame;
      moho::math::Vector3f mutablePos = position;
      frame.gridPos = GridPos(&mutablePos, static_cast<std::int32_t>(gridSize));
      frame.radius = static_cast<std::int32_t>(radiusInCells);

      frame.x = frame.gridPos.x - frame.radius;
      if (frame.x >= width) {
        frame.x = width;
      }
      if (frame.x < 0) {
        frame.x = 0;
      }

      frame.xMax = width;
      if (frame.gridPos.x + frame.radius < width) {
        frame.xMax = frame.gridPos.x + frame.radius;
      }
      if (frame.xMax < 0) {
        frame.xMax = 0;
      }
      return frame;
    }

    /**
     * Added in our engine implementation (`ChangedChunks`): every chunk the circle's rows can touch (each
     * column's rows lie within `gridPos.z +- radius`). Only a server's view code reads them.
     */
    void MarkCircleChunks(
      const CircleFrame& frame,
      const std::int32_t width,
      const std::int32_t height,
      std::uint8_t* const chunks
    ) noexcept
    {
      const std::int64_t zLo =
        std::clamp<std::int64_t>(static_cast<std::int64_t>(frame.gridPos.z) - frame.radius, 0, height);
      const std::int64_t zHi =
        std::clamp<std::int64_t>(static_cast<std::int64_t>(frame.gridPos.z) + frame.radius, 0, height);
      if (zLo < zHi) {
        const auto firstChunk = static_cast<std::size_t>((zLo * width + frame.x) / CIntelGrid::kChangeChunkCells);
        const auto lastChunk =
          static_cast<std::size_t>(((zHi - 1) * width + frame.xMax - 1) / CIntelGrid::kChangeChunkCells);
        for (std::size_t chunk = firstChunk; chunk <= lastChunk; ++chunk) {
          chunks[chunk] = 1u;
        }
      }
    }

    /**
     * Every traversal goes through it.
     */
    void ColumnSpan(
      const CircleFrame& frame,
      const std::int32_t height,
      const std::int32_t columnXDistance,
      std::int32_t& zBegin,
      std::int32_t& zEnd
    ) noexcept
    {
      const std::int32_t radiusSq = frame.radius * frame.radius;
      const std::int32_t leg =
        static_cast<std::int32_t>(std::sqrt(static_cast<float>(radiusSq - columnXDistance * columnXDistance)));

      zBegin = frame.gridPos.z - leg;
      if (zBegin >= height) {
        zBegin = height;
      }
      if (zBegin < 0) {
        zBegin = 0;
      }

      zEnd = frame.gridPos.z + leg;
      if (zEnd >= height) {
        zEnd = height;
      }
      if (zEnd < 0) {
        zEnd = 0;
      }
    }

    /**
     * A circle's covered cells as one column span `[first, last)` (grid columns) per row, rows
     * `[zFirst, zFirst + count)`.
     */
    struct CircleRows
    {
      std::int32_t zFirst = 0;
      std::int32_t count = 0;
      std::int32_t first[kRowMajorMaxRows];
      std::int32_t last[kRowMajorMaxRows];
    };

    /**
     * This turns the same covered set into row spans. Returns false where the row-major limits do not hold. Why the row
     * spans are the identical set:.
     */
    [[nodiscard]] bool RowsOf(
      const CircleFrame& frame,
      const std::int32_t height,
      CircleRows& out
    ) noexcept
    {
      const std::int32_t columnCount = frame.xMax - frame.x;
      if (
        columnCount > kRowMajorMaxColumns || frame.radius < 0 || frame.radius > kRowMajorMaxRadius ||
        frame.gridPos.z < -kRowMajorMaxCenter || frame.gridPos.z > kRowMajorMaxCenter
      ) {
        return false;
      }

      std::int32_t zBegin[kRowMajorMaxColumns];
      std::int32_t zEnd[kRowMajorMaxColumns];
      std::int32_t widest = 0;
      std::int32_t xDistance = frame.gridPos.x - frame.x;
      for (std::int32_t column = 0; column < columnCount; ++column, --xDistance) {
        ColumnSpan(frame, height, xDistance, zBegin[column], zEnd[column]);
        if (zEnd[column] - zBegin[column] > zEnd[widest] - zBegin[widest]) {
          widest = column;
        }
      }

      const std::int32_t rows = zEnd[widest] - zBegin[widest];
      if (rows > kRowMajorMaxRows) {
        return false;
      }
      out.zFirst = zBegin[widest];
      out.count = rows > 0 ? rows : 0;

      for (std::int32_t row = 0; row < out.count; ++row) {
        const std::int32_t z = out.zFirst + row;
        const auto covers = [&](const std::int32_t column) {
          return zBegin[column] <= z && z < zEnd[column];
        };

        // Coverage rises over [0, widest] and falls over [widest, columnCount).
        std::int32_t first = 0;
        for (std::int32_t count = widest; count > 0;) {
          const std::int32_t step = count / 2;
          if (!covers(first + step)) {
            first += step + 1;
            count -= step + 1;
          } else {
            count = step;
          }
        }
        std::int32_t last = widest + 1;
        for (std::int32_t count = columnCount - last; count > 0;) {
          const std::int32_t step = count / 2;
          if (covers(last + step)) {
            last += step + 1;
            count -= step + 1;
          } else {
            count = step;
          }
        }

        out.first[row] = frame.x + first;
        out.last[row] = frame.x + last;
      }
      return true;
    }
  } // namespace

  void CIntelGrid::Raster(
    const moho::math::Vector3f& position,
    const std::uint32_t radiusInCells,
    const bool doAdd
  )
  {
    const std::int32_t width = static_cast<std::int32_t>(mWidth);
    const std::int32_t height = static_cast<std::int32_t>(mHeight);
    const CircleFrame frame = FrameCircle(position, radiusInCells, mGridSize, width);
    if (frame.Empty()) {
      return;
    }

    // Added in our engine implementation: the chunks this circle can touch,
    // before the writes below.
    MarkCircleChunks(frame, width, height, ChangedChunks());

    const std::int8_t cellDelta = static_cast<std::int8_t>(doAdd ? 1 : -1);

    if (sim_IntelRasterRows) {
      CircleRows rows;
      if (RowsOf(frame, height, rows)) {
        for (std::int32_t row = 0; row < rows.count; ++row) {
          const std::int32_t z = rows.zFirst + row;
          std::int8_t* const cells = mGrid.get() + static_cast<std::size_t>(z) * mWidth;
          for (std::int32_t column = rows.first[row]; column < rows.last[row]; ++column) {
            cells[column] = static_cast<std::int8_t>(cells[column] + cellDelta);
          }
#if SCFA_ARCH_64BIT // sim_IntelGridBits
          if (rows.first[row] < rows.last[row]) {
            RefreshBits(
              static_cast<std::uint32_t>(z),
              static_cast<std::uint32_t>(rows.first[row]),
              static_cast<std::uint32_t>(rows.last[row])
            );
          }
#endif
        }
        return;
      }
    }

    std::int32_t xDistance = frame.gridPos.x - frame.x;
    for (std::int32_t x = frame.x; x < frame.xMax; ++x, --xDistance) {
      std::int32_t z = 0;
      std::int32_t zMax = 0;
      ColumnSpan(frame, height, xDistance, z, zMax);

      for (; z < zMax; ++z) {
        std::int8_t& cell = mGrid[x + z * width];
        cell = static_cast<std::int8_t>(cell + cellDelta);
#if SCFA_ARCH_64BIT // sim_IntelGridBits
        RefreshBits(static_cast<std::uint32_t>(z), static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(x) + 1u);
#endif
      }
    }
  }

  void CIntelGrid::MoveCircle(
    const moho::math::Vector3f& from,
    const moho::math::Vector3f& to,
    const std::uint32_t radius
  )
  {
    if (std::vector<SDeferredWrite>* const deferred = tDeferredWrites; deferred != nullptr) [[unlikely]] {
      deferred->push_back(SDeferredWrite{this, from, to, radius, 2u});
      return;
    }
    if (!sim_IntelMoveDiffCheck) {
      MoveCircleDiff(from, to, radius);
      return;
    }

    // The grid buffer holds the cells and, after them, the changed-chunk bytes.
    const std::size_t gridBytes = static_cast<std::size_t>(mWidth) * mHeight + ChangeChunkCount();
    const std::vector<std::int8_t> start(mGrid.get(), mGrid.get() + gridBytes);
#if SCFA_ARCH_64BIT // sim_IntelGridBits
    const std::size_t bitWords = static_cast<std::size_t>(mHeight) * mBitWords;
    const std::vector<std::uint64_t> startBits(mBits.get(), mBits.get() + bitWords);
#endif

    MoveCircleDiff(from, to, radius);
    const std::vector<std::int8_t> diffCells(mGrid.get(), mGrid.get() + gridBytes);
#if SCFA_ARCH_64BIT // sim_IntelGridBits
    const std::vector<std::uint64_t> diffBits(mBits.get(), mBits.get() + bitWords);
    std::copy(startBits.begin(), startBits.end(), mBits.get());
#endif
    std::copy(start.begin(), start.end(), mGrid.get());

    SubtractCircle(from, radius);
    AddCircle(to, radius);

    const bool cellsSame = std::equal(diffCells.begin(), diffCells.end(), mGrid.get());
#if SCFA_ARCH_64BIT // sim_IntelGridBits
    const bool bitsSame = std::equal(diffBits.begin(), diffBits.end(), mBits.get());
#else
    const bool bitsSame = true;
#endif
    if (!cellsSame || !bitsSame) {
      scfa::Logf(
        "INTELMOVE mismatch: grid %ux%u cell size %u radius %u from (%.3f, %.3f) to (%.3f, %.3f) cells %s bits %s",
        mWidth,
        mHeight,
        mGridSize,
        radius,
        static_cast<double>(from.x),
        static_cast<double>(from.z),
        static_cast<double>(to.x),
        static_cast<double>(to.z),
        cellsSame ? "same" : "differ",
        bitsSame ? "same" : "differ"
      );
    }
  }

  void CIntelGrid::MoveCircleDiff(
    const moho::math::Vector3f& from,
    const moho::math::Vector3f& to,
    const std::uint32_t radius
  )
  {
    const std::uint32_t radiusInCells = radius / mGridSize;
    const std::int32_t width = static_cast<std::int32_t>(mWidth);
    const std::int32_t height = static_cast<std::int32_t>(mHeight);
    const CircleFrame before = FrameCircle(from, radiusInCells, mGridSize, width);
    const CircleFrame after = FrameCircle(to, radiusInCells, mGridSize, width);

    CircleRows rowsBefore;
    CircleRows rowsAfter;
    if (
      !sim_IntelRasterRows || (!before.Empty() && !RowsOf(before, height, rowsBefore)) ||
      (!after.Empty() && !RowsOf(after, height, rowsAfter))
    ) {
      Raster(from, radiusInCells, false);
      Raster(to, radiusInCells, true);
      return;
    }

    // The chunks both rasters would mark (marking is idempotent, so the union is the same).
    if (!before.Empty()) {
      MarkCircleChunks(before, width, height, ChangedChunks());
    }
    if (!after.Empty()) {
      MarkCircleChunks(after, width, height, ChangedChunks());
    }

    // An empty circle has no rows (count 0). Rows of only one circle get that circle's whole span.
    std::int32_t zLo = std::numeric_limits<std::int32_t>::max();
    std::int32_t zHi = std::numeric_limits<std::int32_t>::min();
    for (const CircleRows* const rows : {&rowsBefore, &rowsAfter}) {
      if (rows->count > 0) {
        zLo = std::min(zLo, rows->zFirst);
        zHi = std::max(zHi, rows->zFirst + rows->count);
      }
    }

    // A cell both circles cover gets -1 then +1 from the two rasters: unchanged. The others get one change each:
    // -1 where only the old circle reaches, +1 where only the new one does. int8 addition modulo 256 commutes, and
    // the bits are a function of the final cells, so refreshing the changed cells' bits gives the same bits.
    for (std::int32_t z = zLo; z < zHi; ++z) {
      std::int32_t a0 = 0;
      std::int32_t a1 = 0;
      std::int32_t b0 = 0;
      std::int32_t b1 = 0;
      if (const std::int32_t row = z - rowsBefore.zFirst; row >= 0 && row < rowsBefore.count) {
        a0 = rowsBefore.first[row];
        a1 = rowsBefore.last[row];
      }
      if (const std::int32_t row = z - rowsAfter.zFirst; row >= 0 && row < rowsAfter.count) {
        b0 = rowsAfter.first[row];
        b1 = rowsAfter.last[row];
      }
      if (a0 == b0 && a1 == b1) {
        continue;
      }

      std::int8_t* const cells = mGrid.get() + static_cast<std::size_t>(z) * mWidth;
      const auto apply = [&](const std::int32_t lo, const std::int32_t hi, const std::int8_t delta) {
        if (lo >= hi) {
          return;
        }
        for (std::int32_t column = lo; column < hi; ++column) {
          cells[column] = static_cast<std::int8_t>(cells[column] + delta);
        }
#if SCFA_ARCH_64BIT // sim_IntelGridBits
        RefreshBits(static_cast<std::uint32_t>(z), static_cast<std::uint32_t>(lo), static_cast<std::uint32_t>(hi));
#endif
      };

      // [a0, a1) minus [b0, b1), then [b0, b1) minus [a0, a1): at most two pieces each, all four disjoint. An
      // empty span (equal ends) leaves the other one whole.
      apply(a0, std::min(a1, b0), -1);
      apply(std::max(a0, b1), a1, -1);
      apply(b0, std::min(b1, a0), 1);
      apply(std::max(b0, a1), b1, 1);
    }
  }

  CIntelGridTypeInfo::CIntelGridTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CIntelGrid), this);
  }

  CIntelGridTypeInfo::~CIntelGridTypeInfo() = default;

  const char* CIntelGridTypeInfo::GetName() const
  {
    return "CIntelGrid";
  }

  void CIntelGridTypeInfo::Init()
  {
    size_ = sizeof(CIntelGrid);
    scfa::RType::Init();
    Finish();
  }

  void register_CIntelGridTypeInfo()
  {
    (void)AcquireCIntelGridTypeInfo();
  }
} // namespace moho

namespace scfa
{
  scfa::RRef* RRef_CIntelGrid(
    scfa::RRef* const outRef,
    moho::CIntelGrid* const value
  )
  {
    if (!outRef) {
      return nullptr;
    }

    *outRef = MakeCIntelGridRef(value);
    return outRef;
  }
} // namespace scfa

namespace
{
  struct CIntelGridReflectionBootstrap
  {
    CIntelGridReflectionBootstrap()
    {
      moho::register_CIntelGridTypeInfo();
    }
  };

  [[maybe_unused]] CIntelGridReflectionBootstrap gCIntelGridReflectionBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CIntelGridTypeInfo_d0037a,
  moho::register_CIntelGridTypeInfo
)

namespace moho
{
  struct CIntelGridSaveConstruct : scfa::SerSaveConstructHelper<CIntelGrid>
  {};

  struct CIntelGridConstruct : scfa::SerConstructHelper<CIntelGrid>
  {};
} // namespace moho

namespace
{
  moho::CIntelGridSaveConstruct gCIntelGridSaveConstruct;

  moho::CIntelGridConstruct gCIntelGridConstruct;
} // namespace

namespace moho
{
  struct CIntelGridSerializer : scfa::SerSaveLoadHelper<CIntelGrid>
  {};
} // namespace moho

namespace
{
  moho::CIntelGridSerializer gCIntelGridSerializer;
} // namespace
