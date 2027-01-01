// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <utility>

#include "moho/math/Vector3.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"
#include "moho/sim/STIMap.h"
#include "scfa/core/containers/BitArray2D.h"
#include "scfa/core/containers/Rect2.h"

namespace moho
{
  /**
   * Added in our engine implementation (sim_UnitTicksAhead): what a ground unit's step reads of the map and the
   * occupation grid, as plain arrays. For maps without water bodies.
   */
  struct SGroundView
  {
    const CHeightField* heightField;
    const std::uint8_t* terrainTypes;
    std::int32_t terrainTypeWidth;
    const std::uint8_t* blockingTypes; // one flag for each of the 256 terrain types
    const scfa::BitArray2D* terrainOccupation;
    const scfa::BitArray2D* waterOccupation;
    scfa::Rect2i playableRect;
    float seaLevel; // `kWaterBodyNoWater` without water
  };

  /**
   * Added in our engine implementation (sim_UnitTicksAhead): a rectangle on the map, grown by what it has to hold.
   */
  struct SMapBox
  {
    float mMinX = std::numeric_limits<float>::infinity();
    float mMaxX = -std::numeric_limits<float>::infinity();
    float mMinZ = std::numeric_limits<float>::infinity();
    float mMaxZ = -std::numeric_limits<float>::infinity();
    bool mFinite = true; // a NaN would vanish in the comparisons

    void Add(
      const float x,
      const float z
    ) noexcept
    {
      mMinX = x < mMinX ? x : mMinX;
      mMaxX = x > mMaxX ? x : mMaxX;
      mMinZ = z < mMinZ ? z : mMinZ;
      mMaxZ = z > mMaxZ ? z : mMaxZ;
      mFinite = mFinite && std::isfinite(x) && std::isfinite(z);
    }
    [[nodiscard]] bool Holds(
      const SMapBox& other
    ) const noexcept
    {
      return other.mMinX >= mMinX && other.mMaxX <= mMaxX && other.mMinZ >= mMinZ && other.mMaxZ <= mMaxZ;
    }
  };

  /**
   * Added in our engine implementation (sim_UnitTicksAhead): the occupancy tests on plain values. `STIMap`'s own
   * functions and the split tick call the same ones.
   */
  namespace ground
  {
    inline constexpr float kHeightWordScale = 1.0f / 128.0f;
    inline constexpr std::uint8_t kLandSeabed = static_cast<std::uint8_t>(
      std::to_underlying(EOccupancyCaps::OC_LAND) | std::to_underlying(EOccupancyCaps::OC_SEABED)
    );
    inline constexpr std::uint8_t kWater = std::to_underlying(EOccupancyCaps::OC_WATER);
    inline constexpr std::uint8_t kWaterSubSeabed = static_cast<std::uint8_t>(
      kWater | std::to_underlying(EOccupancyCaps::OC_SUB) | std::to_underlying(EOccupancyCaps::OC_SEABED)
    );

    [[nodiscard]] inline bool IsBlocking(
      const CHeightField& field,
      const std::uint8_t* const terrainTypes,
      const std::int32_t terrainTypeWidth,
      const std::uint8_t* const blockingTypes,
      const std::uint32_t z,
      const std::uint32_t x
    ) noexcept
    {
      return x >= static_cast<std::uint32_t>(field.width - 1) || z >= static_cast<std::uint32_t>(field.height - 1) ||
        blockingTypes[terrainTypes[static_cast<std::size_t>(z) * static_cast<std::size_t>(terrainTypeWidth) + x]] != 0u;
    }

