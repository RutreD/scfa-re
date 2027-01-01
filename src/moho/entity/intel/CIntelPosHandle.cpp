// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CIntelPosHandle.h"
#include "moho/console/CConCommand.h"

#include <cstring>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Logging.h"
#include "moho/ai/CAiReconDBImpl.h"
#include "moho/math/GridPos.h"
#include "moho/sim/CIntelGrid.h"

namespace moho
{
  /**
   * Added in our engine implementation: a same-radius move within the same raster cell only stores
   * the position. Live.
   */
  bool sim_IntelSameCellMove = true;
  TConVar<bool> gTConVar_sim_IntelSameCellMove(
    "sim_IntelSameCellMove",
    "Skip the cancelling remove/add rasters when an intel source moves within its grid cell (same grids).",
    &sim_IntelSameCellMove
  );

  extern bool sim_IntelMoveDiff; // CIntelGrid.cpp
} // namespace moho

namespace
{

  [[nodiscard]]
  scfa::RRef MakeSharedIntelGridRef(
    moho::CIntelGrid* const intelGrid
  )
  {
    scfa::RRef out{};
    out.mObj = intelGrid;
    out.mType = scfa::RTypeOf<moho::CIntelGrid>();
    return out;
  }

  /**
   * Whether `CIntelGrid::Raster` covers the same cells for `movedPos` as for `lastPos` on a grid of `gridSize`.
   * Raster's footprint is a function of `GridPos(pos, gridSize)`.
   */
  [[nodiscard]] bool RasterCellUnchanged(
    moho::math::Vector3f lastPos,
    moho::math::Vector3f movedPos,
    const std::uint32_t gridSize
  ) noexcept
  {
    const moho::GridPos lastCell(&lastPos, static_cast<int>(gridSize));
    const moho::GridPos movedCell(&movedPos, static_cast<int>(gridSize));
    return lastCell.x == movedCell.x && lastCell.z == movedCell.z;
  }

  /**
   * Whether `SubViz` at `mLastPos` followed by `AddViz` at `newPos`, at an unchanged radius, leaves every grid exactly
   * as it was.
   */
  [[nodiscard]] bool MoveKeepsRasterFootprint(
    const moho::CIntelPosHandle& handle,
    const moho::math::Vector3f& newPos
  ) noexcept
  {
    constexpr std::uint32_t kCounterIntelCellSize = moho::CAiReconDBImpl::kIntelGridCellSize;
    if (const moho::CIntelGrid* const grid = handle.mGrid.get(); grid != nullptr) {
      if (!RasterCellUnchanged(handle.mLastPos, newPos, grid->mGridSize)) {
        return false;
      }
      if (grid->mGridSize == kCounterIntelCellSize) {
        return true;
      }
    }
    return RasterCellUnchanged(handle.mLastPos, newPos, kCounterIntelCellSize);
  }

  /**
   * Rebuilds one position-watch entry's coverage when the requested position or radius differs from the stored state by
   * calling `SubViz`, updating the cached fields, then calling `AddViz`.
   */
  void RebuildEntityPositionWatchCoverage(
    moho::CIntelPosHandle* const entry,
    const moho::math::Vector3f& newPos,
    const std::uint32_t requestedRadius
  )
  {
    if (newPos != entry->mLastPos || requestedRadius != entry->mRadius) {
      if (
        moho::sim_IntelSameCellMove && requestedRadius == entry->mRadius && MoveKeepsRasterFootprint(*entry, newPos)
      ) {
        entry->mLastPos = newPos;
        return;
      }

      // Added in our engine implementation (sim_IntelMoveDiff): a plain handle's SubViz and AddViz at an
      // unchanged radius are one grid's SubtractCircle(mLastPos) and AddCircle(newPos) when it is enabled with a
      // radius and a grid (their own conditions); MoveCircle writes the same cells in one pass. A counter-intel
      // handle rasters into other armies' grids and keeps the two calls.
      if (
        moho::sim_IntelMoveDiff && requestedRadius == entry->mRadius && entry->mEnabled != 0u && entry->mRadius != 0u &&
        typeid(*entry) == typeid(moho::CIntelPosHandle)
      ) {
        if (moho::CIntelGrid* const grid = entry->mGrid.get(); grid != nullptr) {
          grid->MoveCircle(entry->mLastPos, newPos, entry->mRadius);
          entry->mLastPos = newPos;
          return;
        }
      }

      entry->SubViz();
      entry->mLastPos = newPos;
      entry->mRadius = requestedRadius;
      entry->AddViz();
    }
  }

} // namespace

namespace moho
{
  scfa::RType* CIntelPosHandle::sType = nullptr;

