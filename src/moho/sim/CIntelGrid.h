// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include <vector>
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/reflection/Reflection.h"
#include "legacy/containers/Vector.h"
#include "moho/math/Vector2.h"
#include "moho/math/Vector3.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace scfa
{
  struct MD5Context;
  class SerConstructResult;
  struct SerHelperBase;
  class SerSaveConstructArgsResult;
} // namespace scfa

namespace moho
{
  class CIntelGrid;
}

namespace scfa
{
  /**
   * Builds one typed reflection reference for a `CIntelGrid*` pointer.
   */
  scfa::RRef* RRef_CIntelGrid(scfa::RRef* outRef, moho::CIntelGrid* value);
} // namespace scfa

namespace moho
{
  class STIMap;

  struct SDelayedSubVizInfo
  {
    static scfa::RType* sType;
    [[nodiscard]] static scfa::RType* StaticGetClass();

    moho::math::Vector3f mLastPos;
    float mRadius;
    std::int32_t mTicksTilUpdate;

    /**
     * Loads `mLastPos`, `mRadius`, and `mTicksTilUpdate` from archive lanes.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Writes `mLastPos`, `mRadius`, and `mTicksTilUpdate` into archive lanes.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };

  /**
   * Added in our engine implementation (64-bit): the intel point tests read a bit per cell instead of the cell
   * byte (same result).
   */
  extern bool sim_IntelGridBits;

  class CIntelGrid
  {
  public:
    /**
     * Nothing: the construct hook rebuilds the grid from its map and size; the cells are not archived.
     * `scfa::SerSaveLoadHelper<CIntelGrid>::Deserialize` and `Serialize` are a bare `ret`.
     */
    void MemberDeserialize(
      scfa::ReadArchive*
    )
    {}
    void MemberSerialize(
      scfa::WriteArchive*
    ) const
    {}

    inline static scfa::RType* sType = nullptr;

    /**
     * Binds map source, allocates byte coverage grid, and sets delayed-update
     * storage to empty.
     */
    CIntelGrid(const STIMap* map, std::uint32_t size);

    /**
     * Implicit in effect: `mUpdateList` frees its storage, then `mGrid` its
     * cells (members in reverse order).
     */
    ~CIntelGrid();

    /**
     * Reads the map and the cell size and builds a grid on them for an archive
     * load. Inlined into `SerConstructHelper<CIntelGrid>::Construct`.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Returns true when `(x,z)` is inside the intel grid bounds and the cell visibility byte is non-zero. Same body,
     * same result.
     */
    [[nodiscard]] bool IsVisible(
      const std::int32_t x,
      const std::int32_t z
    ) const
    {
      if (x < 0 || z < 0) {
        return false;
      }

      const std::uint32_t ux = static_cast<std::uint32_t>(x);
      const std::uint32_t uz = static_cast<std::uint32_t>(z);
      if (ux >= mWidth || uz >= mHeight) {
        return false;
      }

#if SCFA_ARCH_64BIT
      if (sim_IntelGridBits) {
        return CellBit(ux, uz);
      }
#endif
      return mGrid[uz * mWidth + ux] != 0;
    }

    /**
     * Returns true when integer grid coordinates are inside bounds and the
     * addressed visibility byte is non-zero.
     */
    [[nodiscard]] bool IsVisible(const moho::math::Vector2i& gridCell) const;

    /**
     * Converts world-space position to grid coordinates and returns true when
     * the mapped cell is inside bounds and has non-zero visibility.
     */
    [[nodiscard]] bool IsVisible(const moho::math::Vector3f& position) const;

    /**
     * Converts world-space rectangle bounds into grid-cell bounds and returns
     * true when any covered grid cell is visible.
     */
    [[nodiscard]] bool IsVisible(const scfa::Rect2<int>& rect, bool unused = false) const;

    /**
     * Converts world radius to cell radius and adds +1 coverage over the
     * rasterized circle.
     */
    void AddCircle(const moho::math::Vector3f& position, std::uint32_t radius);

    /**
     * Converts world radius to cell radius and subtracts 1 coverage over the
     * rasterized circle.
     */
    void SubtractCircle(const moho::math::Vector3f& position, std::uint32_t radius);

    /**
     * Added in our engine implementation (`sim_IntelMoveDiff`): `SubtractCircle(from, radius)` then
     * `AddCircle(to, radius)` in one pass that writes only the cells one circle covers and the other does not.
     */
    void MoveCircle(const moho::math::Vector3f& from, const moho::math::Vector3f& to, std::uint32_t radius);