    /**
     * The layers a footprint at `pos` may stand on, by terrain type, water depth and slope. `depthCaps(caps,
     * minHeight, maxHeight, x0, z0, x1, z1)` takes the layers away whose water depth doesn't suit the footprint.
     */
    template <class DepthCaps>
    [[nodiscard, gnu::always_inline]] inline EOccupancyCaps MobileCheck(
      const SFootprint& footprint,
      const CHeightField& field,
      const std::uint8_t* const terrainTypes,
      const std::int32_t terrainTypeWidth,
      const std::uint8_t* const blockingTypes,
      const SOCellPos& pos,
      const DepthCaps& depthCaps
    )
    {
      const int x0 = static_cast<int>(pos.x);
      const int z0 = static_cast<int>(pos.z);
      const int x1 = x0 + static_cast<int>(footprint.mSizeX);
      const int z1 = z0 + static_cast<int>(footprint.mSizeZ);
      if (x0 < 0 || z0 < 0) {
        return static_cast<EOccupancyCaps>(0u);
      }

      if (
        static_cast<std::uint32_t>(x1) > static_cast<std::uint32_t>(field.width - 1) ||
        static_cast<std::uint32_t>(z1) > static_cast<std::uint32_t>(field.height - 1)
      ) {
        return static_cast<EOccupancyCaps>(0u);
      }

      std::uint32_t maxHeight = 0u;
      std::uint32_t minHeight = std::numeric_limits<std::uint32_t>::max();
      for (int z = z0; z <= z1; ++z) {
        const std::size_t row = static_cast<std::size_t>(z) * static_cast<std::size_t>(field.width);
        for (int x = x0; x <= x1; ++x) {
          const std::uint32_t sample = static_cast<std::uint32_t>(field.data[row + static_cast<std::size_t>(x)]);
          if (sample < minHeight) {
            minHeight = sample;
          }
          if (sample > maxHeight) {
            maxHeight = sample;
          }

          if (
            IsBlocking(
              field,
              terrainTypes,
              terrainTypeWidth,
              blockingTypes,
              static_cast<std::uint32_t>(z),
              static_cast<std::uint32_t>(x)
            )
          ) {
            return static_cast<EOccupancyCaps>(0u);
          }
        }
      }

      std::uint8_t capsMask = std::to_underlying(footprint.mOccupancyCaps);
      if (!depthCaps(capsMask, minHeight, maxHeight, x0, z0, x1, z1)) {
        return static_cast<EOccupancyCaps>(0u);
      }

      if ((capsMask & kLandSeabed) != 0u && footprint.mMaxSlope != 0.0f) {
        int maxDelta = 0;

        for (int z = z0; z <= z1; ++z) {
          const std::size_t row = static_cast<std::size_t>(z) * static_cast<std::size_t>(field.width);
          int previous = static_cast<int>(field.data[row + static_cast<std::size_t>(x0)]);
          for (int x = x0 + 1; x <= x1; ++x) {
            const int current = static_cast<int>(field.data[row + static_cast<std::size_t>(x)]);
            maxDelta = std::max(maxDelta, std::abs(current - previous));
            previous = current;
          }
        }

        for (int x = x0; x <= x1; ++x) {
          std::size_t row = static_cast<std::size_t>(z0) * static_cast<std::size_t>(field.width);
          int previous = static_cast<int>(field.data[row + static_cast<std::size_t>(x)]);
          for (int z = z0 + 1; z <= z1; ++z) {
            row = static_cast<std::size_t>(z) * static_cast<std::size_t>(field.width);
            const int current = static_cast<int>(field.data[row + static_cast<std::size_t>(x)]);
            maxDelta = std::max(maxDelta, std::abs(current - previous));
            previous = current;
          }
        }

        if (static_cast<float>(maxDelta) * kHeightWordScale > footprint.mMaxSlope) {
          capsMask = static_cast<std::uint8_t>(capsMask & static_cast<std::uint8_t>(~kLandSeabed));
        }
      }

      return static_cast<EOccupancyCaps>(capsMask);
    }