  scfa::RType* CIntelPosHandle::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(CIntelPosHandle));
    }
    return sType;
  }

  /**
   * Initializes intel-position handle state and retains one shared reference
   * to the bound intel-grid owner.
   */
  CIntelPosHandle::CIntelPosHandle(
    const std::uint32_t radius,
    const std::shared_ptr<CIntelGrid>& intelGrid
  )
    : mGrid{}
  {
    mLastPos = {};
    mRadius = radius;
    mLastTickUpdated = 0;
    mEnabled = 0;
    mGrid = intelGrid;
  }

  /**
   * Removes active circle coverage from the bound grid and releases the
   * retained grid shared-pointer reference.
   */
  CIntelPosHandle::~CIntelPosHandle()
  {
    if (mEnabled != 0u && mRadius != 0u && mGrid.get() != nullptr) {
      mGrid.get()->SubtractCircle(mLastPos, mRadius);
    }
    mGrid.reset();
  }

  /**
   * Rebuilds grid coverage at a new world position when the value differs
   * from the cached position.
   */
  void CIntelPosHandle::Update(
    const moho::math::Vector3f& pos
  )
  {
    RebuildEntityPositionWatchCoverage(this, pos, mRadius);
  }

  /**
   * Updates stored world position and refreshes grid coverage when movement
   * exceeds threshold or periodic refresh timeout is reached.
   */
  std::int32_t CIntelPosHandle::UpdatePos(
    const std::int32_t curTick,
    const moho::math::Vector3f& newPos
  )
  {
    if (mEnabled != 0u) {
      const float dx = newPos.x - mLastPos.x;
      const float dy = newPos.y - mLastPos.y;
      const float dz = newPos.z - mLastPos.z;
      const float distanceSquared = dx * dx + dz * dz + dy * dy;
      const float range = static_cast<float>(mRadius) * 0.333f;
      const float rangeSquared = range * range;

      if (distanceSquared >= rangeSquared || (curTick - mLastTickUpdated) > 5) {
        mLastTickUpdated = curTick;
        Update(newPos);
      }

      return curTick;
    }

    // Changed in our engine implementation: a disabled handle of an entity that did not move keeps its line clean
    // (bit-equal value).
    if (std::memcmp(&mLastPos, &newPos, sizeof(newPos)) != 0) {
      mLastPos = newPos;
    }
    return curTick;
  }

  /**
   * Rebuilds active grid coverage when the requested radius differs from the
   * current one, preserving the existing world position.
   */
  void CIntelPosHandle::ChangeRadius(
    const std::int32_t newRadius
  )
  {
    RebuildEntityPositionWatchCoverage(this, mLastPos, static_cast<std::uint32_t>(newRadius));
  }

  /**
   * Deserializes base position-watch fields (`mLastPos`, `mRadius`,
   * `mEnabled`, `mGrid`, `mLastTickUpdated`) from archive payload.
   */
  void CIntelPosHandle::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mLastPos, ownerRef);
    archive->ReadUInt(&mRadius);

    bool enabled = false;
    archive->ReadBool(&enabled);
    mEnabled = static_cast<std::uint8_t>(enabled ? 1u : 0u);

    archive->ReadPointerShared(&mGrid, &ownerRef);

    archive->ReadInt(&mLastTickUpdated);
  }

  /**
   * Serializes base position-watch fields (`mLastPos`, `mRadius`, `mEnabled`,
   * `mGrid`, `mLastTickUpdated`) into archive payload.
   */
  void CIntelPosHandle::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mLastPos, ownerRef);
    archive->WriteUInt(mRadius);
    archive->WriteBool(mEnabled != 0u);

    const scfa::RRef gridRef = MakeSharedIntelGridRef(mGrid.get());
    scfa::WriteRawPointer(archive, gridRef, scfa::TrackedPointerState::Shared, ownerRef);
    archive->WriteInt(mLastTickUpdated);
  }

  /**
   * Adds this handle's circular coverage into the bound intel grid.
   */
  void CIntelPosHandle::AddViz()
  {

    if (mEnabled == 0u || mRadius == 0u || mGrid.get() == nullptr) {
      return;
    }

    mGrid.get()->AddCircle(mLastPos, mRadius);
  }

  /**
   * Removes this handle's circular coverage from the bound intel grid
   * immediately.
   */
  void CIntelPosHandle::SubViz()
  {
    if (mEnabled == 0u || mRadius == 0u || mGrid.get() == nullptr) {
      return;
    }

    mGrid.get()->SubtractCircle(mLastPos, mRadius);
  }

  /**
   * Runs non-virtual destructor body and conditionally frees the object
   * allocation when `shouldDelete & 1` is set.
   */
  void CIntelPosHandle::Destroy(
    const int shouldDelete
  )
  {
    this->CIntelPosHandle::~CIntelPosHandle();
    if ((shouldDelete & 1) != 0) {
      SCFA_PART_SLAB_FREE(this); // Added in our engine implementation, sim_UnitParts: the class's own allocation
    }
  }
} // namespace moho

namespace moho
{
  void CIntelPosHandle::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CIntelPosHandle(0u, std::shared_ptr<CIntelGrid>{})), 0u);
  }

  struct CIntelPosHandleConstruct : scfa::SerConstructHelper<CIntelPosHandle>
  {};
} // namespace moho

namespace
{
  moho::CIntelPosHandleConstruct gCIntelPosHandleConstruct;
} // namespace

namespace moho
{
  struct CIntelPosHandleSerializer : scfa::SerSaveLoadHelper<CIntelPosHandle>
  {};
} // namespace moho

namespace
{
  moho::CIntelPosHandleSerializer gCIntelPosHandleSerializer;
} // namespace