    /**
     * Added in our engine implementation (`sim_ParallelIntel`): one write held back. Every write adds or removes one
     * circle's coverage (int8 addition), so a grid's held writes give the same cells in any order.
     */
    struct SDeferredWrite
    {
      CIntelGrid* mGrid;
      moho::math::Vector3f mFrom; // the position of an add or a subtract
      moho::math::Vector3f mTo;
      std::uint32_t mRadius;
      std::uint8_t mKind; // 0 subtract, 1 add, 2 move
    };

    /**
     * Added in our engine implementation (`sim_ParallelIntel`): while set, this thread's writes to any grid are
     * appended to `writes` instead of made.
     */
    static void DeferWrites(std::vector<SDeferredWrite>* writes) noexcept;

    /**
     * Added in our engine implementation (`sim_ParallelIntel`): makes one held write.
     */
    static void ApplyDeferred(const SDeferredWrite& write);

    /**
     * Advances delayed subtraction timers and applies expired raster removals.
     */
    void Tick(std::int32_t dTicks);

    /**
     * Explicit no-op checksum lane (`retn` in binary).
     */
    void UpdateChecksum(scfa::MD5Context& context);

    /**
     * Saves construct args (`STIMap*`, `mGridSize`) as unowned tracked pointer
     * payload for serializer construct callback.
     */
    void MemberSaveConstructArgs(
      scfa::WriteArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerSaveConstructArgsResult& result
    );

    /**
     * Added in our engine implementation (dedicated server, plan #118): which parts of the grid a
     * raster may have changed since the reader last cleared them, so a server encoding every
     * army's grid each beat reads only those. One byte per `kChangeChunkCells` cells in row-major
     * order, kept after the cells in the grid's own buffer; the sim only sets them and never reads
     * them, so they change nothing it computes. They start set.
     */
    static constexpr std::uint32_t kChangeChunkCells = 4096u;
    [[nodiscard]] std::uint32_t ChangeChunkCount() const noexcept
    {
      return (mWidth * mHeight + kChangeChunkCells - 1u) / kChangeChunkCells;
    }
    [[nodiscard]] std::uint8_t* ChangedChunks() noexcept
    {
      return reinterpret_cast<std::uint8_t*>(mGrid.get() + static_cast<std::size_t>(mWidth) * mHeight);
    }
    [[nodiscard]] const std::uint8_t* ChangedChunks() const noexcept
    {
      return reinterpret_cast<const std::uint8_t*>(mGrid.get() + static_cast<std::size_t>(mWidth) * mHeight);
    }

  private:
    /**
     * Applies +/-1 over the filled cell-space circle.
     */
    void Raster(const moho::math::Vector3f& position, std::uint32_t radiusInCells, bool doAdd);

    /**
     * `MoveCircle` without its `sim_IntelMoveDiffCheck` comparison.
     */
    void MoveCircleDiff(const moho::math::Vector3f& from, const moho::math::Vector3f& to, std::uint32_t radius);

  public:
    STIMap* mMapData;
    std::unique_ptr<std::int8_t[]> mGrid;
    std::uint32_t mWidth;
    std::uint32_t mHeight;
    fa::vector<SDelayedSubVizInfo> mUpdateList;
    std::uint32_t mGridSize;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_IntelGridBits): bit x of row z is `mGrid[z * mWidth + x] != 0`,
     * rows of `mBitWords` 64-bit words. `Raster`, the only writer of the cells after construction, keeps it. The
     * point tests read it: an eighth of the bytes, so the grids the recon probes hit stay in the processor
     * cache.
     */
    std::unique_ptr<std::uint64_t[]> mBits;
    std::uint32_t mBitWords = 0;

    [[nodiscard]] bool CellBit(
      const std::uint32_t x,
      const std::uint32_t z
    ) const noexcept
    {
      return ((mBits[static_cast<std::size_t>(z) * mBitWords + (x >> 6u)] >> (x & 63u)) & 1u) != 0u;
    }
    /**
     * Sets the bits of row `z`, columns [first, last), from the cells.
     */
    void RefreshBits(std::uint32_t z, std::uint32_t first, std::uint32_t last) noexcept;
#endif
  };

  class CIntelGridTypeInfo : public scfa::RType
  {
  public:
    /**
     * Constructs `CIntelGrid` type-info storage and preregisters RTTI mapping.
     */
    CIntelGridTypeInfo();

    ~CIntelGridTypeInfo() override;

    [[nodiscard]]
    const char* GetName() const override;

    void Init() override;
  };

  /**
   * Forces startup construction for `CIntelGridTypeInfo`.
   */
  void register_CIntelGridTypeInfo();
} // namespace moho
