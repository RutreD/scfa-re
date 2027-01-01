// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "moho/math/Vector3.h"

namespace moho
{
  class COGrid;
  struct SCoordsVec2;
  struct SOCellPos;

  enum class EFootprintFlags : int8_t
  {
    FPFLAG_None = 0x0,
    FPFLAG_IgnoreStructures = 0x1,
  };

  /**
   * OC_ANY = 0xFF is a bitmask sentinel; the underlying type must be unsigned
   * 8-bit so 0xFF (255) is representable.
   */
  enum class EOccupancyCaps : std::uint8_t
  {
    OC_LAND = 0x1,
    OC_SEABED = 0x2,
    OC_SUB = 0x4,
    OC_WATER = 0x8,
    OC_AIR = 0x10,
    OC_ORBIT = 0x20,
    OC_ANY = 0xFF,
  };

  struct SFootprint
  {
    static scfa::RType* sType;

    std::uint8_t mSizeX;
    std::uint8_t mSizeZ;
    EOccupancyCaps mOccupancyCaps;
    EFootprintFlags mFlags;
    float mMaxSlope;
    float mMinWaterDepth;
    float mMaxWaterDepth;

    /**
     * Converts world-space center coordinates to a footprint-origin cell and
     * returns occupancy-fit caps via `OCCUPY_FootprintFits(..., OC_ANY)`.
     */
    [[nodiscard]] EOccupancyCaps FitsAt(const SCoordsVec2& worldPos, const COGrid& grid) const;

    /**
     * Converts world-space center coordinates to footprint-origin grid cell.
     */
    [[nodiscard]] SOCellPos ToCellPos(const moho::math::Vector3f& worldPos) const;

    /**
     * Loads the serialized footprint lanes in the exact binary field order.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Stores the serialized footprint lanes in the exact binary field order.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };

  /**
   * One `ELayer` bitmask word (stored as `int32_t` to
   * avoid a cyclic include with the entity header) followed by one
   * `moho::math::Vector3f` world position.
   */
  struct SOccupationResult
  {
    std::int32_t layers; // ELayer bitmask
    moho::math::Vector3f pos;
  };
} // namespace moho
