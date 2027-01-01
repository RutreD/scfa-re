// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/UnitMotion.h"

#include <algorithm>

#include "moho/math/MathReflection.h"
#include "moho/mesh/Mesh.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/STIMap.h"
#include "scfa/gal/RenderProfiler.h"

namespace moho
{
  /**
   * Defined in moho/app/WxRuntimeTypes.cpp.
   */
  [[nodiscard]] IWldTerrainRes* REN_GetTerrainRes();

  namespace
  {
    [[nodiscard]] UnitPlace PlaceOf(
      const math::Quaternionf& orientation,
      const math::Vector3f& position
    )
    {
      const VAxes3 axes{orientation};
      return {
        {position.x, position.y, position.z},
        {{{axes.vX.x, axes.vX.y, axes.vX.z}, {axes.vY.x, axes.vY.y, axes.vY.z}, {axes.vZ.x, axes.vZ.y, axes.vZ.z}}}
      };
    }

    [[nodiscard]] bool SamePlace(
      const MeshInstance& unit
    ) noexcept
    {
      const math::Vector3f& at = unit.interpolatedPosition;
      const math::Vector3f& was = unit.lastPosition;
      const math::Quaternionf& turned = unit.curOrientation;
      const math::Quaternionf& before = unit.lastOrientation;
      return at.x == was.x && at.y == was.y && at.z == was.z && turned.x == before.x && turned.y == before.y &&
        turned.z == before.z && turned.w == before.w;
    }
  } // namespace

  void UnitMotion::Collect(
    const MeshRenderer& meshes,
    const scfa::gal::Matrix& viewProjection,
    const float (&eye)[3],
    const int width,
    const int height
  )
  {
    const scfa::gal::CpuProfileScope profile("UnitMotion");
    float rows[4][4];
    for (int row = 0; row < 4; ++row) {
      rows[row][0] = viewProjection.r[row].x;
      rows[row][1] = viewProjection.r[row].y;
      rows[row][2] = viewProjection.r[row].z;
      rows[row][3] = viewProjection.r[row].w;
    }
    mGrid.Begin(rows, eye, width, height);
    const IWldTerrainRes* const terrain = REN_GetTerrainRes();
    const STIMap* const map = terrain != nullptr ? terrain->mMap : nullptr;
    for (const MeshBatchBucket& bucket : meshes.meshes) {
      // Units alone have a pose; what else moves is small, or is a tree that falls.
      if (bucket.second.empty() || bucket.first.mIsStaticPose == 0U) {
        continue;
      }
      for (MeshInstance* const unit : bucket.second) {
        unit->UpdateInterpolatedFields();
        // One that was not placed anew since the last picture stands where that shows it; one whose last place is older
        // than that picture (it was out of the view) has no place in it.
        const bool moved = static_cast<std::int32_t>(unit->placedFrame - mShownFrame) > 0;
        const bool shown = static_cast<std::int32_t>(unit->lastFrame - mShownFrame) >= 0;
        if (!moved || !shown || SamePlace(*unit)) {
          continue;
        }
        const math::Box3f& box = unit->box;
        // The water stands still round a ship; over a submarine it hides nothing.
        const bool afloat = map != nullptr && box.Center.y >= map->GetWaterElevationAt(box.Center.x, box.Center.z);
        const auto ground = [map, afloat](const float x, const float z) {
          if (map == nullptr || map->mHeightField == nullptr) {
            return -1.0e6f;
          }
          const float land = map->mHeightField->GetElevation(x, z);
          return afloat ? std::max(land, map->GetWaterElevationAt(x, z)) : land;
        };
        mGrid.Add(
          PlaceOf(unit->curOrientation, unit->interpolatedPosition),
          PlaceOf(unit->lastOrientation, unit->lastPosition),
          {box.Center.x, box.Center.y, box.Center.z},
          {box.Extent[0], box.Extent[1], box.Extent[2]},
          ground
        );
      }
    }
    mAny = mGrid.Finish();
    SCFA_PROFILE_COUNT("taa.units.moving", mAny ? static_cast<std::int64_t>(mGrid.Units().size()) : 0);
  }

  UnitMotion::Buffers UnitMotion::Upload()
  {
    if (!mAny) {
      static constexpr MovingUnitRows kNoUnit{};
      static constexpr std::uint32_t kNoTile = 0U;
      return {
        mUnits.Buffer() != nullptr ? mUnits.Buffer() : mUnits.Update(&kNoUnit, 1U),
        mTiles.Buffer() != nullptr ? mTiles.Buffer() : mTiles.Update(&kNoTile, 1U),
        0
      };
    }
    return {
      mUnits.Update(mGrid.Units().data(), mGrid.Units().size()),
      mTiles.Update(mGrid.Tiles().data(), mGrid.Tiles().size()),
      mGrid.Columns()
    };
  }

  void UnitMotion::EndFrame() noexcept
  {
    mShownFrame = MeshInstance::sFrameSerial;
    mAny = false;
  }

  void UnitMotion::Reset() noexcept
  {
    mUnits.Reset();
    mTiles.Reset();
    mAny = false;
  }
} // namespace moho