    /**
     * The depth part of `MobileCheck` for one water level over the whole footprint.
     */
    [[nodiscard]] inline std::uint8_t CapsUnderLevel(
      std::uint8_t capsMask,
      const SFootprint& footprint,
      const float waterElevation,
      const std::uint32_t minHeight,
      const std::uint32_t maxHeight
    ) noexcept
    {
      if (footprint.mMinWaterDepth > (waterElevation - static_cast<float>(maxHeight) * kHeightWordScale)) {
        capsMask = static_cast<std::uint8_t>(capsMask & static_cast<std::uint8_t>(~kWaterSubSeabed));
      }
      if ((waterElevation - static_cast<float>(minHeight) * kHeightWordScale) > footprint.mMaxWaterDepth) {
        capsMask = static_cast<std::uint8_t>(capsMask & static_cast<std::uint8_t>(~kLandSeabed));
      }
      return capsMask;
    }

    /**
     * Takes the layers away that structures occupy under the footprint, or in the cell `pos` only with `oneCell`.
     * `caps` must not be `OC_ANY`.
     */
    [[nodiscard]] inline EOccupancyCaps CapsNotOccupied(
      const scfa::BitArray2D& terrainOccupation,
      const scfa::BitArray2D& waterOccupation,
      const SOCellPos& pos,
      const SFootprint& footprint,
      const EOccupancyCaps caps,
      const bool oneCell
    )
    {
      const auto occupied = [&](const scfa::BitArray2D& occupation) {
        return oneCell ? occupation.IsBitSetOrOutOfBounds(static_cast<int>(pos.x), static_cast<int>(pos.z))
                       : occupation.GetRectOr(pos.x, pos.z, footprint.mSizeX, footprint.mSizeZ, true);
      };
      std::uint8_t capsMask = std::to_underlying(caps);
      const std::uint8_t footprintFlags = static_cast<std::uint8_t>(footprint.mFlags);
      if (
        (footprintFlags & static_cast<std::uint8_t>(EFootprintFlags::FPFLAG_IgnoreStructures)) == 0u &&
        (capsMask & kLandSeabed) != 0u && occupied(terrainOccupation)
      ) {
        capsMask = static_cast<std::uint8_t>(capsMask & static_cast<std::uint8_t>(~kLandSeabed));
      }

      if ((capsMask & kWater) != 0u && occupied(waterOccupation)) {
        capsMask = static_cast<std::uint8_t>(capsMask & static_cast<std::uint8_t>(~kWater));
      }

      return static_cast<EOccupancyCaps>(capsMask);
    }

    /**
     * Whether `position` with `border` around it lies in the playable area, or on the map with `wholeMap`.
     */
    [[nodiscard]] inline bool IsWithin(
      const CHeightField& field,
      const scfa::Rect2i& playableRect,
      const moho::math::Vector3f& position,
      const float border,
      const bool wholeMap
    ) noexcept
    {
      const float minX = position.x - border;
      const float minZ = position.z - border;
      const float maxX = position.x + border;
      const float maxZ = position.z + border;

      // Every test rejects only on an ordered compare, and the last whole-map
      // test accepts on "less", so NaN bounds count as inside.
      if (wholeMap) {
        if (0.0f > minX || 0.0f > minZ) {
          return false;
        }

        const float mapMaxX = static_cast<float>(field.width - 1);
        const float mapMaxZ = static_cast<float>(field.height - 1);
        if (maxX >= mapMaxX) {
          return false;
        }
        return !(maxZ >= mapMaxZ);
      }

      return !(static_cast<float>(playableRect.x0) > minX) && !(static_cast<float>(playableRect.z0) > minZ) &&
        !(maxX > static_cast<float>(playableRect.x1)) && !(maxZ > static_cast<float>(playableRect.z1));
    }

    /**
     * The highest ground around `position` within `distance`, from the coarsest table that covers it.
     */
    [[nodiscard]] inline float HighestAround(
      const CHeightField& field,
      const moho::math::Vector3f& position,
      const float distance
    )
    {
      if (distance < 1.0f) {
        return field.GetElevation(position.x, position.z);
      }

      // Unsigned compare and bit width: 0 for 0, 32 for a negative number.
      const unsigned int mapTierInput =
        std::min(static_cast<unsigned int>(field.height - 1), static_cast<unsigned int>(field.width - 1)) - 1u;
      const int maxMapTier = static_cast<int>(std::bit_width(mapTierInput));
      const int distanceTierInput = static_cast<int>(std::lrintf(distance * 0.5f));
      const int distanceTier = static_cast<int>(std::bit_width(static_cast<unsigned int>(distanceTierInput)));
      const int tier = std::max(std::min(maxMapTier, distanceTier), 1);

      const int sampleX = static_cast<int>(std::lrintf(position.x));
      const int sampleZ = static_cast<int>(std::lrintf(position.z));
      return static_cast<float>(field.GetTierBoundsUWord(tier, sampleX >> tier, sampleZ >> tier).max) *
        kHeightWordScale;
    }

    /**
     * The terrain type under a footprint centred on `position`; 1 off the map.
     */
    [[nodiscard]] inline std::uint8_t TerrainTypeUnder(
      const CHeightField& field,
      const std::uint8_t* const terrainTypes,
      const std::int32_t terrainTypeWidth,
      const SFootprint& footprint,
      const moho::math::Vector3f& position
    ) noexcept
    {
      const auto sampleX = static_cast<std::int16_t>(
        static_cast<std::int32_t>(std::lrintf(position.x - (static_cast<float>(footprint.mSizeX) * 0.5f)))
      );
      const auto sampleZ = static_cast<std::int16_t>(
        static_cast<std::int32_t>(std::lrintf(position.z - (static_cast<float>(footprint.mSizeZ) * 0.5f)))
      );
      if (
        static_cast<std::uint32_t>(sampleX) < static_cast<std::uint32_t>(field.width - 1) &&
        static_cast<std::uint32_t>(sampleZ) < static_cast<std::uint32_t>(field.height - 1)
      ) {
        const std::size_t index = static_cast<std::size_t>(sampleZ) * static_cast<std::size_t>(terrainTypeWidth) +
          static_cast<std::size_t>(sampleX);
        return terrainTypes[index];
      }
      return 1u;
    }

    /**
     * Whether a unit can't place its footprint at `worldPosition`: off the map, terrain, or structures. `caps` that
     * come out as `OC_ANY` are outside what the view answers; no blueprint's footprint has all eight bits. On the
     * surface of the water a footprint that could dive isn't kept up by the depth for it (`afloat`).
     */
    [[nodiscard]] inline bool WontFitAt(
      const SGroundView& view,
      const SFootprint& footprint,
      const moho::math::Vector3f& worldPosition,
      const bool wholeMap,
      const bool afloat
    )
    {
      if (!IsWithin(*view.heightField, view.playableRect, worldPosition, 0.0f, wholeMap)) {
        return true;
      }
      const SOCellPos cellPos = footprint.ToCellPos(worldPosition);
      EOccupancyCaps caps = MobileCheck(
        footprint,
        *view.heightField,
        view.terrainTypes,
        view.terrainTypeWidth,
        view.blockingTypes,
        cellPos,
        [&](std::uint8_t& mask, const std::uint32_t minHeight, const std::uint32_t maxHeight, int, int, int, int) {
        mask = CapsUnderLevel(mask, footprint, view.seaLevel, minHeight, maxHeight);
        return true;
      }
      );
      if (afloat) {
        caps = static_cast<EOccupancyCaps>(std::to_underlying(caps) & ~std::to_underlying(EOccupancyCaps::OC_SUB));
      }
      const bool oneCell = std::max(footprint.mSizeX, footprint.mSizeZ) == 1u;
      return std::to_underlying(
               CapsNotOccupied(*view.terrainOccupation, *view.waterOccupation, cellPos, footprint, caps, oneCell)
             ) == 0u;
    }
  } // namespace ground
} // namespace moho
